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

void App::launchNroEntry(const string& path) {
    NroMeta meta;
    if (!nroParseMeta(path, meta)) { toast(tr("Not a valid .nro file")); return; }
    if (meta.is32bit) { toast(tr("32-bit apps are not supported on S2")); return; }
    persistPanes();
    store_.save();
    string err;
    if (!nroLaunch(path, err)) { toast(err.empty() ? string(tr("Could not launch app")) : err); return; }
    // Exit cleanly: the resident hbloader loads the target app in our
    // place, and reloads Files (the default load) when it exits.
    quit_ = true;
}

// ---------------- open / menus ----------------
// Format openers registered in formats.cpp (priority order there). These
// wrappers hold the per-format preconditions/toasts for registry entries.
void App::openAppEntry(int paneIdx, int viewIdx) {
    Pane& p = panes_[paneIdx];
    const Entry* e = entryAt(paneIdx, viewIdx);
    if (!e) return;
    Entry cur = *e;
    if (extOf(cur.name) != "nro") { toast(tr("Only .nro apps can be launched")); return; }
    if (p.loc.src != Src::Local) { toast(tr("Only local apps can be launched")); return; }
    launchNroEntry(cur.path);
}

// openArchiveEntry + enqueueExtract live in formats/archive_extract.cpp.

void App::openTextEntry(int paneIdx, int viewIdx) {
    openTextViewer(paneIdx, viewIdx);
}

void App::openEntry(int paneIdx, int viewIdx) {
    Pane& p = panes_[paneIdx];
    const Entry* e = entryAt(paneIdx, viewIdx);
    if (!e) return;
    Entry cur = *e;
    if (cur.dir) {
        if (p.loc.src == Src::Trash) { toast(tr("Restore this item to open it")); return; }
        Loc target = childLoc(p.loc, cur);
        activePane_ = paneIdx;
        navigate(paneIdx, target);
        return;
    }
    if (tryOpenWithFormats(paneIdx, viewIdx, cur)) return;
    // generic fallback: properties
    openProperties(paneIdx, viewIdx);
}

void App::openContextMenu(int paneIdx, int viewIdx, float x, float y) {
    Pane& p = panes_[paneIdx];
    const Entry* e = entryAt(paneIdx, viewIdx);
    activePane_ = paneIdx;
    std::vector<MenuItem> items;
    if (e) {
        p.selected.insert(e->path);
        p.focusIdx = viewIdx;
        Loc el = childLoc(p.loc, *e);
        items.push_back({e->dir ? tr("Open") : tr("Open"), e->dir ? Icon::Folder : Icon::Eye, ActOpen, false, false});
        items.push_back({isFavorite(el) ? "Remove from Favorites" : "Add to Favorites", Icon::Star, ActAddFavorite, false, false});
        items.push_back({tr("Copy"), Icon::File, ActCopy, false, false});
        items.push_back({tr("Cut"), Icon::File, ActCut, false, false});
        items.push_back({tr("Duplicate"), Icon::File, ActDuplicate, false, p.loc.src == Src::Trash});
        if (p.loc.src != Src::Trash)
            items.push_back({tr("Rename"), Icon::File, ActRename, false, false});
        if (p.loc.src == Src::Trash) {
            items.push_back({tr("Restore"), Icon::Up, ActRestore, false, false});
            items.push_back({tr("Delete Permanently"), Icon::Trash, ActDeleteForever, true, false});
        } else {
            bool skipTrash = store_.settings.skipTrash && p.loc.src == Src::Local;
            items.push_back({skipTrash ? tr("Delete Permanently") : tr("Move to Trash"), Icon::Trash, ActTrash, true, false});
        }
        if (e->kind == EntryKind::Archive) {
            bool isZip = extOf(e->name) == "zip";
            items.push_back({isZip ? tr("Extract") : tr("Extract (ZIP only)"), Icon::Archive, ActExtract, false, !isZip});
        }
        items.push_back({tr("Get Info"), Icon::Info, ActProperties, false, false});
    } else {
        items.push_back({tr("New Folder"), Icon::FolderPlus, ActNewFolder, false, p.loc.src == Src::Trash});
        items.push_back({tr("New Text File"), Icon::File, ActNewText, false, p.loc.src != Src::Local});
        items.push_back({tr("Paste"), Icon::File, ActPaste, false, !clip_.valid});
        items.push_back({tr("Select All"), Icon::Check, ActSelectAll, false, false});
        if (p.loc.src == Src::Trash)
            items.push_back({tr("Empty Trash"), Icon::Trash, ActEmptyTrash, true, p.entries.empty()});
    }
    openMenu(x, y, items);
    // remember context target in payload (pane + view index encoded into payloadPane/view via title? use fields)
    sheet_.payloadPane = paneIdx;
    sheet_.confirmAction = viewIdx; // reuse: menu target view idx
}

