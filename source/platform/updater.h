#pragma once
#include "core.h"
#include <functional>

namespace fx::platform {

// In-app updater: checks the GitHub releases feed for a newer build and
// downloads the .nro asset. Everything is best-effort and non-blocking:
// no network, unreachable hosts, TLS failures, or parse errors simply
// produce a failed result and the app carries on unchanged. DNS runs only
// on the main thread (libnx getaddrinfo crashes off-thread); the worker
// hands hostnames over via updaterPollMainThread(), called every frame.

struct UpdateInfo {
    bool done = false;       // a check finished (success or failure)
    bool failed = false;     // check could not complete
    bool available = false;  // a newer release exists
    string version;          // latest version (no leading 'v')
    string url;              // browser_download_url of the .nro asset
    long long size = 0;      // asset size in bytes (0 = unknown)
    string error;
};

string currentAppVersion();
int compareAppVersions(const string& a, const string& b); // <0, 0, >0

void updaterStartCheck();          // worker thread; no-op if already running
void updaterShutdown();            // cancel + join the check worker (app shutdown)
void updaterPollMainThread();      // resolve pending hostnames (main thread only)
bool updaterTakeResult(UpdateInfo& out); // consume a finished check result once

// HTTPS download with redirect following to a local file. Progress is
// reported via callback (doneBytes,totalBytes; total may be -1 when the
// server sends no length). cancelFlag, when set, aborts between chunks.
bool httpsDownloadFile(const string& url, const string& localPath,
                       const std::function<void(long long, long long)>& progress,
                       const bool* cancelFlag, string& err);

} // namespace fx::platform
