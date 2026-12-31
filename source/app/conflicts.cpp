#include "app.h"
#include "i18n.h"
#include <algorithm>

namespace fx {

using namespace platform;

// ---------------- conflict resolution (see formats/formats.h contract) ----------------
// A transfer is planned as per-item resolutions. Items whose destination
// already exists pause the transaction in the SheetConflict dialog, one at
// a time (or all at once with "Do this for all items"); the resolved plan
// is handed to JobRunner as Job::transferItems.

bool App::destEntryFor(const Loc& dst, const std::string& dstPath, const std::string& name, Entry& out) const {
    if (dst.src == Src::Local) return localStat(dstPath, out);
    if (dst.src == Src::Remote) {
        // Remote existence is known only from an already-loaded pane listing
        // of the destination (no synchronous network probe on the UI thread).
        for (auto& p : panes_) {
            if (!(p.loc == dst)) continue;
            for (auto& e : p.entries)
                if (e.name == name) { out = e; return true; }
            return false;
        }
    }
    return false;
}

std::string App::uniquifyDestName(const Loc& dst, const std::string& name, const PendingTransfer& plan) const {
    auto taken = [&](const std::string& cand) {
        Entry tmp;
        if (destEntryFor(dst, joinPath(dst.path, cand), cand, tmp)) return true;
        for (auto& ti : plan.items)
            if (!ti.skip && ti.destName == cand) return true;
        return false;
    };
    if (!taken(name)) return name;
    std::string ext = extOf(name);
    std::string stem = ext.empty() ? name : name.substr(0, name.size() - ext.size() - 1);
    for (int i = 2; i < 10000; i++) {
        std::string cand = stem + " " + std::to_string(i) + (ext.empty() ? std::string() : "." + ext);
        if (!taken(cand)) return cand;
    }
    return name + " copy";
}

std::string App::displayPathFor(const Loc& loc, const Entry& e) const {
    if (loc.src == Src::Remote) {
        const FtpConn* c = store_.findConn(loc.conn);
        std::string host = c ? (!c->title.empty() ? c->title : c->host) : std::string("?");
        return host + ":" + e.path;
    }
    return e.path;
}

void App::openConflictSheet(bool first) {
    auto& ti = pendingTransfer_.items[pendingTransfer_.conflictIdx];
    auto& c = sheet_.conflict;
    c.srcEntry = ti.entry;
    c.dstEntry = ti.dstEntry;
    c.isDir = ti.entry.dir;
    c.srcPath = displayPathFor(pendingTransfer_.src, ti.entry);
    c.dstPath = displayPathFor(pendingTransfer_.dst, ti.dstEntry);
    c.total = pendingTransfer_.conflictTotal;
    c.remaining = pendingTransfer_.conflictTotal - pendingTransfer_.conflictsDone;
    c.applyAll = false;
    sheet_.kind = SheetConflict;
    sheet_.title = c.isDir ? string(tr("Folder Exists")) : string(tr("File Exists"));
    sheet_.focusIdx = 2; // Cancel (safe default); 0 primary, 1 rename, 2 cancel, 3 apply-all
    if (first) {
        sheet_.anim.snap(0);
        sheet_.anim.set(1);
        zone_ = Zone::Sheet;
    }
}

void App::applyConflictAction(TransferItem& ti, int action) {
    if (action == 0) {
        ti.destName = ti.entry.name;
        ti.overwrite = !ti.entry.dir;
        ti.merge = ti.entry.dir;
    } else if (action == 1) {
        ti.destName = uniquifyDestName(pendingTransfer_.dst, ti.entry.name, pendingTransfer_);
        ti.overwrite = false;
        ti.merge = false;
    } else {
        ti.skip = true;
    }
}

void App::resolveConflict(int action) {
    if (!pendingTransfer_.active) return;
    auto& items = pendingTransfer_.items;
    auto applyAt = [&](size_t i) {
        applyConflictAction(items[i], action);
        pendingTransfer_.conflictDone[i] = 1;
        pendingTransfer_.conflictsDone++;
    };
    applyAt(pendingTransfer_.conflictIdx);
    if (sheet_.conflict.applyAll) {
        for (size_t i = 0; i < items.size(); i++)
            if (items[i].hasDst && !pendingTransfer_.conflictDone[i]) applyAt(i);
        finishPendingTransfer();
        return;
    }
    for (size_t i = pendingTransfer_.conflictIdx + 1; i < items.size(); i++) {
        if (items[i].hasDst && !pendingTransfer_.conflictDone[i]) {
            pendingTransfer_.conflictIdx = i;
            openConflictSheet(false);
            return;
        }
    }
    finishPendingTransfer();
}

void App::finishPendingTransfer() {
    if (!pendingTransfer_.active) return;
    pendingTransfer_.active = false;
    Loc src = pendingTransfer_.src, dst = pendingTransfer_.dst;
    bool move = pendingTransfer_.move;
    auto plan = pendingTransfer_.items;
    pendingTransfer_ = PendingTransfer();
    closeSheet();
    enqueueTransferJob(src, dst, plan, move);
}

void App::enqueueTransferJob(const Loc& src, const Loc& dst, std::vector<TransferItem>& plan, bool moveMode) {
    std::vector<TransferItem> kept;
    for (auto& ti : plan)
        if (!ti.skip) kept.push_back(ti);
    if (kept.empty()) return;
    auto job = std::make_shared<Job>();
    job->kind = Job::Transfer;
    job->srcLoc = src;
    job->dstLoc = dst;
    job->moveMode = moveMode;
    for (auto& ti : kept) job->items.push_back(ti.entry);
    job->transferItems = kept;
    job->cacheDir = store_.cacheDir();
    job->trashDir = store_.trashDir();
    if (src.src == Src::Remote) {
        const FtpConn* c = store_.findConn(src.conn);
        job->passSrc = c ? store_.decryptPass(*c) : "";
    }
    if (dst.src == Src::Remote) {
        const FtpConn* c = store_.findConn(dst.conn);
        job->passDst = c ? store_.decryptPass(*c) : "";
    }
    job->title = (moveMode ? tr("Moving ") : tr("Copying ")) +
        (kept.size() == 1 ? kept[0].entry.name : std::to_string(kept.size()) + " items");
    jobs_.enqueue(job);
    toast(job->title + "…");
    persistPanes();
}

} // namespace fx
