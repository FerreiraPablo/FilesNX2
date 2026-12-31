#include "core.h"
#include "i18n.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>
#include <dirent.h>
#include <mutex>
#include <unistd.h>

namespace fx {

// ---------------- Locations ----------------
string locEncode(const Loc& l) {
    if (l.src == Src::Local) return "L:" + l.path;
    if (l.src == Src::Trash) return "T:";
    return "F:" + std::to_string(l.conn) + ":" + l.path;
}
bool locDecode(const string& s, Loc& out) {
    if (startsWith(s, "L:")) { out.src = Src::Local; out.conn = -1; out.path = s.substr(2); if (out.path.empty()) out.path = "sdmc:/"; return true; }
    if (startsWith(s, "T:")) { out.src = Src::Trash; out.conn = -1; out.path = ""; return true; }
    if (startsWith(s, "F:")) {
        size_t pos = s.find(':', 2);
        if (pos == string::npos) return false;
        out.src = Src::Remote;
        out.conn = atoi(s.substr(2, pos-2).c_str());
        out.path = s.substr(pos+1);
        if (out.path.empty()) out.path = "/";
        return true;
    }
    return false;
}
static bool isRootish(const string& p) {
    return p == "/" || p == "sdmc:/" || p == "sdmc:";
}
string locDisplayName(const Loc& l, const string& connTitle) {
    if (l.src == Src::Trash) return tr("Trash");
    if (l.src == Src::Remote) {
        if (l.path == "/" || l.path.empty()) return connTitle.empty() ? string(tr("Network")) : connTitle;
        return baseNameOf(l.path);
    }
    if (isRootish(l.path)) return tr("SD Card");
    string b = baseNameOf(l.path);
    return b.empty() ? string(tr("SD Card")) : b;
}

Loc childLoc(const Loc& parent, const Entry& e) {
    Loc l = parent;
    l.path = e.path;
    return l;
}

// ---------------- Entry kinds ----------------
EntryKind kindForName(const string& name, bool dir) {
    if (dir) return EntryKind::Folder;
    string e = extOf(name);
    auto in = [&](const char* list) {
        // space-separated extensions
        const char* p = list;
        while (*p) {
            while (*p == ' ') p++;
            const char* q = strchr(p, ' ');
            string w = q ? string(p, q-p) : string(p);
            if (w == e) return true;
            if (!q) break;
            p = q + 1;
        }
        return false;
    };
    if (in("jpg jpeg png gif webp bmp avif tiff tif")) return EntryKind::Image;
    if (in("mp4 mkv webm avi mov m4v")) return EntryKind::Video;
    if (in("mp3 wav flac ogg m4a aac opus")) return EntryKind::Audio;
    if (in("txt md log pdf doc docx keys conf yaml yml toml properties env text asc sh")) return EntryKind::Text;
    if (in("zip rar 7z tar gz bz2 xz")) return EntryKind::Archive;
    if (in("c cpp h hpp rs py js ts json xml html css lua")) return EntryKind::Code;
    if (in("nro nsp nca")) return EntryKind::App;
    return EntryKind::Other;
}
const char* kindLabel(EntryKind k) {
    switch (k) {
        case EntryKind::Folder: return "Folder";
        case EntryKind::Image: return "Image";
        case EntryKind::Video: return "Video";
        case EntryKind::Audio: return "Audio";
        case EntryKind::Text: return "Text";
        case EntryKind::Archive: return "Archive";
        case EntryKind::Code: return "Code";
        case EntryKind::App: return "Application";
        default: return "File";
    }
}

} // namespace fx