void App::doMenuAction(int action, int paneIdx, int viewIdx) {
    Pane& p = panes_[paneIdx];
    switch (action) {
        case ActOpen: openEntry(paneIdx, viewIdx); break;
        case ActAddFavorite: toggleFavoriteFor(paneIdx, viewIdx); break;
        case ActCopy: {
            clip_.src = p.loc; clip_.items = selectedEntries(paneIdx); clip_.cut = false; clip_.valid = !clip_.items.empty();
            if (clip_.valid) toast(clip_.items.size() == 1 ? string(tr("Copied")) : trf("%d items copied", (int)clip_.items.size()));
            break;
        }
        case ActCut: {
            clip_.src = p.loc; clip_.items = selectedEntries(paneIdx); clip_.cut = true; clip_.valid = !clip_.items.empty();
            if (clip_.valid) toast(clip_.items.size() == 1 ? string(tr("Cut")) : trf("%d items cut", (int)clip_.items.size()));
            break;
        }
        case ActPaste: pasteClipboard(paneIdx); break;
        case ActDuplicate: duplicateSelected(paneIdx); break;
        case ActRename: renameEntry(paneIdx, viewIdx); break;
        case ActTrash: requestDelete(p.loc, selectedEntries(paneIdx), false); break;
        case ActDeleteForever: requestDelete(p.loc, selectedEntries(paneIdx), true); break;
        case ActRestore: {
            auto sel = selectedEntries(paneIdx);
            int okN = 0;
            string firstErr;
            for (auto& it : sel) {
                string err;
                if (trashRestore(store_.trashDir(), it.path, err)) okN++;
                else if (firstErr.empty()) firstErr = err;
            }
            refreshPane(paneIdx);
            toast(okN == (int)sel.size() ? tr("Restored") : (firstErr.empty() ? string(tr("Restore failed")) : firstErr));
            break;
        }
        case ActProperties: openProperties(paneIdx, viewIdx); break;
        case ActExtract: {
            const Entry* en = entryAt(paneIdx, viewIdx);
            if (en) enqueueExtract(p.loc, *en);
            break;
        }
        case ActNewFolder: newFolderIn(paneIdx); break;
        case ActNewText: newTextIn(paneIdx); break;
        case ActSelectAll: {
            for (int vi = 0; vi < (int)p.view.size(); vi++) {
                const Entry* e = entryAt(paneIdx, vi); if (e) p.selected.insert(e->path);
            }
            enterSelecting(paneIdx, true);
            break;
        }
        case ActEmptyTrash: requestEmptyTrash(); break;
        case ActEditConnection: openFtpForm(sheet_.payloadLoc.conn); break;
        case ActDeleteConnection: {
            int id = sheet_.payloadLoc.conn;
            auto& v = store_.settings.conns;
            v.erase(std::remove_if(v.begin(), v.end(), [&](const FtpConn& c) { return c.id == id; }), v.end());
            store_.save(); rebuildSideRows(); toast(tr("Connection deleted"));
            break;
        }
        default: break;
    }
}

} // namespace fx
