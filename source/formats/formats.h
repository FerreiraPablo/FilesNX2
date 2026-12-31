#pragma once
#include "core.h"

namespace fx {
class App;

// File-format registry + viewer/editor component contract.
//
// Each file kind is handled by an independent UI component module that
// exposes the same App-method quintet (open*/draw*/ *Pointer/update*/close*/
// finishClose*) plus its state struct in app/states.h:
//   image viewer/editor  ui/viewers/viewer_image.cpp     ViewerState
//   audio player         ui/viewers/viewer_audio.cpp     AudioState (engine: media/)
//   text reader          ui/viewers/viewer_text.cpp      TextState
//   Markdown renderer    ui/viewers/viewer_markdown.cpp  (used by the text reader)
//   JSON editor          ui/viewers/editor_json.cpp      JsonState
//   archive extraction   formats/archive_extract.cpp
//   .nro launch          formats/formats_nro.cpp
// Shared document loading (local/remote) lives in ui/viewers/doc_io.*, and remote
// access goes through platform/connection.h providers — components never
// depend on a protocol directly.
//
// Adding a format: (1) write the component module + state struct,
// (2) add one FileFormatHandler row in formats.cpp. Handlers are tried in
// ascending priority by App::tryOpenWithFormats; the first whose matches()
// returns true handles the open. openEntry and the rest of the UI do not
// change.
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
