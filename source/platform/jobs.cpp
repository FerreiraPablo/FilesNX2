#include "connection.h"
#include "fs.h"
#include "jobs.h"
#include "updater.h"
#include "i18n.h"
#include <algorithm>
#include <cstring>
#include <minizip/unzip.h>

namespace fx { const FtpConn* jobResolveConn(int id); } // defined in app/app.cpp

namespace fx::platform {

using namespace connections;

// Connection resolver registry lives in root fx:: (app/app.cpp, declared
// in app.h); bring it into scope instead of block-scope extern decls.
using fx::jobResolveConn;
// ================= Jobs =================
void JobRunner::init() {
    if (running_) return;
    stopFlag_ = false; running_ = true;
    worker_ = std::thread([this]() { loop(); });
}
void JobRunner::shutdown() {
    stopFlag_ = true;
    if (worker_.joinable()) worker_.join();
    running_ = false;
}
int JobRunner::enqueue(std::shared_ptr<Job> job) {
    std::lock_guard<std::mutex> lk(m_);
    job->id = nextId_++;
    queue_.push(job);
    all_.push_back(job);
    return job->id;
}
vector<std::shared_ptr<Job>> JobRunner::snapshot() {
    std::lock_guard<std::mutex> lk(m_);
    return all_;
}
void JobRunner::pruneDone(int) {
    std::lock_guard<std::mutex> lk(m_);
    vector<std::shared_ptr<Job>> keep;
    int removed = 0;
    for (auto& j : all_) {
        if (j->done && removed < 3 && (int)all_.size() > 4) { removed++; continue; }
        keep.push_back(j);
    }
    // keep all non-done; limit history
    if (keep.size() > 12) keep.erase(keep.begin(), keep.begin() + (keep.size() - 12));
    all_ = keep;
}
void JobRunner::loop() {
    while (!stopFlag_) {
        std::shared_ptr<Job> job;
        {
            std::lock_guard<std::mutex> lk(m_);
            if (!queue_.empty()) { job = queue_.front(); queue_.pop(); }
        }
        if (!job) { std::this_thread::sleep_for(std::chrono::milliseconds(60)); continue; }
        runJob(*job);
    }
}

// transfer helpers operating on jobs
static bool transferLocalToFtp(Job& job, const string& srcPath, const string& dstRemoteDir,
                               const string& destName, const FtpConn* conn, string& err, Progress& prog) {
    Entry st;
    if (!localStat(srcPath, st)) { err = tr("Source not found."); return false; }
    string dstPath = joinPath(dstRemoteDir, destName);
    if (!st.dir) {
        return providerForConn(*conn)->upload(*conn, job.passDst, srcPath, dstPath, err, &prog);
    }
    string e2;
    if (!providerForConn(*conn)->mkdir(*conn, job.passDst, dstPath, e2)) { /* may exist */ }
    vector<Entry> items;
    if (!localList(srcPath, items, err)) return false;
    for (auto& ch : items) {
        if (prog.cancelled()) { err = tr("Cancelled."); return false; }
        if (!transferLocalToFtp(job, ch.path, dstPath, ch.name, conn, err, prog)) return false;
    }
    return true;
}
static bool transferFtpToLocal(Job& job, const Entry& entry, const string& dstLocalDir,
                               const string& destName, const FtpConn* conn, string& err, Progress& prog) {
    string dstPath = joinPath(dstLocalDir, destName);
    if (!entry.dir) {
        return providerForConn(*conn)->download(*conn, job.passSrc, entry.path, dstPath, err, &prog);
    }
    if (!ensureDir(dstPath)) { err = tr("Cannot create folder on SD."); return false; }
    vector<Entry> items;
    if (!providerForConn(*conn)->list(*conn, job.passSrc, entry.path, items, err)) return false;
    for (auto& ch : items) {
        if (prog.cancelled()) { err = tr("Cancelled."); return false; }
        if (!transferFtpToLocal(job, ch, dstPath, ch.name, conn, err, prog)) return false;
    }
    return true;
}

// Same-server folder merge: move each child into the existing dest folder
// (recursing for subfolders), replacing same-name dest files, then the
// caller removes the emptied source folder.
static bool ftpMoveMerge(Job& job, const FtpConn* conn, const string& pass,
                         const string& srcDir, const string& dstDir, string& err) {
    vector<Entry> items;
    if (!providerForConn(*conn)->list(*conn, pass, srcDir, items, err)) return false;
    for (auto& ch : items) {
        if (job.cancel) { err = tr("Cancelled."); return false; }
        string to = joinPath(dstDir, ch.name);
        if (ch.dir) {
            string e2;
            providerForConn(*conn)->mkdir(*conn, pass, to, e2); // may exist
            if (!ftpMoveMerge(job, conn, pass, ch.path, to, err)) return false;
            if (!providerForConn(*conn)->removeRecursive(*conn, pass, ch, err)) return false;
        } else {
            if (providerForConn(*conn)->rename(*conn, pass, ch.path, to, err)) continue;
            Entry dstE; dstE.name = ch.name; dstE.path = to; dstE.dir = false;
            string e2;
            providerForConn(*conn)->removeRecursive(*conn, pass, dstE, e2);
            if (!providerForConn(*conn)->rename(*conn, pass, ch.path, to, err)) return false;
        }
    }
    return true;
}

static bool extractZipFile(const string& zipPath, const string& destDir, Job& job, string& err) {
    unzFile uf = unzOpen(zipPath.c_str());
    if (!uf) { err = tr("Could not open archive."); return false; }
    ensureDir(destDir);
    long long total = 0;
    if (unzGoToFirstFile(uf) == UNZ_OK) {
        do {
            unz_file_info info;
            if (unzGetCurrentFileInfo(uf, &info, nullptr, 0, nullptr, 0, nullptr, 0) == UNZ_OK)
                total += (long long)info.uncompressed_size;
        } while (unzGoToNextFile(uf) == UNZ_OK);
    }
    long long done = 0;
    if (unzGoToFirstFile(uf) != UNZ_OK) {
        unzClose(uf);
        err = tr("Archive is empty or invalid.");
        return false;
    }
    char fname[1024];
    do {
        if (job.cancel) { err = tr("Cancelled."); unzClose(uf); return false; }
        unz_file_info info;
        if (unzGetCurrentFileInfo(uf, &info, fname, sizeof(fname), nullptr, 0, nullptr, 0) != UNZ_OK) continue;
        string name = fname;
        for (char& ch : name) if (ch == '\\') ch = '/';
        // Zip-slip protection: reject absolute paths and parent traversal.
        bool bad = false;
        if (!name.empty() && name[0] == '/') bad = true;
        {
            size_t pos = 0;
            while (pos <= name.size()) {
                size_t slash = name.find('/', pos);
                string comp = name.substr(pos, slash == string::npos ? slash : slash - pos);
                if (comp == "..") bad = true;
                if (comp.find(':') != string::npos) bad = true;
                if (slash == string::npos) break;
                pos = slash + 1;
            }
        }
        if (bad) continue;
        string rel = name;
        while (startsWith(rel, "./")) rel = rel.substr(2);
        if (rel.empty()) continue;
        string outPath = joinPath(destDir, rel);
        bool isDir = !name.empty() && name.back() == '/';
        if (isDir) { ensureDir(outPath); continue; }
        string parent = dirNameOf(outPath);
        if (!parent.empty()) ensureDir(parent);
        if (unzOpenCurrentFile(uf) != UNZ_OK) continue;
        FILE* out = fopen(outPath.c_str(), "wb");
        if (!out) {
            unzCloseCurrentFile(uf);
            unzClose(uf);
            err = tr("Could not write extracted file.");
            return false;
        }
        unsigned char buf[32768];
        bool okf = true;
        int nread = 0;
        while ((nread = unzReadCurrentFile(uf, buf, sizeof(buf))) > 0) {
            if (job.cancel) { okf = false; err = tr("Cancelled."); break; }
            if (fwrite(buf, 1, (size_t)nread, out) != (size_t)nread) { okf = false; err = tr("Disk full or write error."); break; }
            done += nread;
            job.pct = total > 0 ? (float)((double)done / (double)total) : -1.0f;
            job.status = "Extracting " + name;
        }
        fclose(out);
        unzCloseCurrentFile(uf);
        if (!okf) { unlink(outPath.c_str()); unzClose(uf); return false; }
        if (nread < 0) { err = tr("Corrupt archive entry."); unzClose(uf); return false; }
    } while (unzGoToNextFile(uf) == UNZ_OK);
    unzClose(uf);
    return true;
}

void JobRunner::runJob(Job& job) {
    if (job.kind == Job::Update) {
        string err;
        ensureDir(job.cacheDir);
        string path = job.cacheDir + "update.nro";
        unlink(path.c_str());
        job.status = tr("Downloading…");
        int lastPct = -1;
        bool ok = httpsDownloadFile(job.updateUrl, path,
            [&](long long done, long long total) {
                long long tot = total > 0 ? total : job.updateSize;
                int pctInt = tot > 0 ? (int)(100.0 * (double)done / (double)tot) : 0;
                if (pctInt == lastPct) return; // throttle UI updates to whole percents
                lastPct = pctInt;
                job.pct = tot > 0 ? (float)done / (float)tot : -1.0f;
                job.status = trf("Downloading update… %d%%", pctInt);
            },
            &job.cancel, err);
        if (ok && job.updateSize > 0 && fileSizeOf(path) != job.updateSize) {
            ok = false;
            err = tr("Downloaded file is incomplete.");
            unlink(path.c_str());
        }
        job.pct = ok ? 1.0f : job.pct;
        job.done = true;
        job.failed = !ok;
        job.error = err;
        job.status = ok ? "Done" : (err.empty() ? "Failed" : err);
        return;
    }
    if (job.kind == Job::Extract) {
        string err;
        bool ok = true;
        string zipPath = job.extractZip;
        string tmpZip;
        bool cleanup = false;
        job.status = "Extracting " + (job.items.empty() ? string("archive") : job.items[0].name);
        if (job.srcLoc.src == Src::Remote) {
            const FtpConn* conn = jobResolveConn(job.srcLoc.conn);
            if (!conn || job.items.empty()) {
                ok = false; err = "Connection not found.";
            } else {
                ensureDir(job.cacheDir);
                tmpZip = job.cacheDir + "extract_tmp.zip";
                zipPath = tmpZip;
                cleanup = true;
                Progress prog; prog.cancelFlag = &job.cancel;
                ok = providerForConn(*conn)->download(*conn, job.passSrc, job.items[0].path, tmpZip, err, &prog);
            }
        }
        if (ok) ok = extractZipFile(zipPath, job.extractDest, job, err);
        if (cleanup) unlink(tmpZip.c_str());
        job.pct = ok ? 1.0f : job.pct;
        job.done = true;
        job.failed = !ok;
        job.error = err;
        job.status = ok ? "Done" : (err.empty() ? "Failed" : err);
        return;
    }
    Progress prog;
    prog.cancelFlag = &job.cancel;
    string err;
    bool ok = true;
    if (job.kind == Job::EmptyTrash) {
        job.status = "Emptying Trash…";
        vector<Entry> items;
        if (trashList(job.trashDir, items, err)) {
            int doneN = 0;
            for (auto& it : items) {
                if (job.cancel) { ok = false; err = tr("Cancelled."); break; }
                string e2;
                if (!trashDeleteItem(job.trashDir, it.path, e2)) { ok = false; if (err.empty()) err = e2; }
                doneN++;
                job.pct = items.empty() ? 1.0f : (float)doneN / (float)items.size();
            }
        }
    } else if (job.kind == Job::DeleteItems) {
        job.status = tr("Deleting…");
        if (job.srcLoc.src == Src::Remote) {
            const FtpConn* conn = jobResolveConn(job.srcLoc.conn);
            if (!conn) { ok = false; err = "Connection not found."; }
            else {
                for (auto& it : job.items) {
                    if (job.cancel) { ok = false; err = tr("Cancelled."); break; }
                    string e2;
                    if (!providerForConn(*conn)->removeRecursive(*conn, job.passSrc, it, e2)) { ok = false; err = e2; break; }
                }
            }
            job.done = true; job.failed = !ok; job.error = err; job.status = ok ? "Done" : err;
            return;
        }
        for (auto& it : job.items) {
            if (job.cancel) { ok = false; err = tr("Cancelled."); break; }
            string e2;
            if (job.srcLoc.src == Src::Local) {
                if (job.toTrash) { if (!trashMoveIn(job.trashDir, it.path, e2)) { ok = false; err = e2; } }
                else if (!localRemoveRecursive(it.path, e2)) { ok = false; err = e2; }
            } else if (job.srcLoc.src == Src::Trash) {
                // handled by size computed in UI (caller passes trashDir) — permanent
                if (!trashDeleteItem(job.trashDir, it.path, e2)) { ok = false; err = e2; }
            } else if (job.srcLoc.src == Src::Remote) {
                // conn resolved by caller through passSrc host encoding? handled in UI via dstLoc.conn
                ok = false; err = "FTP delete needs a connection."; break;
            }
            if (!ok) break;
        }
    } else {
        // Transfer
        job.status = job.moveMode ? tr("Moving…") : tr("Copying…");
        // resolve conns via thread-local? conns passed through Loc conn ids resolved by UI into pass fields,
        // but we need FtpConn objects: apps embeds them in Job via globals set at enqueue — see runJobFtp below.
        // To keep jobs.cpp self-contained we re-resolve through a UI-provided registry:
        // NOTE: implemented in app.cpp via a global registry pointer.
        const FtpConn* srcConn = job.srcLoc.src == Src::Remote ? jobResolveConn(job.srcLoc.conn) : nullptr;
        const FtpConn* dstConn = job.dstLoc.src == Src::Remote ? jobResolveConn(job.dstLoc.conn) : nullptr;
        // Effective items: the dialogued conflict plan when present, else legacy naming.
        vector<TransferItem> eff;
        if (!job.transferItems.empty()) eff = job.transferItems;
        else {
            for (auto& it0 : job.items) { TransferItem ti; ti.entry = it0; ti.destName = it0.name; eff.push_back(ti); }
        }
        long long total = 0;
        for (auto& ti0 : eff) {
            if (ti0.skip) continue;
            if (job.srcLoc.src == Src::Local) total += localTotalSize(ti0.entry.path);
            else total += ti0.entry.size;
        }
        prog.totalBytes = total;
        int idx = 0;
        for (auto& ti : eff) {
            if (ti.skip) continue;
            auto& it = ti.entry;
            if (job.cancel) { ok = false; err = tr("Cancelled."); break; }
            job.status = string(job.moveMode ? "Moving " : "Copying ") + it.name;
            string dstDir = job.dstLoc.path;
            string e2;
            bool itemOk = true;
            if (job.srcLoc.src == Src::Local && job.dstLoc.src == Src::Local) {
                string dstPath = joinPath(dstDir, ti.destName);
                if (dstPath == it.path) dstPath = uniquePath(dstPath); // same-folder copy: uniquify
                else if (!ti.overwrite && !ti.merge && fileExists(dstPath)) dstPath = uniquePath(dstPath);
                Progress sub; sub.cancelFlag = &job.cancel; sub.baseDone = prog.doneBytes; sub.baseTotal = total; sub.totalBytes = total;
                // localCopyRecursive updates prog.doneBytes directly; feed it a shim via sub then merge
                Progress shim; shim.cancelFlag = &job.cancel;
                itemOk = localCopyRecursive(it.path, dstPath, e2, &shim);
                prog.doneBytes += shim.doneBytes;
                if (itemOk && job.moveMode) localRemoveRecursive(it.path, e2);
            } else if (job.srcLoc.src == Src::Local && job.dstLoc.src == Src::Remote && dstConn) {
                Progress sub; sub.cancelFlag = &job.cancel; sub.baseDone = prog.doneBytes; sub.baseTotal = total;
                itemOk = transferLocalToFtp(job, it.path, dstDir, ti.destName, dstConn, e2, sub);
                prog.doneBytes = sub.doneBytes;
                if (itemOk && job.moveMode) localRemoveRecursive(it.path, e2);
            } else if (job.srcLoc.src == Src::Remote && job.dstLoc.src == Src::Local && srcConn) {
                string dstPath = joinPath(dstDir, it.name);
                if (it.dir) ensureDir(dstPath);
                Progress sub; sub.cancelFlag = &job.cancel; sub.baseDone = prog.doneBytes; sub.baseTotal = total;
                itemOk = transferFtpToLocal(job, it, dstDir, ti.destName, srcConn, e2, sub);
                prog.doneBytes = sub.doneBytes;
                // FTP->local always copies: the remote source is kept.
            } else if (job.srcLoc.src == Src::Remote && job.dstLoc.src == Src::Remote && srcConn && dstConn) {
                if (job.srcLoc.conn == job.dstLoc.conn) {
                    string to = joinPath(dstDir, ti.destName);
                    if (ti.merge && it.dir) {
                        providerForConn(*srcConn)->mkdir(*srcConn, job.passSrc, to, e2); // may exist
                        e2.clear();
                        itemOk = ftpMoveMerge(job, srcConn, job.passSrc, it.path, to, e2);
                        if (itemOk) itemOk = providerForConn(*srcConn)->removeRecursive(*srcConn, job.passSrc, it, e2);
                    } else {
                        if (ti.overwrite && ti.hasDst)
                            providerForConn(*dstConn)->removeRecursive(*dstConn, job.passDst, ti.dstEntry, e2);
                        itemOk = providerForConn(*srcConn)->rename(*srcConn, job.passSrc, it.path, to, e2);
                    }
                } else {
                    // via temp cache file
                    string tmp = job.cacheDir + it.name;
                    ensureDir(job.cacheDir);
                    Progress sub; sub.cancelFlag = &job.cancel;
                    itemOk = providerForConn(*srcConn)->download(*srcConn, job.passSrc, it.path, tmp, e2, &sub);
                    if (itemOk) itemOk = providerForConn(*dstConn)->upload(*dstConn, job.passDst, tmp, joinPath(dstDir, ti.destName), e2, &sub);
                    unlink(tmp.c_str());
                    // Cross-server FTP->FTP always copies: source is kept.
                }
            } else {
                itemOk = false; e2 = "Unsupported transfer.";
            }
            if (!itemOk) { ok = false; err = e2; break; }
            idx++;
            job.pct = total > 0 ? (float)((double)prog.doneBytes / (double)total)
                                : (eff.empty() ? 1.0f : (float)idx / (float)eff.size());
            if (total == 0) job.pct = (float)idx / (float)eff.size();
        }
        prog.pct = job.pct;
    }
    job.pct = ok ? 1.0f : job.pct;
    job.done = true;
    job.failed = !ok;
    job.error = err;
    job.status = ok ? "Done" : (err.empty() ? "Failed" : err);
}

// FTP delete support: UI enqueues DeleteItems with srcLoc Ftp; handle here via registry too.
bool ftpDeleteViaJob(Job& job, string& err) {
    const FtpConn* conn = jobResolveConn(job.srcLoc.conn);
    if (!conn) { err = "Connection not found."; return false; }
    for (auto& it : job.items) {
        if (job.cancel) { err = tr("Cancelled."); return false; }
        string e2;
        if (!providerForConn(*conn)->removeRecursive(*conn, job.passSrc, it, e2)) { err = e2; return false; }
    }
    return true;
}

} // namespace fx::platform
