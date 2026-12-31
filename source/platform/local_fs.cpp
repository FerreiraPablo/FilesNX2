#include "fs.h"
#include "i18n.h"
#include "formats.h"
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <mutex>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

namespace fx::platform {
// ================= Local =================
bool localIsDir(const string& path) {
    struct stat st; return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}
bool localList(const string& path, vector<Entry>& out, string& err) {
    out.clear();
    DIR* d = opendir(path.c_str());
    if (!d) { err = trf("Cannot open folder: %s", strerror(errno)); return false; }
    struct dirent* ent;
    while ((ent = readdir(d)) != nullptr) {
        string name = ent->d_name;
        if (name == "." || name == "..") continue;
        string full = joinPath(path, name);
        struct stat st;
        Entry e; e.name = name; e.path = full;
        if (stat(full.c_str(), &st) == 0) {
            e.dir = S_ISDIR(st.st_mode);
            e.size = (long long)st.st_size;
            e.mtime = (long long)st.st_mtime;
        }
        e.kind = kindForName(name, e.dir);
        if (e.kind == EntryKind::App && !e.dir && extOf(e.name) == "nro") {
            NroMeta m;
            if (nroMetaCached(e.path, e.size, e.mtime, m) && !m.name.empty()) e.displayName = m.name;
        }
        out.push_back(e);
    }
    closedir(d);
    return true;
}
bool localStat(const string& path, Entry& out) {
    struct stat st;
    if (stat(path.c_str(), &st) != 0) return false;
    out.name = baseNameOf(path);
    out.path = path;
    out.dir = S_ISDIR(st.st_mode);
    out.size = (long long)st.st_size;
    out.mtime = (long long)st.st_mtime;
    out.kind = kindForName(out.name, out.dir);
    if (out.kind == EntryKind::App && !out.dir && extOf(out.name) == "nro") {
        NroMeta m;
        if (nroMetaCached(out.path, out.size, out.mtime, m) && !m.name.empty()) out.displayName = m.name;
    }
    return true;
}
bool localMkdir(const string& path, string& err) {
    if (mkdir(path.c_str(), 0777) == 0) return true;
    if (errno == EEXIST) { err = tr("That folder already exists."); return false; }
    err = trf("Could not create folder: %s", strerror(errno));
    return false;
}
bool localRename(const string& from, const string& to, string& err) {
    if (rename(from.c_str(), to.c_str()) == 0) return true;
    err = trf("Could not move: %s", strerror(errno));
    return false;
}
// Idempotent deletion by relative component name: chdir into each folder
// so no operation ever sees a long full path. (Full-path recursion fails
// ENAMETOOLONG partway down deep trees — e.g. self-nested folders left in
// Trash — and deletes nothing.) An already-gone item is success: listings
// can be stale and jobs/listings run on different threads.
static bool removeRecRel(const string& name, string& err) {
    struct stat st;
    if (stat(name.c_str(), &st) != 0) {
        if (errno == ENOENT) return true;
        err = tr("Item not found.");
        return false;
    }
    if (!S_ISDIR(st.st_mode)) {
        if (unlink(name.c_str()) != 0) {
            if (errno == ENOENT) return true;
            err = trf("Could not delete: %s", strerror(errno));
            return false;
        }
        return true;
    }
    if (chdir(name.c_str()) != 0) {
        if (errno == ENOENT) return true;
        err = trf("Could not open folder: %s", strerror(errno));
        return false;
    }
    vector<string> children;
    if (DIR* d = opendir(".")) {
        struct dirent* ent;
        while ((ent = readdir(d)) != nullptr) {
            string n = ent->d_name;
            if (n != "." && n != "..") children.push_back(n);
        }
        closedir(d);
    }
    bool ok = true;
    for (auto& ch : children) {
        if (!removeRecRel(ch, err)) { ok = false; break; }
    }
    if (chdir("..") != 0) return false;
    if (!ok) return false;
    if (rmdir(name.c_str()) != 0) {
        if (errno == ENOENT) return true;
        err = trf("Could not delete folder: %s", strerror(errno));
        return false;
    }
    return true;
}
bool localRemoveRecursive(const string& path, string& err) {
    string base = baseNameOf(path);
    if (base.empty() || base == "." || base == "..") { err = tr("Cannot delete this item."); return false; }
    string parent = dirNameOf(path);
    char cwdBuf[1024];
    bool haveCwd = getcwd(cwdBuf, sizeof(cwdBuf)) != nullptr;
    if (!parent.empty() && chdir(parent.c_str()) != 0) {
        if (errno == ENOENT) return true; // parent (and item) already gone
        err = trf("Could not open folder: %s", strerror(errno));
        return false;
    }
    bool ok = removeRecRel(base, err);
    if (haveCwd) chdir(cwdBuf);
    return ok;
}

long long localTotalSize(const string& path) {
    struct stat st;
    if (stat(path.c_str(), &st) != 0) return 0;
    if (!S_ISDIR(st.st_mode)) return (long long)st.st_size;
    long long total = 0;
    DIR* d = opendir(path.c_str());
    if (!d) return 0;
    struct dirent* ent;
    while ((ent = readdir(d)) != nullptr) {
        string n = ent->d_name;
        if (n == "." || n == "..") continue;
        total += localTotalSize(joinPath(path, n));
    }
    closedir(d);
    return total;
}
static bool copyFile(const string& src, const string& dst, string& err, Progress* prog) {
    FILE* in = fopen(src.c_str(), "rb");
    if (!in) { err = string("Cannot read: ") + baseNameOf(src); return false; }
    FILE* out = fopen(dst.c_str(), "wb");
    if (!out) { fclose(in); err = string("Cannot write: ") + baseNameOf(dst); return false; }
    char buf[65536]; size_t n;
    bool ok = true;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (prog && prog->cancelled()) { ok = false; err = tr("Cancelled."); break; }
        if (fwrite(buf, 1, n, out) != n) { ok = false; err = tr("Disk full or write error."); break; }
        if (prog) prog->doneBytes += (long long)n;
    }
    fclose(in); fclose(out);
    if (!ok) unlink(dst.c_str());
    return ok;
}
bool localCopyRecursive(const string& src, const string& dst, string& err, Progress* prog) {
    struct stat st;
    if (stat(src.c_str(), &st) != 0) { err = tr("Source not found."); return false; }
    if (S_ISDIR(st.st_mode)) {
        // Copying a folder into itself would recurse forever, creating an
        // ever-deeper nest until paths fail. Refuse at the platform layer
        // (callers also filter this in App::enqueueTransfer).
        if (dst == src || startsWith(dst, src + "/")) { err = tr("Can't copy a folder into itself."); return false; }
        if (mkdir(dst.c_str(), 0777) != 0 && errno != EEXIST) {
            err = trf("Could not create folder: %s", strerror(errno)); return false;
        }
        DIR* d = opendir(src.c_str());
        if (!d) { err = tr("Cannot open source folder."); return false; }
        struct dirent* ent; bool ok = true;
        while ((ent = readdir(d)) != nullptr) {
            string n = ent->d_name;
            if (n == "." || n == "..") continue;
            if (!localCopyRecursive(joinPath(src, n), joinPath(dst, n), err, prog)) { ok = false; break; }
        }
        closedir(d);
        return ok;
    }
    return copyFile(src, dst, err, prog);
}
bool isTextLikeFile(const string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    unsigned char buf[8192];
    size_t n = fread(buf, 1, sizeof(buf), f);
    fclose(f);
    if (n == 0) return true; // empty file reads fine as text
    size_t bad = 0;
    for (size_t i = 0; i < n;) {
        unsigned char c = buf[i];
        if (c == 0) return false;
        if (c < 0x20 && c != '\t' && c != '\n' && c != '\r' && c != '\f') return false;
        if (c == 0x7F) return false;
        if (c < 0x80) { i++; continue; }
        int len = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 0;
        if (len == 0) { bad++; i++; continue; }
        if (i + (size_t)len > n) break; // truncated sequence at sample end
        bool ok = true;
        for (int k = 1; k < len; k++)
            if ((buf[i + k] & 0xC0) != 0x80) ok = false;
        if (ok) i += (size_t)len;
        else { bad++; i++; }
    }
    if (bad == 0) return true;
    // Tolerate rare invalid sequences (e.g. Latin-1 text) when the sample
    // is otherwise printable.
    size_t good = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = buf[i];
        if ((c >= 0x20 && c != 0x7F) || c == '\t' || c == '\n' || c == '\r') good++;
    }
    return good * 20 >= n * 19; // >= 95% printable
}

