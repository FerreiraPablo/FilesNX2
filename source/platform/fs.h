#pragma once
#include "core.h"
#include <functional>

namespace fx {

// Local filesystem + trash contract (platform/local_fs.cpp). Remote
// connections live in platform/connections/ (provider contract in
// connection.h, FTP client in ftp_client.h); background jobs in jobs.h.

struct Progress {
    float pct = -1;             // 0..1 (current operation), -1 unknown
    long long doneBytes = 0;
    long long totalBytes = 0;
    long long baseDone = 0;
    long long baseTotal = 0;
    bool* cancelFlag = nullptr;
    bool cancelled() const { return cancelFlag && *cancelFlag; }
};

// Namespace mirrors the directory: platform/. (Progress above stays in
// fx:: — it is the shared transfer-progress type for local + connections.)
namespace platform {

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
// Empty the whole trash as one serialized operation (list + delete under the
// trash mutex). progress(done,total) returning false aborts (cancellation).
bool trashEmptyAll(const string& trashDir, string& err, const std::function<bool(int, int)>& progress);
// Startup upgrade cleanup: migrate legacy trash names, delete orphan
// .trashinfo sidecars, clear stale cache temp files. User data (settings,
// trash contents, favorites) is preserved.
void cleanupOrphanFiles(const string& trashDir, const string& cacheDir);

// (.nro metadata/launch lives in formats/formats_nro.cpp, declared in formats.h)
// (FTP client contract: connections/ftp_client.h; jobs: jobs.h.)

} // namespace platform

} // namespace fx
