#pragma once
#include "core.h"
#include <string>

namespace fx {

// Shared document loading for viewer/editor components: reads a local file
// directly, or downloads a remote file (via the connection provider) into
// the cache dir as a temp copy. Used by the text reader and JSON editor.
bool readLocalOrRemote(const Loc& loc, const Entry& entry, const Store& store,
                       std::string& localPath, bool& isTemp, std::string& content, std::string& err);

} // namespace fx