long long localFreeBytes(const string& path) {
    struct statvfs v;
    if (statvfs(path.c_str(), &v) != 0) return -1;
    return (long long)v.f_bavail * (long long)v.f_frsize;
}

// ================= Trash =================
string trashSidecar(const string& trashDir, const string& itemName) {
    return trashDir + itemName + ".trashinfo";
}
bool trashReadMeta(const string& trashDir, const string& itemName, TrashMetaInfo& meta) {
    string text;
    if (!readTextFile(trashSidecar(trashDir, itemName), text)) return false;
    Json j = jsonParse(text);
    auto* orig = j.find("original");
    auto* del = j.find("deletedAt");
    if (!orig) return false;
    meta.originalPath = orig->asStr();
    meta.deletedAt = del ? del->asInt(0) : 0;
    return true;
}
// Legacy trash names were "t<timestamp>-<counter>-<original name>".
// Returns the <original name> part, or "" if n is not in that format.
static string legacyTrashRest(const string& n) {
    if (n.size() < 6 || n[0] != 't') return "";
    size_t i = 1;
    while (i < n.size() && isdigit((unsigned char)n[i])) i++;
    if (i == 1 || i >= n.size() || n[i] != '-') return "";
    i++;
    size_t digitsStart = i;
    while (i < n.size() && isdigit((unsigned char)n[i])) i++;
    if (i == digitsStart || i >= n.size() || n[i] != '-') return "";
    return n.substr(i + 1);
}

