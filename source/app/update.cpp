#include "app.h"
#include "i18n.h"
#include <cstdio>
#include <cstring>
#include <unistd.h>

namespace fx {

using namespace platform;

// App-side update flow: download runs as a JobRunner job (platform/updater
// transport); install replaces our own .nro file and relaunches through
// hbloader (same envSetNextLoad path as launching another .nro).

namespace {

bool copyFileLocal(const std::string& src, const std::string& dst) {
    FILE* in = fopen(src.c_str(), "rb");
    if (!in) return false;
    FILE* out = fopen(dst.c_str(), "wb");
    if (!out) { fclose(in); return false; }
    char buf[65536];
    size_t n;
    bool ok = true;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) { ok = false; break; }
    }
    fclose(in);
    if (fclose(out) != 0) ok = false;
    return ok;
}

std::string ownNroPathForUpdate() {
    auto norm = [](std::string p) {
        if (!p.empty() && p[0] == '/') p = "sdmc:" + p;
        return p;
    };
    std::vector<std::string> cands;
    if (!g_nroPath.empty()) cands.push_back(norm(g_nroPath));
    cands.push_back("sdmc:/switch/FileExplorerPremium/FileExplorerPremium.nro");
    cands.push_back("sdmc:/switch/FileExplorerPremium.nro");
    for (auto& c : cands)
        if (endsWith(c, ".nro") && fileExists(c)) return c;
    return "";
}

bool hasNroMagic(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    char hdr[32] = {};
    size_t got = fread(hdr, 1, sizeof(hdr), f);
    fclose(f);
    return got == sizeof(hdr) && hdr[16] == 'N' && hdr[17] == 'R' && hdr[18] == 'O' && hdr[19] == '0';
}

} // namespace

void App::startUpdateDownload() {
    if (lastUpdate_.url.empty()) return;
    auto job = std::make_shared<Job>();
    job->kind = Job::Update;
    job->updateUrl = lastUpdate_.url;
    job->updateVersion = lastUpdate_.version;
    job->updateSize = lastUpdate_.size;
    job->cacheDir = store_.cacheDir();
    job->title = trf("Downloading update %s", lastUpdate_.version.c_str());
    jobs_.enqueue(job);
    toast(job->title + "…");
}

void App::installDownloadedUpdate() {
    std::string src = store_.cacheDir() + "update.nro";
    if (!hasNroMagic(src) || fileSizeOf(src) < 1024 * 1024) {
        toast(tr("Update file is invalid"));
        return;
    }
    std::string dst = ownNroPathForUpdate();
    if (dst.empty()) {
        toast(tr("Couldn't locate the app file to update"));
        return;
    }
    std::string tmp = dst + ".new";
    std::string bak = dst + ".bak";
    unlink(tmp.c_str());
    if (!copyFileLocal(src, tmp)) {
        toast(tr("Couldn't install the update"));
        return;
    }
    unlink(bak.c_str());
    bool hadDst = fileExists(dst);
    if (hadDst) rename(dst.c_str(), bak.c_str());
    if (rename(tmp.c_str(), dst.c_str()) != 0) {
        if (hadDst) rename(bak.c_str(), dst.c_str());
        unlink(tmp.c_str());
        toast(tr("Couldn't install the update"));
        return;
    }
    if (hadDst) unlink(bak.c_str());
    bootLog("update: installed, restarting");
    launchNroEntry(dst); // arms hbloader next-load with the new file and quits
}

} // namespace fx
