#include "fs.h"
#include "i18n.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <netdb.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <poll.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <map>
#include <minizip/unzip.h>
#ifdef __SWITCH__
#include <switch.h>
// Defined in main.cpp (libnx reads it at exit; 0 = hand over to hbloader).
extern "C" u32 __nx_applet_exit_mode;
#endif

// One-time network init. Runs before main() from userAppInit (the pattern
// libounce/ftpd-style S2 apps use: services up before any app thread exists),
// with an explicit SocketInitConfig (BsdServiceType_User, 3 sessions,
// generous buffers). No logging inside the init itself: the log file is not
// usable yet during userAppInit; results are recorded and traced later by
// ensureNetworkInit() once main is running. DNS (getaddrinfo) still happens
// separately on the main thread — see resolveHostIp.
static Result g_nifmRc = 0, g_sockRc = 0;
static bool g_netInitDone = false;
static bool g_netExited = false;
static bool g_netLogged = false;
static void networkInitOnce() {
    static std::once_flag once;
    std::call_once(once, []() {
#ifdef __SWITCH__
        g_nifmRc = nifmInitialize(NifmServiceType_User);
        SocketInitConfig cfg{};
        cfg.tcp_tx_buf_size = 1 * 1024 * 1024;
        cfg.tcp_rx_buf_size = 1 * 1024 * 1024;
        cfg.tcp_tx_buf_max_size = 4 * 1024 * 1024;
        cfg.tcp_rx_buf_max_size = 4 * 1024 * 1024;
        cfg.udp_tx_buf_size = 0x2400;
        cfg.udp_rx_buf_size = 0xA500;
        cfg.sb_efficiency = 8;
        cfg.num_bsd_sessions = 3;
        cfg.bsd_service_type = BsdServiceType_User;
        g_sockRc = socketInitialize(&cfg);
#endif
        g_netInitDone = true;
    });
}

