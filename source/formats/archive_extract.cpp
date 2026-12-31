#include "app.h"
#include "jobs.h"
#include "i18n.h"

// Archive format handler (contract: formats.h): ZIP extraction enqueue.

namespace fx {

using namespace platform;

void App::openArchiveEntry(int paneIdx, int viewIdx) {
    Pane& p = panes_[paneIdx];
    const Entry* e = entryAt(paneIdx, viewIdx);
    if (!e) return;
    Entry cur = *e;
    if (extOf(cur.name) == "zip") enqueueExtract(p.loc, cur);
    else toast(tr("Only ZIP archives can be extracted here"));
}

void App::enqueueExtract(const Loc& src, const Entry& entry) {
    if (extOf(entry.name) != "zip") {
        toast(tr("Only ZIP archives can be extracted"));
        return;
    }
    auto job = std::make_shared<Job>();
    job->kind = Job::Extract;
    job->srcLoc = src;
    job->items = {entry};
    job->cacheDir = store_.cacheDir();
    job->trashDir = store_.trashDir();
    if (src.src == Src::Remote) {
        const FtpConn* c = store_.findConn(src.conn);
        job->passSrc = c ? store_.decryptPass(*c) : "";
        job->extractDest = uniquePath(store_.baseDir() + "extracted/" + entry.name.substr(0, entry.name.size() - 4));
    } else {
        job->extractZip = entry.path;
        std::string stem = entry.name.substr(0, entry.name.size() - 4);
        job->extractDest = uniquePath(joinPath(dirNameOf(entry.path), stem));
    }
    job->title = "Extracting " + entry.name;
    jobs_.enqueue(job);
    toast(job->title + "…");
}

} // namespace fx