// Oldest scheme: "t<timestamp>-<counter>" with no filename part at all.
static bool isLegacyPlainTrashName(const string& n) {
    if (n.size() < 5 || n[0] != 't') return false;
    size_t i = 1;
    while (i < n.size() && isdigit((unsigned char)n[i])) i++;
    if (i == 1 || i >= n.size() || n[i] != '-') return false;
    i++;
    size_t digitsStart = i;
    while (i < n.size() && isdigit((unsigned char)n[i])) i++;
    return i == n.size() && i > digitsStart;
}

// A free trash item name for base (no file and no sidecar with that name):
// the plain name when possible, "name 2.ext", "name 3.ext", ... otherwise.
static string trashUniqueName(const string& trashDir, const string& baseIn) {
    string base = baseIn.size() > 180 ? baseIn.substr(0, 180) : baseIn;
    if (!fileExists(trashDir + base) && !fileExists(trashSidecar(trashDir, base))) return base;
    string ext = extOf(base);
    string stem = ext.empty() ? base : base.substr(0, base.size() - ext.size() - 1);
    for (int i = 2; i < 10000; i++) {
        string cand = stem + " " + std::to_string(i) + (ext.empty() ? "" : "." + ext);
        if (!fileExists(trashDir + cand) && !fileExists(trashSidecar(trashDir, cand))) return cand;
    }
    return base + " copy";
}

// Serializes listings across threads (UI, listing worker, job runner):
// the legacy-name migration renames items+sidecars, which must never race
// another listing (stale names -> ghost entries / failed deletes).
static std::mutex g_trashListMutex;

