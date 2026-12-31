#pragma once
#include "core.h"

namespace fx {
class App;

// One entry in the file-format registry: how a file kind is opened.
// Handlers are tried in ascending priority by App::tryOpenWithFormats;
// the first whose matches() returns true handles the open. Adding a new
// format = one registry entry here (plus its opener/viewer); openEntry and
// the rest of the UI do not change.
// ---------- .nro metadata / launch (local files; formats_nro.cpp) ----------
struct NroMeta {
    bool valid = false;       // header + asset header parsed
    bool is32bit = false;     // A32 entry point (needs hbl32-style loader; unsupported here)
    string name, author, version;
    unsigned long long iconOffset = 0, iconSize = 0; // absolute file offset of embedded icon
};
bool nroParseMeta(const string& path, NroMeta& out);
bool nroReadIcon(const string& path, const NroMeta& meta, vector<unsigned char>& out);
// Cached parse for listing/stat paths (keyed by path+size+mtime).
bool nroMetaCached(const string& path, long long size, long long mtime, NroMeta& out);
// Arms the resident hbloader to load this .nro next (envSetNextLoad) and
// sets applet exit mode so exiting hands over to the loader. The caller
// should then quit the app cleanly; when the launched app exits, the
// loader reloads Files. Returns false with err set when unsupported.
bool nroLaunch(const string& path, string& err);

struct FileFormatHandler {
    const char* id;
    int priority; // lower runs first
    bool (*matches)(const Entry& e);
    void (App::*open)(int paneIdx, int viewIdx);
};

} // namespace fx
