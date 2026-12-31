#include "app.h"
#include "formats.h"
#include <algorithm>

namespace fx {

using namespace platform;
namespace {

bool matchApp(const Entry& e) { return e.kind == EntryKind::App; }
bool matchImage(const Entry& e) { return e.kind == EntryKind::Image; }
bool matchArchive(const Entry& e) { return e.kind == EntryKind::Archive; }
bool matchJson(const Entry& e) { return extOf(e.name) == "json"; }
bool matchAudio(const Entry& e) { return e.kind == EntryKind::Audio; }
bool matchText(const Entry& e) {
    static const char* readerExts[] = {"txt","md","markdown","log","csv","ini","cfg","xml","c","h","cpp","hpp","cc","py","js","ts","lua","rs","sh","htm","html","keys","conf","yaml","yml","toml","env","properties","text","asc"};
    std::string ext = extOf(e.name);
    for (auto* x : readerExts) if (ext == x) return true;
    // Unknown extension: sniff the content. Only local paths can be probed
    // (FTP/Trash entry paths are not local files; fopen simply fails).
    if (e.kind == EntryKind::Video || e.kind == EntryKind::Audio) return false;
    return isTextLikeFile(e.path);
}

} // namespace

bool App::tryOpenWithFormats(int paneIdx, int viewIdx, const Entry& e) {
    // Table formed inside a member function so it may name private openers.
    static const FileFormatHandler kHandlers[] = {
        {"nro-launch",  10, matchApp,     &App::openAppEntry},
        {"image-viewer", 20, matchImage,  &App::openViewer},
        {"archive",     30, matchArchive, &App::openArchiveEntry},
        {"json-editor", 40, matchJson,    &App::openJsonEditor},
        {"audio-player", 50, matchAudio,  &App::openAudioPlayer},
        {"text-reader", 60, matchText,    &App::openTextEntry},
    };
    static const std::vector<FileFormatHandler> handlers = [] {
        std::vector<FileFormatHandler> h(std::begin(kHandlers), std::end(kHandlers));
        std::stable_sort(h.begin(), h.end(),
                         [](const FileFormatHandler& a, const FileFormatHandler& b) { return a.priority < b.priority; });
        return h;
    }();
    for (auto& h : handlers) {
        if (h.matches(e)) {
            (this->*h.open)(paneIdx, viewIdx);
            return true;
        }
    }
    return false;
}

} // namespace fx