bool trashList(const string& trashDir, vector<Entry>& out, string& err) {
    std::lock_guard<std::mutex> lk(g_trashListMutex);
    out.clear();
    DIR* d = opendir(trashDir.c_str());
    if (!d) { err = tr("Trash is unavailable."); return false; }
    vector<string> names;
    struct dirent* ent;
    while ((ent = readdir(d)) != nullptr) {
        string n = ent->d_name;
        if (n == "." || n == ".." || endsWith(n, ".trashinfo")) continue;
        names.push_back(n);
    }
    closedir(d);
    // Read each sidecar once and keep it alongside the listing: trashList
    // runs on every refresh, so per-item sidecar IO is paid constantly.
    vector<TrashMetaInfo> metas(names.size());
    vector<char> metaOk(names.size(), 0);
    // Migrate legacy timestamp-prefixed entries to their plain original
    // filename (only when the sidecar confirms that original name), so the
    // trash folder itself shows real names only. Sidecar moves with the
    // item, so Restore keeps working exactly as before.
    for (size_t i = 0; i < names.size(); i++) {
        string& n = names[i];
        TrashMetaInfo& meta = metas[i];
        if (!trashReadMeta(trashDir, n, meta)) continue;
        metaOk[i] = 1;
        string rest = legacyTrashRest(n);
        if (rest.empty()) {
            if (!isLegacyPlainTrashName(n)) continue;
            rest = baseNameOf(meta.originalPath); // oldest scheme: name lives only in the sidecar
        }
        if (rest.empty() || baseNameOf(meta.originalPath) != rest) continue;
        string target = trashUniqueName(trashDir, rest);
        string oldSide = trashSidecar(trashDir, n), newSide = trashSidecar(trashDir, target);
        if (rename(oldSide.c_str(), newSide.c_str()) != 0) continue;
        if (rename((trashDir + n).c_str(), (trashDir + target).c_str()) != 0) {
            rename(newSide.c_str(), oldSide.c_str()); // roll back
            continue;
        }
        n = target;
    }
    for (size_t i = 0; i < names.size(); i++) {
        const string& n = names[i];
        Entry e;
        e.path = n; // item name inside trash
        if (metaOk[i]) {
            e.name = baseNameOf(metas[i].originalPath);
            e.mtime = metas[i].deletedAt;
        } else {
            string rest = legacyTrashRest(n);
            e.name = rest.empty() ? n : rest;
        }
        // Direct stat only: localStat would overwrite e.path/e.name (internal
        // item name, sidecar original name) and parse .nro metadata, and a
        // recursive localTotalSize walk per folder made every trash refresh
        // crawl through the whole deleted tree. Trash shows no sizes at all,
        // and folder sizes are not shown anywhere.
        struct stat st;
        if (stat(joinPath(trashDir, n).c_str(), &st) != 0) continue; // vanished concurrently: never list ghosts
        e.dir = S_ISDIR(st.st_mode);
        e.size = (long long)st.st_size;
        if (e.mtime == 0) e.mtime = (long long)st.st_mtime;
        e.kind = kindForName(e.name, e.dir);
        out.push_back(e);
    }
    return true;
}
bool trashMoveIn(const string& trashDir, const string& localPath, string& err) {
    ensureDir(trashDir);
    // Trash entries keep their plain original filename (uniquified only on
    // collision) so they stay recognizable everywhere; the .trashinfo
    // sidecar beside the item records the exact original path for restore.
    string item = trashUniqueName(trashDir, baseNameOf(localPath));
    string dst = trashDir + item;
    if (rename(localPath.c_str(), dst.c_str()) != 0) {
        // cross-filesystem shouldn't happen (same SD), fall back to copy+delete
        if (!localCopyRecursive(localPath, dst, err, nullptr)) return false;
        string e2; if (!localRemoveRecursive(localPath, e2)) { err = e2; return false; }
    }
    Json j; j.type = Json::Obj;
    Json a; a.type = Json::Str; a.s = localPath; j.obj.push_back({"original", a});
    Json b; b.type = Json::Num; b.n = (double)nowSeconds(); j.obj.push_back({"deletedAt", b});
    Json c; c.type = Json::Str; c.s = baseNameOf(localPath); j.obj.push_back({"name", c});
    writeTextFile(trashSidecar(trashDir, item), jsonStringify(j));
    return true;
}
bool trashRestore(const string& trashDir, const string& itemName, string& err) {
    TrashMetaInfo meta;
    if (!trashReadMeta(trashDir, itemName, meta) || meta.originalPath.empty()) {
        err = tr("Restore info is missing for this item."); return false;
    }
    string parent = dirNameOf(meta.originalPath);
    if (!parent.empty()) ensureDir(parent);
    string dst = uniquePath(meta.originalPath);
    if (rename((trashDir + itemName).c_str(), dst.c_str()) != 0) {
        err = string("Could not restore: ") + strerror(errno); return false;
    }
    unlink(trashSidecar(trashDir, itemName).c_str());
    return true;
}
bool trashDeleteItem(const string& trashDir, const string& itemName, string& err) {
    bool ok = localRemoveRecursive(trashDir + itemName, err);
    if (ok) unlink(trashSidecar(trashDir, itemName).c_str());
    return ok;
}

void cleanupOrphanFiles(const string& trashDir, const string& cacheDir) {
    // 1) Legacy trash-name migration happens inside trashList.
    vector<Entry> items;
    string err;
    trashList(trashDir, items, err);
    // 2) Orphan sidecars: a .trashinfo whose data item no longer exists.
    if (DIR* d = opendir(trashDir.c_str())) {
        vector<string> sidecars;
        struct dirent* ent;
        while ((ent = readdir(d)) != nullptr) {
            string n = ent->d_name;
            if (endsWith(n, ".trashinfo")) sidecars.push_back(n);
        }
        closedir(d);
        for (auto& s : sidecars) {
            string item = s.substr(0, s.size() - strlen(".trashinfo"));
            if (!item.empty() && !fileExists(trashDir + item)) unlink((trashDir + s).c_str());
        }
    }
    // 3) Stale cache temps from previous sessions (viewer/text/extract/
    //    transfer temp files). No jobs or viewers run yet at startup.
    if (DIR* d = opendir(cacheDir.c_str())) {
        vector<string> temps;
        struct dirent* ent;
        while ((ent = readdir(d)) != nullptr) {
            string n = ent->d_name;
            if (n == "." || n == "..") continue;
            temps.push_back(n);
        }
        closedir(d);
        for (auto& t : temps) {
            string full = cacheDir + t;
            if (!localIsDir(full)) unlink(full.c_str());
        }
    }
}


} // namespace fx::platform
