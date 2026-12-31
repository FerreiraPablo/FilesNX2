#pragma once
#include "core.h"
#include <functional>
#include <memory>
#include <mutex>
#include <queue>
#include <thread>

namespace fx {

struct Progress {
    float pct = -1;             // 0..1 (current operation), -1 unknown
    long long doneBytes = 0;
    long long totalBytes = 0;
    long long baseDone = 0;
    long long baseTotal = 0;
    bool* cancelFlag = nullptr;
    bool cancelled() const { return cancelFlag && *cancelFlag; }
};

// ---------- Local ----------
bool localList(const string& path, vector<Entry>& out, string& err);
bool localStat(const string& path, Entry& out);
bool localMkdir(const string& path, string& err);
bool localRename(const string& from, const string& to, string& err);
bool localRemoveRecursive(const string& path, string& err);
bool localCopyRecursive(const string& src, const string& dst, string& err, Progress* prog);
long long localTotalSize(const string& path);
bool localIsDir(const string& path);
long long localFreeBytes(const string& path);
// Content sniff: true when the file's first bytes look like plain text
// (no NUL/control bytes, valid-ish UTF-8). Lets unknown extensions such as
// .keys open in the text reader. Local files only.
bool isTextLikeFile(const string& path);

// ---------- Trash (local only) ----------
struct TrashMetaInfo {
    string originalPath;
    long long deletedAt = 0;
};
bool trashReadMeta(const string& trashDir, const string& itemName, TrashMetaInfo& meta);
bool trashList(const string& trashDir, vector<Entry>& out, string& err);
bool trashMoveIn(const string& trashDir, const string& localPath, string& err);
bool trashRestore(const string& trashDir, const string& itemName, string& err);
bool trashDeleteItem(const string& trashDir, const string& itemName, string& err);
// Startup upgrade cleanup: migrate legacy trash names, delete orphan
// .trashinfo sidecars, clear stale cache temp files. User data (settings,
// trash contents, favorites) is preserved.
void cleanupOrphanFiles(const string& trashDir, const string& cacheDir);

// ---------- FTP (raw BSD sockets; see fs.cpp) ----------
bool ftpList(const FtpConn& conn, const string& pass, const string& remotePath,
             vector<Entry>& out, string& err);
bool ftpTest(const FtpConn& conn, const string& pass, string& err);
void networkPreInit(); // pre-main (userAppInit): socket+nifm init, no logging
void ensureNetworkInit(); // call on the main thread at startup (traces init results)
void ensureNetworkExit(); // call on the main thread at shutdown
string resolveHostIp(const string& host); // main-thread only (libnx DNS crashes off-thread)
bool ftpMkdir(const FtpConn& conn, const string& pass, const string& remotePath, string& err);
bool ftpRename(const FtpConn& conn, const string& pass, const string& from, const string& to, string& err);
bool ftpDeleteRecursive(const FtpConn& conn, const string& pass, const Entry& entry, string& err);
bool ftpDownload(const FtpConn& conn, const string& pass, const string& remotePath,
                 const string& localPath, string& err, Progress* prog);
bool ftpUpload(const FtpConn& conn, const string& pass, const string& localPath,
               const string& remotePath, string& err, Progress* prog);
string ftpUrlFor(const FtpConn& conn, const string& remotePath);

// ---------- .nro metadata / launch (local files) ----------
struct NroMeta {
    bool valid = false;       // header + asset header parsed
    bool is32bit = false;     // A32 entry point (needs hbl32-style loader; unsupported here)
    string name, author, version;
    unsigned long long iconOffset = 0, iconSize = 0; // absolute file offset of embedded icon
};
bool nroParseMeta(const string& path, NroMeta& out);
bool nroReadIcon(const string& path, const NroMeta& meta, vector<unsigned char>& out);
// Arms the resident hbloader to load this .nro next (envSetNextLoad) and
// sets applet exit mode so exiting hands over to the loader. The caller
// should then quit the app cleanly; when the launched app exits, the
// loader reloads Files. Returns false with err set when unsupported.
bool nroLaunch(const string& path, string& err);

// ---------- Jobs ----------
struct Job {
    int id = 0;
    string title;
    float pct = -1;
    bool done = false, failed = false, cancel = false;
    string error, status;
    enum Kind { Transfer, DeleteItems, EmptyTrash, Extract } kind = Transfer;
    std::string extractZip;    // local path to archive (Local source)
    std::string extractDest;   // local destination directory
    // transfer payloads (passwords resolved at enqueue time)
    Loc srcLoc, dstLoc;
    bool moveMode = false;      // move vs copy
    bool toTrash = false;       // local delete -> trash
    vector<Entry> items;
    string passSrc, passDst;
    string trashDir;
    string cacheDir;
};

class JobRunner {
public:
    void init();
    void shutdown();
    int enqueue(std::shared_ptr<Job> job);
    vector<std::shared_ptr<Job>> snapshot();
    void pruneDone(int keepRecentSeconds = 20);

private:
    std::mutex m_;
    std::queue<std::shared_ptr<Job>> queue_;
    vector<std::shared_ptr<Job>> all_;
    std::thread worker_;
    bool running_ = false;
    bool stopFlag_ = false;
    int nextId_ = 1;
    void loop();
    void runJob(Job& job);
};

} // namespace fx