namespace fx {
void networkPreInit() { networkInitOnce(); }
void ensureNetworkInit() {
    networkInitOnce();
    if (!g_netLogged) {
        g_netLogged = true;
        char buf[96];
        snprintf(buf, sizeof(buf), "net: nifmInitialize rc=0x%X socketInitialize rc=0x%X",
                 (unsigned)g_nifmRc, (unsigned)g_sockRc);
        bootLog(buf);
    }
}
void ensureNetworkExit() {
#ifdef __SWITCH__
    if (!g_netInitDone || g_netExited) return;
    g_netExited = true;
    socketExit();
    nifmExit();
#endif
}

// ================= Local =================
// Display-name (.nro title) lookups happen on every listing/stat, so cache
// parses keyed by path+size+mtime (bounded; cleared wholesale when full).
// Main-thread only: the thumbnail worker and launch path parse directly.
struct NroMetaCacheEntry { long long size = 0, mtime = 0; bool ok = false; NroMeta meta; };
static bool nroMetaCached(const string& path, long long size, long long mtime, NroMeta& out) {
    static std::map<string, NroMetaCacheEntry> cache;
    auto it = cache.find(path);
    if (it != cache.end() && it->second.size == size && it->second.mtime == mtime) {
        out = it->second.meta;
        return it->second.ok;
    }
    bool ok = nroParseMeta(path, out);
    if (cache.size() > 512) cache.clear();
    cache[path] = NroMetaCacheEntry{size, mtime, ok, out};
    return ok;
}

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
static bool removeRec(const string& path, string& err) {
    struct stat st;
    if (stat(path.c_str(), &st) != 0) { err = tr("Item not found."); return false; }
    if (S_ISDIR(st.st_mode)) {
        DIR* d = opendir(path.c_str());
        if (d) {
            struct dirent* ent;
            while ((ent = readdir(d)) != nullptr) {
                string n = ent->d_name;
                if (n == "." || n == "..") continue;
                if (!removeRec(joinPath(path, n), err)) { closedir(d); return false; }
            }
            closedir(d);
        }
        if (rmdir(path.c_str()) != 0) { err = trf("Could not delete folder: %s", strerror(errno)); return false; }
    } else {
        if (unlink(path.c_str()) != 0) { err = trf("Could not delete: %s", strerror(errno)); return false; }
    }
    return true;
}
bool localRemoveRecursive(const string& path, string& err) { return removeRec(path, err); }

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

bool trashList(const string& trashDir, vector<Entry>& out, string& err) {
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
    // Migrate legacy timestamp-prefixed entries to their plain original
    // filename (only when the sidecar confirms that original name), so the
    // trash folder itself shows real names only. Sidecar moves with the
    // item, so Restore keeps working exactly as before.
    for (auto& n : names) {
        TrashMetaInfo meta;
        if (!trashReadMeta(trashDir, n, meta)) continue;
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
    for (auto& n : names) {
        Entry e;
        e.path = n; // item name inside trash
        TrashMetaInfo meta;
        if (trashReadMeta(trashDir, n, meta)) {
            e.name = baseNameOf(meta.originalPath);
            e.mtime = meta.deletedAt;
        } else {
            string rest = legacyTrashRest(n);
            e.name = rest.empty() ? n : rest;
        }
        string full = joinPath(trashDir, n);
        // NOTE: stat into a scratch entry only — localStat(e) would overwrite
        // e.path (internal item name) and e.name (sidecar original name),
        // breaking display, Restore, and permanent delete from Trash.
        {
            Entry st2;
            if (localStat(full, st2)) {
                e.dir = st2.dir; e.size = localTotalSize(full);
                if (e.mtime == 0) e.mtime = st2.mtime;
            }
        }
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

// ================= .nro metadata & launch =================
// Layout (libnx <switch/nro.h>): NroStart + NroHeader at offset 0, then at
// header.size an NroAssetHeader { icon, nacp, romfs } describing the sections
// that follow it. The nacp's first language entry holds title/author and
// display_version sits at a fixed offset in NacpStruct. Icon bytes are raw
// JPEG/PNG, loaded lazily via the stored offset/size (same approach as
// Sphaira's nro.cpp).
static string nacpStr(const char* buf, size_t cap) {
    size_t n = 0;
    while (n < cap && buf[n] != '\0') n++;
    return string(buf, n);
}

struct NroFileHead { NroStart start; NroHeader header; };

bool nroParseMeta(const string& path, NroMeta& out) {
    out = NroMeta{};
#ifdef __SWITCH__
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    NroFileHead data{};
    bool ok = fread(&data, sizeof(data), 1, f) == 1 && data.header.magic == NROHEADER_MAGIC;
    if (ok) {
        out.is32bit = ((data.start.unused >> 24) & 0xFF) == 0xEA; // A32 branch vs A64
        if (fseek(f, (long)data.header.size, SEEK_SET) == 0) {
            NroAssetHeader asset{};
            if (fread(&asset, sizeof(asset), 1, f) == 1 && asset.magic == NROASSETHEADER_MAGIC) {
                out.valid = true;
                out.iconOffset = (unsigned long long)data.header.size + asset.icon.offset;
                out.iconSize = (unsigned long long)asset.icon.size;
                if (asset.nacp.offset > 0 && asset.nacp.size >= sizeof(NacpLanguageEntry) &&
                    fseek(f, (long)(data.header.size + asset.nacp.offset), SEEK_SET) == 0) {
                    NacpLanguageEntry lang{};
                    if (fread(&lang, sizeof(lang), 1, f) == 1) {
                        out.name = nacpStr(lang.name, sizeof(lang.name));
                        out.author = nacpStr(lang.author, sizeof(lang.author));
                    }
                    size_t verOff = (size_t)data.header.size + (size_t)asset.nacp.offset +
                                    offsetof(NacpStruct, display_version);
                    if (fseek(f, (long)verOff, SEEK_SET) == 0) {
                        char ver[0x10]{};
                        if (fread(ver, 1, sizeof(ver) - 1, f) > 0) out.version = nacpStr(ver, sizeof(ver));
                    }
                }
            }
        }
    }
    fclose(f);
    return ok;
#else
    (void)path; (void)out;
    return false;
#endif
}

bool nroReadIcon(const string& path, const NroMeta& meta, vector<unsigned char>& out) {
    out.clear();
    if (!meta.valid || meta.iconSize == 0 || meta.iconSize > 1024 * 1024) return false;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    bool ok = false;
    if (fseek(f, (long)meta.iconOffset, SEEK_SET) == 0) {
        out.resize((size_t)meta.iconSize);
        ok = fread(out.data(), 1, out.size(), f) == out.size();
        if (!ok) out.clear();
    }
    fclose(f);
    return ok;
}

bool nroLaunch(const string& path, string& err) {
#ifdef __SWITCH__
    if (!envHasNextLoad()) {
        err = tr("Launching apps needs the hbmenu loader environment");
        return false;
    }
    string p = path;
    if (p.compare(0, 5, "sdmc:") != 0) p = "sdmc:" + p;
    // argv[0] is the quoted path itself (hbloader convention, as in Sphaira).
    string args = p.find(' ') != string::npos ? "\"" + p + "\"" : p;
    Result rc = envSetNextLoad(p.c_str(), args.c_str());
    if (R_FAILED(rc)) {
        char buf[64];
        snprintf(buf, sizeof(buf), "Launch failed (0x%X)", (unsigned)rc);
        err = buf;
        return false;
    }
    // Hand control to the loader on exit instead of popping to HOME.
    ::__nx_applet_exit_mode = 0;
    return true;
#else
    (void)path;
    err = tr("Launching is only available on console");
    return false;
#endif
}

// ================= FTP (raw sockets) =================
// libcurl is unusable for FTP on S2: its threaded resolver and connect path
// crash the process (boot.log: "timeout on name lookup is not supported",
// then death inside curl_easy_perform / connect). This is a small BSD-socket
// FTP client instead (non-blocking connect + poll slices, the pattern
// Chiral-FTP uses on S2). FTPS is not available in this build.

// Connect completion is waited on with poll(POLLOUT) (see tcpConnectNb);
// control/data reads slice on a 250ms SO_RCVTIMEO. sleepMs backs the
// active-mode accept loop only.
static void sleepMs(int ms) {
#ifdef __SWITCH__
    // Busy-wait on the system tick (short slices only).
    u64 start = svcGetSystemTick();
    u64 ticks = (u64)ms * (armGetSystemTickFreq() / 1000ULL);
    while (svcGetSystemTick() - start < ticks) {
    }
#else
    usleep(ms * 1000);
#endif
}

static bool tcpConnectNb(const string& ip, int port, int timeoutMs, Progress* prog, int& fdOut, string& err) {
    fdOut = -1;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) { err = string("socket() failed: ") + strerror(errno); return false; }
    sockaddr_in sa{};
#ifdef __SWITCH__
    sa.sin_len = sizeof(sa);
#endif
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, ip.c_str(), &sa.sin_addr) != 1) { err = trf("Bad address: %s", ip.c_str()); close(fd); return false; }
    int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    int crc = connect(fd, (sockaddr*)&sa, sizeof(sa));
    if (crc != 0) {
        // Completion via poll(POLLOUT) + SO_ERROR (the Chiral-FTP pattern).
        // getpeername never reports success on this stack even once the
        // handshake completes, which made every connect time out.
        int waited = 0;
        for (;;) {
            if (prog && prog->cancelled()) { err = tr("Cancelled."); close(fd); return false; }
            pollfd pfd{fd, POLLOUT, 0};
            int n = poll(&pfd, 1, 50);
            waited += 50;
            if (n > 0) {
                int soerr = 0;
                socklen_t elen = sizeof(soerr);
                int gsRc = getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &elen);
                if (gsRc == 0 && soerr != 0) {
                    err = string("connect failed: ") + strerror(soerr);
                    close(fd);
                    return false;
                }
                if (gsRc == 0) break; // connected
                if (pfd.revents & POLLERR) {
                    err = "connect failed";
                    close(fd);
                    return false;
                }
            } else if (n < 0 && errno != EINTR) {
                err = string("connect failed: ") + strerror(errno);
                close(fd);
                return false;
            }
            if (waited >= timeoutMs) { err = tr("Connection timed out."); close(fd); return false; }
        }
    }
    fcntl(fd, F_SETFL, flags);
    timeval tvRecv{0, 250000}; // 250ms: recv loops slice on this for cancel checks
    timeval tvSend{30, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tvRecv, sizeof(tvRecv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tvSend, sizeof(tvSend));
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    fdOut = fd;
    return true;
}

struct FtpCtl {
    int fd = -1;
    string buf;
    string peerIp;
};

static void closeCtl(FtpCtl& c) {
    if (c.fd >= 0) { close(c.fd); c.fd = -1; }
}

static bool ctlFill(FtpCtl& c, Progress* prog, string& err) {
    int waited = 0;
    while (waited < 30000) {
        if (prog && prog->cancelled()) { err = tr("Cancelled."); return false; }
        char tmp[4096];
        ssize_t r = recv(c.fd, tmp, sizeof(tmp), 0);
        if (r > 0) { c.buf.append(tmp, (size_t)r); return true; }
        if (r == 0) { err = tr("Server closed the connection."); return false; }
        int e = errno;
        if (e == EINTR) continue;
        if (e == EAGAIN || e == EWOULDBLOCK) { waited += 250; continue; }
        err = string("recv failed: ") + strerror(e);
        return false;
    }
    err = tr("Timed out waiting for server.");
    return false;
}

static bool ctlLine(FtpCtl& c, string& line, Progress* prog, string& err) {
    for (;;) {
        size_t nl = c.buf.find('\n');
        if (nl != string::npos) {
            line = c.buf.substr(0, nl);
            c.buf.erase(0, nl + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            return true;
        }
        if (!ctlFill(c, prog, err)) return false;
    }
}

static bool sendAllFd(int fd, const string& data, string& err) {
    size_t off = 0;
    while (off < data.size()) {
        ssize_t n = send(fd, data.data() + off, data.size() - off, 0);
        if (n > 0) { off += (size_t)n; continue; }
        if (n < 0 && errno == EINTR) continue;
        err = string("send failed: ") + strerror(errno);
        return false;
    }
    return true;
}

static int replyCodeOf(const string& line) {
    if (line.size() < 3 || !isdigit((unsigned char)line[0]) || !isdigit((unsigned char)line[1]) || !isdigit((unsigned char)line[2])) return 0;
    return atoi(line.substr(0, 3).c_str());
}

static bool readReply(FtpCtl& c, int& code, string& reply, Progress* prog, string& err) {
    string line;
    if (!ctlLine(c, line, prog, err)) return false;
    reply = line;
    code = replyCodeOf(line);
    if (line.size() > 3 && line[3] == '-') {
        for (;;) {
            string l2;
            if (!ctlLine(c, l2, prog, err)) return false;
            reply += "\n" + l2;
            int c2 = replyCodeOf(l2);
            if (c2 == code && (l2.size() == 3 || l2[3] == ' ')) break;
        }
    }
    return true;
}

// Read replies until a final (>=200) one, skipping 1xx preliminaries.
static bool readFinalReply(FtpCtl& c, int& code, string& reply, Progress* prog, string& err) {
    for (;;) {
        if (!readReply(c, code, reply, prog, err)) return false;
        if (code >= 200 || code == 0) return true;
    }
}

static bool sendCmd(FtpCtl& c, const string& cmd, int& code, string& reply, Progress* prog, string& err) {
    if (!sendAllFd(c.fd, cmd + "\r\n", err)) return false;
    return readReply(c, code, reply, prog, err);
}

static string firstLineOf(const string& s) {
    size_t p = s.find('\n');
    return p == string::npos ? s : s.substr(0, p);
}

static bool ftpLogin(const FtpConn& conn, const string& pass, FtpCtl& c, string& err, Progress* prog) {
    if (conn.ftps) { err = tr("FTPS is not available in this build."); return false; }
    networkInitOnce();
    std::string ip = conn.resolvedIp.empty() ? resolveHostIp(conn.host) : conn.resolvedIp;
    if (ip.empty()) { err = trf("Could not resolve host: %s", conn.host.c_str()); return false; }
    c.peerIp = ip;
    if (!tcpConnectNb(ip, conn.port, 15000, prog, c.fd, err)) return false;
    int code = 0;
    string reply;
    if (!readReply(c, code, reply, prog, err)) { closeCtl(c); return false; }
    { char b[64]; snprintf(b, sizeof(b), "ftp: greeting code=%d", code); bootLog(b); }
    if (code != 220) { err = trf("Server greeting failed (%d)", code); closeCtl(c); return false; }
    if (!sendCmd(c, "USER " + conn.user, code, reply, prog, err)) { closeCtl(c); return false; }
    if (code == 331) {
        if (!sendCmd(c, "PASS " + pass, code, reply, prog, err)) { closeCtl(c); return false; }
    }
    { char b[64]; snprintf(b, sizeof(b), "ftp: login code=%d", code); bootLog(b); }
    if (code != 230) {
        err = trf("Login failed (%d) %s", code, firstLineOf(reply).c_str());
        closeCtl(c);
        return false;
    }
    int tcode = 0;
    string treply;
    sendCmd(c, "TYPE I", tcode, treply, prog, err); // non-fatal if refused
    err.clear();
    return true;
}

static void ftpQuit(FtpCtl& c) {
    if (c.fd >= 0) {
        string e;
        sendAllFd(c.fd, "QUIT\r\n", e);
        closeCtl(c);
    }
}

// Prepare a data channel. Passive: dataFd connected before the transfer
// command. Active: listenFd listening, accept after the command (PORT sent).
static bool beginData(FtpCtl& c, const FtpConn& conn, int& dataFd, int& listenFd, string& err, Progress* prog) {
    dataFd = -1;
    listenFd = -1;
    int code = 0;
    string reply;
    if (conn.passive) {
        int port = 0;
        string ip = c.peerIp;
        bool got = false;
        if (sendCmd(c, "EPSV", code, reply, prog, err) && code == 229) {
            size_t o = reply.find('('), cl = reply.find(')', o);
            if (o != string::npos && cl != string::npos && cl > o + 4) {
                char d = reply[o + 1];
                string inside = reply.substr(o + 1, cl - o - 1);
                vector<string> toks;
                size_t p0 = 0;
                for (;;) {
                    size_t q = inside.find(d, p0);
                    if (q == string::npos) { toks.push_back(inside.substr(p0)); break; }
                    toks.push_back(inside.substr(p0, q - p0));
                    p0 = q + 1;
                }
                if (toks.size() >= 5 && !toks[3].empty()) { port = atoi(toks[3].c_str()); got = port > 0; }
            }
        }
        if (!got) {
            if (!sendCmd(c, "PASV", code, reply, prog, err)) return false;
            if (code != 227) { err = trf("Passive mode refused (%d)", code); return false; }
            int h1, h2, h3, h4, p1, p2;
            size_t o = reply.find('(');
            if (o == string::npos || sscanf(reply.c_str() + o + 1, "%d,%d,%d,%d,%d,%d", &h1, &h2, &h3, &h4, &p1, &p2) != 6) {
                err = tr("Bad PASV reply.");
                return false;
            }
            ip = std::to_string(h1) + "." + std::to_string(h2) + "." + std::to_string(h3) + "." + std::to_string(h4);
            port = p1 * 256 + p2;
        }
        if (!tcpConnectNb(ip, port, 15000, prog, dataFd, err)) {
            if (ip != c.peerIp) return tcpConnectNb(c.peerIp, port, 15000, prog, dataFd, err);
            return false;
        }
        bootLog("ftp: data connected (passive)");
        return true;
    }
    // Active mode
    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    if (lfd < 0) { err = string("socket() failed: ") + strerror(errno); return false; }
    sockaddr_in la{};
#ifdef __SWITCH__
    la.sin_len = sizeof(la);
#endif
    la.sin_family = AF_INET;
    la.sin_addr.s_addr = htonl(INADDR_ANY);
    la.sin_port = 0;
    if (bind(lfd, (sockaddr*)&la, sizeof(la)) != 0 || listen(lfd, 1) != 0) {
        err = string("listen failed: ") + strerror(errno);
        close(lfd);
        return false;
    }
    socklen_t ll = sizeof(la);
    if (getsockname(lfd, (sockaddr*)&la, &ll) != 0) { err = tr("getsockname failed"); close(lfd); return false; }
    // Local address the server should call back: discover via a UDP
    // "connect" to the peer (sends nothing, just picks the egress iface).
    unsigned int hip = 0;
    {
        int ufd = socket(AF_INET, SOCK_DGRAM, 0);
        if (ufd >= 0) {
            sockaddr_in usa{};
#ifdef __SWITCH__
            usa.sin_len = sizeof(usa);
#endif
            usa.sin_family = AF_INET;
            usa.sin_port = htons((uint16_t)conn.port);
            inet_pton(AF_INET, c.peerIp.c_str(), &usa.sin_addr);
            if (connect(ufd, (sockaddr*)&usa, sizeof(usa)) == 0) {
                sockaddr_in loc{};
                socklen_t ll2 = sizeof(loc);
                if (getsockname(ufd, (sockaddr*)&loc, &ll2) == 0)
                    hip = (unsigned int)ntohl(loc.sin_addr.s_addr);
            }
            close(ufd);
        }
    }
    if (!hip) { err = tr("Active mode: no local address."); close(lfd); return false; }
    unsigned int prt = (unsigned int)ntohs(la.sin_port);
    char cmd[96];
    snprintf(cmd, sizeof(cmd), "PORT %u,%u,%u,%u,%u,%u",
             (hip >> 24) & 255, (hip >> 16) & 255, (hip >> 8) & 255, hip & 255,
             (prt >> 8) & 255, prt & 255);
    if (!sendCmd(c, cmd, code, reply, prog, err) || code != 200) {
        if (err.empty()) err = trf("PORT refused (%d)", code);
        close(lfd);
        return false;
    }
    listenFd = lfd;
    return true;
}

static bool acceptData(int listenFd, int& dataFd, Progress* prog, string& err) {
    int lflags = fcntl(listenFd, F_GETFL, 0);
    fcntl(listenFd, F_SETFL, lflags | O_NONBLOCK);
    int waited = 0;
    while (waited < 30000) {
        if (prog && prog->cancelled()) { err = tr("Cancelled."); return false; }
        dataFd = accept(listenFd, nullptr, nullptr);
        if (dataFd >= 0) {
            timeval tvRecv{0, 250000};
            timeval tvSend{30, 0};
            setsockopt(dataFd, SOL_SOCKET, SO_RCVTIMEO, &tvRecv, sizeof(tvRecv));
            setsockopt(dataFd, SOL_SOCKET, SO_SNDTIMEO, &tvSend, sizeof(tvSend));
            return true;
        }
        int e = errno;
        if (e == EINTR) continue;
        if (e == EAGAIN || e == EWOULDBLOCK) { sleepMs(50); waited += 50; continue; }
        err = string("accept failed: ") + strerror(e);
        return false;
    }
    err = tr("Timed out waiting for data connection.");
    return false;
}

static bool recvDataAll(int fd, string* mem, FILE* file, Progress* prog, long long totalSize, string& err) {
    char tmp[16384];
    long long doneBytes = 0;
    int idle = 0;
    for (;;) {
        if (prog && prog->cancelled()) { err = tr("Cancelled."); return false; }
        ssize_t r = recv(fd, tmp, sizeof(tmp), 0);
        if (r > 0) {
            idle = 0;
            if (mem) mem->append(tmp, (size_t)r);
            if (file) fwrite(tmp, 1, (size_t)r, file);
            doneBytes += r;
            if (prog) {
                prog->totalBytes = totalSize;
                prog->doneBytes = doneBytes;
                prog->pct = totalSize > 0 ? (float)((double)doneBytes / (double)totalSize) : -1;
            }
            continue;
        }
        if (r == 0) return true;
        int e = errno;
        if (e == EINTR) continue;
        if (e == EAGAIN || e == EWOULDBLOCK) {
            idle += 250; // socket RCVTIMEO is 250ms
            if (idle > 30000) { err = tr("Data connection timed out."); return false; }
            continue;
        }
        err = string("recv failed: ") + strerror(e);
        return false;
    }
}

static bool sendDataFile(int fd, FILE* f, long long size, Progress* prog, string& err) {
    char tmp[16384];
    long long doneBytes = 0;
    for (;;) {
        if (prog && prog->cancelled()) { err = tr("Cancelled."); return false; }
        size_t r = fread(tmp, 1, sizeof(tmp), f);
        if (r == 0) {
            if (feof(f)) break;
            err = tr("Read failed.");
            return false;
        }
        size_t off = 0;
        while (off < r) {
            ssize_t n = send(fd, tmp + off, r - off, 0);
            if (n > 0) { off += (size_t)n; continue; }
            if (n < 0 && errno == EINTR) continue;
            err = string("send failed: ") + strerror(errno);
            return false;
        }
        doneBytes += (long long)r;
        if (prog) {
            prog->totalBytes = size;
            prog->doneBytes = doneBytes;
            prog->pct = size > 0 ? (float)((double)doneBytes / (double)size) : -1;
        }
    }
    return true;
}


std::string resolveHostIp(const std::string& host) {
    if (host.empty()) return "";
    in_addr a4;
    if (inet_pton(AF_INET, host.c_str(), &a4) == 1) return host;
    bootLog("net: getaddrinfo begin");
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    int gai = getaddrinfo(host.c_str(), nullptr, &hints, &res);
    std::string ip;
    if (gai == 0 && res) {
        if (res->ai_family == AF_INET) {
            char b2[64] = {0};
            if (inet_ntop(AF_INET, &((sockaddr_in*)res->ai_addr)->sin_addr, b2, sizeof(b2))) ip = b2;
        }
    }
    if (res) freeaddrinfo(res);
    char buf[128];
    snprintf(buf, sizeof(buf), "net: getaddrinfo rc=%d ip=%s", gai, ip.c_str());
    bootLog(buf);
    return ip;
}

// Parse one LIST line (unix or windows). Returns false if unparseable.
static bool parseListLine(const string& line, bool& isDir, long long& size, long long& mtime, string& name) {
    // Windows: MM-DD-YY  hh:mmAM  <DIR>  name   |   MM-DD-YY hh:mmAM size name
    if (line.size() > 8 && isdigit((unsigned char)line[0]) && isdigit((unsigned char)line[1]) &&
        line[2] == '-' && isdigit((unsigned char)line[3]) && isdigit((unsigned char)line[4]) && line[5] == '-') {
        int mon = atoi(line.substr(0,2).c_str());
        int day = atoi(line.substr(3,2).c_str());
        int yy = atoi(line.substr(6,2).c_str());
        // tokenise rest
        vector<string> toks; string cur;
        for (size_t i = 8; i <= line.size(); i++) {
            if (i == line.size() || line[i] == ' ' || line[i] == '\t') {
                if (!cur.empty()) { toks.push_back(cur); cur.clear(); }
            } else cur += line[i];
        }
        if (toks.size() < 3) return false;
        // toks: [time, markerOrSize, name...]
        isDir = (toks[1] == "<DIR>");
        size = isDir ? 0 : atoll(toks[1].c_str());
        name.clear();
        for (size_t i = 2; i < toks.size(); i++) { if (i > 2) name += " "; name += toks[i]; }
        // time: parse hh:mmAM
        int hh = 0, mm = 0;
        if (sscanf(toks[0].c_str(), "%d:%d", &hh, &mm) == 2) {
            bool pm = toks[0].find("PM") != string::npos || toks[0].find("pm") != string::npos;
            if (pm && hh < 12) hh += 12;
            if (!pm && hh == 12) hh = 0;
        }
        struct tm tmv{}; tmv.tm_year = (yy < 70 ? 2000+yy : 1900+yy) - 1900;
        tmv.tm_mon = mon - 1; tmv.tm_mday = day; tmv.tm_hour = hh; tmv.tm_min = mm; tmv.tm_isdst = -1;
        mtime = (long long)mktime(&tmv);
        return !name.empty();
    }
    // Unix: perms links owner group size Mon DD YYYY-or-HH:MM name
    vector<string> toks; string cur; size_t namePos = string::npos;
    for (size_t i = 0; i <= line.size(); i++) {
        if (i == line.size() || line[i] == ' ' || line[i] == '\t') {
            if (!cur.empty() && toks.size() < 8) toks.push_back(cur);
            cur.clear();
            if (toks.size() == 8) { namePos = i; break; }
        } else cur += line[i];
    }
    if (toks.size() != 8) return false;
    char pc = toks[0][0];
    if (pc != 'd' && pc != '-' && pc != 'l') return false;
    isDir = (pc == 'd');
    size = atoll(toks[4].c_str());
    name = line.substr(namePos);
    while (!name.empty() && (name[0] == ' ' || name[0] == '\t')) name.erase(name.begin());
    if (pc == 'l') {
        size_t arrow = name.find(" -> ");
        if (arrow != string::npos) name = name.substr(0, arrow);
        isDir = false;
    }
    static const char* months[] = {"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
    int mon = 0;
    for (int i = 0; i < 12; i++) if (toks[5] == months[i]) mon = i + 1;
    int day = atoi(toks[6].c_str());
    int year = 0, hh = 0, mm = 0;
    if (toks[7].find(':') != string::npos) {
        sscanf(toks[7].c_str(), "%d:%d", &hh, &mm);
        time_t now = time(nullptr); struct tm ntm; localtime_r(&now, &ntm);
        year = ntm.tm_year + 1900;
        struct tm tmv{}; tmv.tm_year = year - 1900; tmv.tm_mon = mon - 1; tmv.tm_mday = day;
        tmv.tm_hour = hh; tmv.tm_min = mm; tmv.tm_isdst = -1;
        mtime = (long long)mktime(&tmv);
        if (mtime > (long long)now + 86400) { tmv.tm_year--; mtime = (long long)mktime(&tmv); }
    } else {
        year = atoi(toks[7].c_str());
        struct tm tmv{}; tmv.tm_year = year - 1900; tmv.tm_mon = mon - 1; tmv.tm_mday = day; tmv.tm_isdst = -1;
        mtime = (long long)mktime(&tmv);
    }
    return !name.empty() && name != "." && name != "..";
}

bool ftpList(const FtpConn& conn, const string& pass, const string& remotePath,
             vector<Entry>& out, string& err) {
    out.clear();
    FtpCtl c;
    if (!ftpLogin(conn, pass, c, err, nullptr)) return false;
    int dfd = -1, lfd = -1;
    string mem;
    bool ok = false;
    bootLog("ftp: LIST begin");
    if (beginData(c, conn, dfd, lfd, err, nullptr) &&
        sendAllFd(c.fd, "LIST " + (remotePath.empty() ? string("/") : remotePath) + "\r\n", err) &&
        (lfd < 0 || acceptData(lfd, dfd, nullptr, err)) &&
        recvDataAll(dfd, &mem, nullptr, nullptr, -1, err)) {
        close(dfd);
        dfd = -1;
        int code = 0;
        string reply;
        if (readFinalReply(c, code, reply, nullptr, err) && (code == 226 || code == 250)) ok = true;
        else if (err.empty()) err = firstLineOf(reply);
    }
    if (dfd >= 0) close(dfd);
    if (lfd >= 0) close(lfd);
    ftpQuit(c);
    if (!ok) return false;
    size_t pos = 0;
    while (pos < mem.size()) {
        size_t nl = mem.find('\n', pos);
        string line = mem.substr(pos, (nl == string::npos ? mem.size() : nl) - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) {
            bool isDir; long long size, mtime; string name;
            if (parseListLine(line, isDir, size, mtime, name)) {
                Entry e; e.name = name; e.dir = isDir; e.size = size; e.mtime = mtime;
                e.path = joinPath(remotePath == "" ? "/" : remotePath, name);
                e.kind = kindForName(name, isDir);
                out.push_back(e);
            }
        }
        if (nl == string::npos) break;
        pos = nl + 1;
    }
    return true;
}
bool ftpTest(const FtpConn& conn, const string& pass, string& err) {
    vector<Entry> tmp;
    return ftpList(conn, pass, conn.startPath.empty() ? "/" : conn.startPath, tmp, err);
}
static bool ftpQuote(const FtpConn& conn, const string& pass, const vector<string>& cmds, string& err) {
    FtpCtl c;
    if (!ftpLogin(conn, pass, c, err, nullptr)) return false;
    bool ok = true;
    for (auto& cmd : cmds) {
        int code = 0;
        string reply;
        if (!sendCmd(c, cmd, code, reply, nullptr, err) || code < 200 || code >= 400) {
            if (err.empty()) err = firstLineOf(reply);
            ok = false;
            break;
        }
    }
    ftpQuit(c);
    return ok;
}
bool ftpMkdir(const FtpConn& conn, const string& pass, const string& remotePath, string& err) {
    return ftpQuote(conn, pass, {"MKD " + remotePath}, err);
}
bool ftpRename(const FtpConn& conn, const string& pass, const string& from, const string& to, string& err) {
    return ftpQuote(conn, pass, {"RNFR " + from, "RNTO " + to}, err);
}
bool ftpDeleteRecursive(const FtpConn& conn, const string& pass, const Entry& entry, string& err) {
    if (entry.dir) {
        vector<Entry> children;
        string e2;
        if (ftpList(conn, pass, entry.path, children, e2)) {
            for (auto& ch : children)
                if (!ftpDeleteRecursive(conn, pass, ch, err)) return false;
        }
        return ftpQuote(conn, pass, {"RMD " + entry.path}, err);
    }
    return ftpQuote(conn, pass, {"DELE " + entry.path}, err);
}
bool ftpDownload(const FtpConn& conn, const string& pass, const string& remotePath,
                 const string& localPath, string& err, Progress* prog) {
    FtpCtl c;
    if (!ftpLogin(conn, pass, c, err, prog)) return false;
    string dir = dirNameOf(localPath);
    if (!dir.empty()) ensureDir(dir);
    FILE* f = fopen(localPath.c_str(), "wb");
    if (!f) { err = tr("Cannot create local file."); ftpQuit(c); return false; }
    long long total = -1;
    {
        int code = 0; string reply;
        if (sendCmd(c, "SIZE " + remotePath, code, reply, prog, err) && code == 213) {
            long long v = strtoll(reply.c_str() + 4, nullptr, 10);
            if (v > 0) total = v;
        }
        err.clear();
    }
    int dfd = -1, lfd = -1;
    bool ok = beginData(c, conn, dfd, lfd, err, prog) &&
              sendAllFd(c.fd, "RETR " + remotePath + "\r\n", err) &&
              (lfd < 0 || acceptData(lfd, dfd, prog, err)) &&
              recvDataAll(dfd, nullptr, f, prog, total, err);
    if (dfd >= 0) close(dfd);
    if (lfd >= 0) close(lfd);
    fclose(f);
    if (ok) {
        int code = 0; string reply;
        if (!readFinalReply(c, code, reply, prog, err) || (code != 226 && code != 250)) {
            if (err.empty()) err = firstLineOf(reply);
            ok = false;
        }
    }
    ftpQuit(c);
    return ok;
}
bool ftpUpload(const FtpConn& conn, const string& pass, const string& localPath,
               const string& remotePath, string& err, Progress* prog) {
    FtpCtl c;
    if (!ftpLogin(conn, pass, c, err, prog)) return false;
    FILE* f = fopen(localPath.c_str(), "rb");
    if (!f) { err = tr("Cannot read local file."); ftpQuit(c); return false; }
    long long sz = fileSizeOf(localPath);
    int dfd = -1, lfd = -1;
    bool ok = beginData(c, conn, dfd, lfd, err, prog) &&
              sendAllFd(c.fd, "STOR " + remotePath + "\r\n", err) &&
              (lfd < 0 || acceptData(lfd, dfd, prog, err)) &&
              sendDataFile(dfd, f, sz, prog, err);
    if (dfd >= 0) close(dfd);
    if (lfd >= 0) close(lfd);
    fclose(f);
    if (ok) {
        int code = 0; string reply;
        if (!readFinalReply(c, code, reply, prog, err) || (code != 226 && code != 250)) {
            if (err.empty()) err = firstLineOf(reply);
            ok = false;
        }
    }
    ftpQuit(c);
    return ok;
}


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
                               const FtpConn* conn, string& err, Progress& prog) {
    Entry st;
    if (!localStat(srcPath, st)) { err = tr("Source not found."); return false; }
    string dstPath = joinPath(dstRemoteDir, st.name);
    if (!st.dir) {
        return ftpUpload(*conn, job.passDst, srcPath, dstPath, err, &prog);
    }
    string e2;
    if (!ftpMkdir(*conn, job.passDst, dstPath, e2)) { /* may exist */ }
    vector<Entry> items;
    if (!localList(srcPath, items, err)) return false;
    for (auto& ch : items) {
        if (prog.cancelled()) { err = tr("Cancelled."); return false; }
        if (!transferLocalToFtp(job, ch.path, dstPath, conn, err, prog)) return false;
    }
    return true;
}
static bool transferFtpToLocal(Job& job, const Entry& entry, const string& dstLocalDir,
                               const FtpConn* conn, string& err, Progress& prog) {
    string dstPath = joinPath(dstLocalDir, entry.name);
    if (!entry.dir) {
        return ftpDownload(*conn, job.passSrc, entry.path, uniquePath(dstPath).empty() ? dstPath : dstPath, err, &prog);
    }
    if (!ensureDir(dstPath)) { err = tr("Cannot create folder on SD."); return false; }
    vector<Entry> items;
    if (!ftpList(*conn, job.passSrc, entry.path, items, err)) return false;
    for (auto& ch : items) {
        if (prog.cancelled()) { err = tr("Cancelled."); return false; }
        if (!transferFtpToLocal(job, ch, dstPath, conn, err, prog)) return false;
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
    if (job.kind == Job::Extract) {
        string err;
        bool ok = true;
        string zipPath = job.extractZip;
        string tmpZip;
        bool cleanup = false;
        job.status = "Extracting " + (job.items.empty() ? string("archive") : job.items[0].name);
        if (job.srcLoc.src == Src::Ftp) {
            extern const FtpConn* jobResolveConn(int id);
            const FtpConn* conn = jobResolveConn(job.srcLoc.conn);
            if (!conn || job.items.empty()) {
                ok = false; err = "Connection not found.";
            } else {
                ensureDir(job.cacheDir);
                tmpZip = job.cacheDir + "extract_tmp.zip";
                zipPath = tmpZip;
                cleanup = true;
                Progress prog; prog.cancelFlag = &job.cancel;
                ok = ftpDownload(*conn, job.passSrc, job.items[0].path, tmpZip, err, &prog);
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
        if (job.srcLoc.src == Src::Ftp) {
            extern const FtpConn* jobResolveConn(int id);
            const FtpConn* conn = jobResolveConn(job.srcLoc.conn);
            if (!conn) { ok = false; err = "Connection not found."; }
            else {
                for (auto& it : job.items) {
                    if (job.cancel) { ok = false; err = tr("Cancelled."); break; }
                    string e2;
                    if (!ftpDeleteRecursive(*conn, job.passSrc, it, e2)) { ok = false; err = e2; break; }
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
            } else if (job.srcLoc.src == Src::Ftp) {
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
        // To keep fs.cpp self-contained we re-resolve through a UI-provided registry:
        extern const FtpConn* jobResolveConn(int id);
        // NOTE: implemented in app.cpp via a global registry pointer.
        const FtpConn* srcConn = job.srcLoc.src == Src::Ftp ? jobResolveConn(job.srcLoc.conn) : nullptr;
        const FtpConn* dstConn = job.dstLoc.src == Src::Ftp ? jobResolveConn(job.dstLoc.conn) : nullptr;
        long long total = 0;
        for (auto& it : job.items) {
            if (job.srcLoc.src == Src::Local) total += localTotalSize(it.path);
            else total += it.size;
        }
        prog.totalBytes = total;
        int idx = 0;
        for (auto& it : job.items) {
            if (job.cancel) { ok = false; err = tr("Cancelled."); break; }
            job.status = string(job.moveMode ? "Moving " : "Copying ") + it.name;
            string dstDir = job.dstLoc.path;
            string e2;
            bool itemOk = true;
            if (job.srcLoc.src == Src::Local && job.dstLoc.src == Src::Local) {
                string dstPath = joinPath(dstDir, it.name);
                if (dstPath == it.path) { idx++; continue; }
                dstPath = uniquePath(dstPath);
                Progress sub; sub.cancelFlag = &job.cancel; sub.baseDone = prog.doneBytes; sub.baseTotal = total; sub.totalBytes = total;
                // localCopyRecursive updates prog.doneBytes directly; feed it a shim via sub then merge
                Progress shim; shim.cancelFlag = &job.cancel;
                itemOk = localCopyRecursive(it.path, dstPath, e2, &shim);
                prog.doneBytes += shim.doneBytes;
                if (itemOk && job.moveMode) localRemoveRecursive(it.path, e2);
            } else if (job.srcLoc.src == Src::Local && job.dstLoc.src == Src::Ftp && dstConn) {
                Progress sub; sub.cancelFlag = &job.cancel; sub.baseDone = prog.doneBytes; sub.baseTotal = total;
                itemOk = transferLocalToFtp(job, it.path, dstDir, dstConn, e2, sub);
                prog.doneBytes = sub.doneBytes;
                if (itemOk && job.moveMode) localRemoveRecursive(it.path, e2);
            } else if (job.srcLoc.src == Src::Ftp && job.dstLoc.src == Src::Local && srcConn) {
                string dstPath = joinPath(dstDir, it.name);
                if (it.dir) ensureDir(dstPath);
                Progress sub; sub.cancelFlag = &job.cancel; sub.baseDone = prog.doneBytes; sub.baseTotal = total;
                itemOk = transferFtpToLocal(job, it, dstDir, srcConn, e2, sub);
                prog.doneBytes = sub.doneBytes;
                // FTP->local always copies: the remote source is kept.
            } else if (job.srcLoc.src == Src::Ftp && job.dstLoc.src == Src::Ftp && srcConn && dstConn) {
                if (job.srcLoc.conn == job.dstLoc.conn) {
                    string to = joinPath(dstDir, it.name);
                    itemOk = ftpRename(*srcConn, job.passSrc, it.path, to, e2);
                } else {
                    // via temp cache file
                    string tmp = job.cacheDir + it.name;
                    ensureDir(job.cacheDir);
                    Progress sub; sub.cancelFlag = &job.cancel;
                    itemOk = ftpDownload(*srcConn, job.passSrc, it.path, tmp, e2, &sub);
                    if (itemOk) itemOk = ftpUpload(*dstConn, job.passDst, tmp, joinPath(dstDir, it.name), e2, &sub);
                    unlink(tmp.c_str());
                    // Cross-server FTP->FTP always copies: source is kept.
                }
            } else {
                itemOk = false; e2 = "Unsupported transfer.";
            }
            if (!itemOk) { ok = false; err = e2; break; }
            idx++;
            job.pct = total > 0 ? (float)((double)prog.doneBytes / (double)total)
                                : (job.items.empty() ? 1.0f : (float)idx / (float)job.items.size());
            if (total == 0) job.pct = (float)idx / (float)job.items.size();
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
extern const FtpConn* jobResolveConn(int id);
bool ftpDeleteViaJob(Job& job, string& err) {
    const FtpConn* conn = jobResolveConn(job.srcLoc.conn);
    if (!conn) { err = "Connection not found."; return false; }
    for (auto& it : job.items) {
        if (job.cancel) { err = tr("Cancelled."); return false; }
        string e2;
        if (!ftpDeleteRecursive(*conn, job.passSrc, it, e2)) { err = e2; return false; }
    }
    return true;
}

} // namespace fx
