#include "doc_io.h"
#include "connection.h"
#include <cctype>

namespace fx::ui::viewers {

using namespace fx::platform::connections;

bool readLocalOrRemote(const Loc& loc, const Entry& entry, const Store& store,
                           std::string& localPath, bool& isTemp, std::string& content, std::string& err) {
    if (loc.src == Src::Local) {
        localPath = entry.path;
        isTemp = false;
        if (!readTextFile(localPath, content)) { err = "Could not read file."; return false; }
        return true;
    }
    if (loc.src == Src::Remote) {
        const FtpConn* c = store.findConn(loc.conn);
        if (!c) { err = "Connection not found."; return false; }
        ensureDir(store.cacheDir());
        std::string safe;
        for (char ch : entry.name) safe += (isalnum((unsigned char)ch) || ch == '.' || ch == '_' || ch == '-') ? ch : '_';
        localPath = store.cacheDir() + "edit_" + safe;
        isTemp = true;
        Progress prog;
        if (!providerForConn(*c)->download(*c, store.decryptPass(*c), entry.path, localPath, err, &prog)) {
            if (err.empty()) err = "Download failed.";
            return false;
        }
        if (!readTextFile(localPath, content)) { err = "Could not read downloaded file."; return false; }
        return true;
    }
    err = "Not available here.";
    return false;
}

} // namespace fx::ui::viewers
