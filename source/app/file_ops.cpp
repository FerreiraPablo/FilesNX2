#include "app.h"
#include "connection.h"
#include "ftp_client.h"
#include "audio.h"
#include "formats.h"
#include "i18n.h"
#include <SDL_image.h>
#include "stb_image.h" // declarations only (implementation lives in ui/viewers/viewer_image.cpp)
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <unistd.h>
#include <sys/stat.h>

namespace fx {

using namespace platform;
using namespace platform::connections;

// ---------------- file operations ----------------
void App::enqueueTransfer(const Loc& src, const Loc& dst, const std::vector<Entry>& items, bool moveMode) {
    if (items.empty()) return;
    if (src.src == Src::Trash) { toast(tr("Trash items can't be moved — restore first")); return; }
    // Invalid transfers never become jobs. Moving an item onto itself (same
    // folder), into itself, or into its own subtree is a no-op the user can
    // land on by regretting a drag halfway — filter those items out; if
    // nothing valid remains, return silently (no job, toast, or save).
    // Copy/duplicate into the same folder (moveMode=false) stays valid.
    if (moveMode && dst == src) return;
    vector<Entry> valid;
    bool sameDomain = src.src == dst.src && (src.src != Src::Remote || src.conn == dst.conn);
    for (auto& it : items) {
        bool bad = false;
        if (sameDomain) {
            if (moveMode && joinPath(dst.path, it.name) == it.path) bad = true;
            if (it.dir && (dst.path == it.path || startsWith(dst.path, it.path + "/"))) bad = true;
        }
        if (!bad) valid.push_back(it);
    }
    if (valid.empty()) return;
    // Transfers out of an FTP server always copy — never delete the remote
    // source. (Same-server FTP->FTP stays a rename in JobRunner, unchanged.)
    if (src.src == Src::Remote && !(dst.src == Src::Remote && src.conn == dst.conn)) moveMode = false;
    // Preflight: build the transfer plan and detect destination conflicts.
    // Conflicts pause the transaction in the conflict dialog (one at a time,
    // or all at once with "Do this for all items"); no job exists until the
    // user has decided every conflict.
    PendingTransfer plan;
    plan.src = src;
    plan.dst = dst;
    plan.move = moveMode;
    plan.items.reserve(valid.size());
    plan.conflictDone.assign(valid.size(), 0);
    int conflicts = 0;
    for (auto& it : valid) {
        TransferItem ti;
        ti.entry = it;
        ti.destName = it.name;
        string dstPath = joinPath(dst.path, it.name);
        bool selfCopy = sameDomain && dstPath == it.path; // copy into own folder: uniquify at run time, not a conflict
        Entry dstE;
        if (!selfCopy && destEntryFor(dst, dstPath, it.name, dstE)) {
            ti.dstEntry = dstE;
            ti.hasDst = true;
            conflicts++;
        }
        plan.items.push_back(ti);
    }
    if (conflicts > 0) {
        plan.active = true;
        plan.conflictTotal = conflicts;
        for (size_t i = 0; i < plan.items.size(); i++)
            if (plan.items[i].hasDst) { plan.conflictIdx = i; break; }
        pendingTransfer_ = plan;
        openConflictSheet(true);
        return;
    }
    enqueueTransferJob(src, dst, plan.items, moveMode);
}

void App::enqueueDelete(const Loc& src, const std::vector<Entry>& items, bool toTrash) {
    auto job = std::make_shared<Job>();
    job->kind = Job::DeleteItems;
    job->srcLoc = src;
    job->items = items;
    job->toTrash = toTrash;
    job->trashDir = store_.trashDir();
    job->cacheDir = store_.cacheDir();
    if (src.src == Src::Remote) {
        const FtpConn* c = store_.findConn(src.conn);
        job->passSrc = c ? store_.decryptPass(*c) : "";
    }
    job->title = std::string(tr("Deleting ")) +
        (items.size() == 1 ? items[0].name : std::to_string(items.size()) + " items");
    jobs_.enqueue(job);
}

void App::requestDelete(const Loc& src, const std::vector<Entry>& items, bool permanent) {
    if (items.empty()) return;
    // Skip-trash setting: local deletes are permanent right away (the usual
    // confirmation still applies, now with the permanent wording).
    if (!permanent && store_.settings.skipTrash && src.src == Src::Local) permanent = true;
    std::string name = items.size() == 1 ? items[0].name : std::to_string(items.size()) + " items";
    std::string msg;
    if (permanent) msg = (store_.settings.skipTrash && src.src == Src::Local)
        ? trf("Delete %s permanently? This can't be undone — files will be gone forever.", name.c_str())
        : trf("Delete %s permanently? This cannot be undone.", name.c_str());
    else if (src.src == Src::Remote) msg = trf("Delete %s from the server? Remote deletes cannot be undone.", name.c_str());
    else msg = trf("Move %s to Trash? You can restore it later.", name.c_str());
    openConfirm(permanent ? tr("Delete Permanently") : tr("Move to Trash"), msg,
                permanent ? "Delete" : tr("Move to Trash"),
                true, 9001, src, items, activePane_);
}

void App::confirmedDelete() {
    Loc src = sheet_.payloadLoc;
    auto items = sheet_.payloadItems;
    bool permanent = sheet_.title == tr("Delete Permanently");
    lastDeletedLoc_ = src;
    lastDeletedItems_ = items;
    if (src.src == Src::Trash) {
        enqueueDelete(src, items, false);
    } else if (permanent) {
        enqueueDelete(src, items, false);
    } else {
        enqueueDelete(src, items, true);
    }
    // optimistic: clear selection + refresh after job completes via toast poll in drawJobsBadge check
    for (auto& p : panes_) p.selected.clear();
    int ap = sheet_.payloadPane >= 0 ? sheet_.payloadPane : activePane_;
    // schedule refreshes repeatedly for a bit via toast action none; immediate refresh may race job.
    // Poll: refresh source pane after short delay handled by pendingJobRefresh list in drawJobsBadge.
    (void)ap;
    toast(src.src == Src::Local && !permanent ? tr("Moved to Trash") : tr("Deleted"),
          src.src == Src::Local && !permanent ? tr("Undo") : "", 9201);
    // refresh now + again soon
    refreshPane(activePane_);
}

void App::requestEmptyTrash() {
    vector<Entry> items;
    string err;
    if (!trashList(store_.trashDir(), items, err) || items.empty()) {
        toast(tr("Trash is already empty"));
        return;
    }
    string msg = items.size() == 1 ? string(tr("Delete 1 item permanently? This cannot be undone."))
                                   : trf("Delete %d items permanently? This cannot be undone.", (int)items.size());
    openConfirm(tr("Empty Trash"), msg, tr("Empty Trash"), true, 9002, Loc{}, {}, activePane_);
}

void App::confirmedEmptyTrash() {
    auto job = std::make_shared<Job>();
    job->kind = Job::EmptyTrash;
    job->trashDir = store_.trashDir();
    job->title = tr("Emptying Trash");
    jobs_.enqueue(job);
    toast(tr("Emptying Trash…"));
    for (int i = 0; i < (int)panes_.size(); i++)
        if (panes_[i].loc.src == Src::Trash) refreshPane(i);
}

void App::pasteClipboard(int dstPaneIdx) {
    if (!clip_.valid || clip_.items.empty()) { toast(tr("Nothing to copy")); return; }
    Loc dst = panes_[dstPaneIdx].loc;
    if (dst.src == Src::Trash) { toast(tr("Can't paste into Trash")); return; }
    enqueueTransfer(clip_.src, dst, clip_.items, clip_.cut);
    if (clip_.cut) { clip_.valid = false; clip_.items.clear(); clip_.cut = false; }
    refreshPane(dstPaneIdx);
}

void App::duplicateSelected(int paneIdx) {
    auto sel = selectedEntries(paneIdx);
    if (sel.empty()) return;
    Loc src = panes_[paneIdx].loc;
    enqueueTransfer(src, src, sel, false);
}

void App::newFolderIn(int paneIdx) {
    Pane& p = panes_[paneIdx];
    if (p.loc.src == Src::Trash) { toast(tr("Can't create folders in Trash")); return; }
    std::string name;
    bool ok = showSwkbd(tr("New Folder"), name, tr("New Folder Name"), false, false, 128, 1);
    if (!ok || name.empty()) return;
    string err;
    bool good = false;
    if (p.loc.src == Src::Local) {
        good = localMkdir(joinPath(p.loc.path, name), err);
    } else if (p.loc.src == Src::Remote) {
        const FtpConn* c = store_.findConn(p.loc.conn);
        if (c) good = providerForConn(*c)->mkdir(*c, store_.decryptPass(*c), joinPath(p.loc.path, name), err);
        else err = "Connection not found.";
    }
    if (good) { refreshPane(paneIdx); toast(tr("Folder created")); }
    else toast(err.empty() ? tr("Could not create folder") : err);
}

void App::newTextIn(int paneIdx) {
    Pane& p = panes_[paneIdx];
    if (p.loc.src != Src::Local) { toast(tr("New text files are local only")); return; }
    std::string name;
    bool ok = showSwkbd("Untitled.txt", name, tr("New Text File"), false, false, 128, 1);
    if (!ok || name.empty()) return;
    string path = uniquePath(joinPath(p.loc.path, name));
    if (writeTextFile(path, "")) { refreshPane(paneIdx); toast(tr("File created")); }
    else toast(tr("Could not create file"));
}

void App::renameEntry(int paneIdx, int viewIdx) {
    Pane& p = panes_[paneIdx];
    Entry* e = entryAt(paneIdx, viewIdx);
    if (!e) return;
    Entry cur = *e;
    std::string name;
    bool ok = showSwkbd(cur.name, name, tr("Rename"), false, false, 255, 1);
    if (!ok || name.empty() || name == cur.name) return;
    string err; bool good = false;
    if (p.loc.src == Src::Local) {
        good = localRename(cur.path, joinPath(dirNameOf(cur.path), name), err);
    } else if (p.loc.src == Src::Remote) {
        const FtpConn* c = store_.findConn(p.loc.conn);
        if (c) good = providerForConn(*c)->rename(*c, store_.decryptPass(*c), cur.path, joinPath(dirNameOf(cur.path), name), err);
        else err = "Connection not found.";
    } else if (p.loc.src == Src::Trash) {
        // rename restored name is meaningless in trash; rename the trash item + sidecar name
        good = false; err = "Restore the item first, then rename it.";
    }
    if (good) { refreshPane(paneIdx); toast(tr("Renamed")); }
    else toast(err.empty() ? tr("Could not rename") : err);
}

void App::toggleFavoriteFor(int paneIdx, int viewIdx) {
    Entry* e = entryAt(paneIdx, viewIdx);
    if (!e) return;
    Loc l = childLoc(panes_[paneIdx].loc, *e);
    if (isFavorite(l)) { store_.removeFavorite(l); toast(tr("Removed from Favorites")); }
    else { store_.addFavorite(l); toast(tr("Added to Favorites")); }
    store_.save();
}
void App::toggleFavoriteHere(int paneIdx) {
    const Loc& l = panes_[paneIdx].loc;
    if (l.src == Src::Trash) { toast(tr("Trash can't be favorited")); return; }
    if (isFavorite(l)) { store_.removeFavorite(l); toast(tr("Removed from Favorites")); }
    else { store_.addFavorite(l); toast(tr("Added to Favorites")); }
    store_.save();
    rebuildSideRows();
}
bool App::isFavorite(const Loc& l) const {
    std::string enc = locEncode(l);
    return std::find(store_.settings.favorites.begin(), store_.settings.favorites.end(), enc) != store_.settings.favorites.end();
}

void App::persistPanes() {
    auto& sp = store_.settings.panes;
    sp.clear();
    for (int i = 0; i < splitCount_ && i < (int)panes_.size(); i++) {
        Settings::PaneState ps;
        // FTP locations are never persisted: restoring one would auto-connect
        // on launch (and, while the connect path is fragile, crash on startup
        // in a self-perpetuating loop). FTP panes restart at local home;
        // connections themselves live in settings.conns for manual opening.
        ps.loc = panes_[i].loc.src == Src::Remote ? locEncode(effectiveHome())
                                                : locEncode(panes_[i].loc);
        ps.view = panes_[i].viewMode;
        ps.sort = panes_[i].sortMode;
        sp.push_back(ps);
    }
    store_.settings.splitCount = splitCount_;
    store_.settings.divider1 = divider1_;
    store_.settings.divider2 = divider2_;
    store_.save();
}

void App::restorePanes() {
    auto& sp = store_.settings.panes;
    for (int i = 0; i < splitCount_ && i < (int)sp.size() && i < (int)panes_.size(); i++) {
        Loc l;
        // Ignore saved FTP locations (see persistPanes): never auto-connect
        // on launch. The pane keeps its local-home default from init.
        if (locDecode(sp[i].loc, l) && l.src != Src::Remote) panes_[i].loc = l;
        panes_[i].viewMode = sp[i].view == 1 ? 1 : 0;
        panes_[i].sortMode = std::max(0, std::min(3, sp[i].sort));
    }
}

} // namespace fx
