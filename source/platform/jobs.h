#pragma once
#include "core.h"
#include <memory>
#include <mutex>
#include <queue>
#include <thread>

// Namespace mirrors the directory: platform/.
namespace fx::platform {

// One resolved transfer item: the conflict-dialog plan for a single entry.
// destName defaults to entry.name; overwrite replaces an existing dest
// file; merge folds a folder into the existing dest folder; skip drops it.
struct TransferItem {
    Entry entry;
    string destName;
    bool overwrite = false;
    bool merge = false;
    bool skip = false;
    Entry dstEntry;        // existing destination snapshot (conflict dialog, FTP replace)
    bool hasDst = false;
};

// ---------- Background jobs (platform/jobs.cpp) ----------
// One worker thread runs queued transfers/deletes/extractions. Jobs carry
// resolved credentials (passwords resolved at enqueue time) and Loc
// payloads, so the runner never needs Store access.
struct Job {
    int id = 0;
    string title;
    float pct = -1;
    bool done = false, failed = false, cancel = false;
    string error, status;
    enum Kind { Transfer, DeleteItems, EmptyTrash, Extract, Update } kind = Transfer;
    string updateUrl, updateVersion;   // Update jobs (platform/updater.cpp)
    long long updateSize = 0;
    std::string extractZip;    // local path to archive (Local source)
    std::string extractDest;   // local destination directory
    // transfer payloads (passwords resolved at enqueue time)
    Loc srcLoc, dstLoc;
    bool moveMode = false;      // move vs copy
    bool toTrash = false;       // local delete -> trash
    vector<Entry> items;
    vector<TransferItem> transferItems; // resolved plan when conflicts were dialogued; empty = legacy naming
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

} // namespace fx::platform
