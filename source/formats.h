#pragma once
#include "core.h"

namespace fx {
class App;

// One entry in the file-format registry: how a file kind is opened.
// Handlers are tried in ascending priority by App::tryOpenWithFormats;
// the first whose matches() returns true handles the open. Adding a new
// format = one registry entry here (plus its opener/viewer); openEntry and
// the rest of the UI do not change.
struct FileFormatHandler {
    const char* id;
    int priority; // lower runs first
    bool (*matches)(const Entry& e);
    void (App::*open)(int paneIdx, int viewIdx);
};

} // namespace fx
