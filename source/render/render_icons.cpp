#include "render.h"
#include "render_internal.h"
#include "core.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>

namespace fx {

// ================= icons =================
static const char* iconAssetName(Icon i) {
    switch (i) {
        case Icon::Folder: return "folder";
        case Icon::FolderPlus: return "folderplus";
        case Icon::File: return "file";
        case Icon::Image: return "image";
        case Icon::Music: return "music";
        case Icon::Video: return "video";
        case Icon::Archive: return "archive";
        case Icon::Code: return "code";
        case Icon::App: return "app";
        case Icon::Clock: return "clock";
        case Icon::Star: return "star";
        case Icon::StarOutline: return "staro";
        case Icon::Globe: return "globe";
        case Icon::Trash: return "trash";
        case Icon::Search: return "search";
        case Icon::Grid: return "grid";
        case Icon::List: return "list";
        case Icon::Split: return "split";
        case Icon::Sidebar: return "sidebar";
        case Icon::Plus: return "plus";
        case Icon::X: return "x";
        case Icon::Check: return "check";
        case Icon::ChevronLeft: return "chevl";
        case Icon::ChevronRight: return "chevr";
        case Icon::ChevronUp: return "chevu";
        case Icon::ChevronDown: return "chevd";
        case Icon::Gear: return "gear";
        case Icon::Back: return "back";
        case Icon::Forward: return "fwd";
        case Icon::Up: return "up";
        case Icon::Download: return "download";
        case Icon::Upload: return "upload";
        case Icon::Lock: return "lock";
        case Icon::Eye: return "eye";
        case Icon::RotateLeft: return "rotl";
        case Icon::RotateRight: return "rotr";
        case Icon::Crop: return "crop";
        case Icon::Pin: return "pin";
        case Icon::Home: return "home";
        case Icon::Info: return "info";
        case Icon::Play: return "play";
        case Icon::Pause: return "pause";
        case Icon::SkipBack: return "skipback";
        case Icon::SkipForward: return "skipfwd";
        case Icon::Repeat: return "repeat";
        case Icon::Shuffle: return "shuffle";
        case Icon::Split1: return "split1";
        case Icon::Split3: return "split3";
    }
    return "file";
}

void Renderer::drawIcon(Icon icon, float cx, float cy, float size, const Color& c) {
    std::string path = std::string("romfs:/assets/icons/") + iconAssetName(icon) + ".png";
    TexPtr t = loadTex(path);
    if (t) {
        // Prescale (float bilinear, cached per size bucket) then 1:1 blit:
        // smooth glyph edges without per-frame resampling cost/banding.
        int pw = std::max(8, (int)lround(size * 1.5f));
        int ph = pw;
        int qw = std::max(8, ((pw + 7) / 8) * 8);
        int qh = std::max(8, ((ph + 7) / 8) * 8);
        TexPtr small = prescale(t, qw, qh);
        if (small) {
            float dw = qw / 1.5f, dh = qh / 1.5f;
            drawTex(small, cx - dw * 0.5f, cy - dh * 0.5f, dw, dh, c);
            return;
        }
        drawTex(t, cx - size * 0.5f, cy - size * 0.5f, size, size, c);
        return;
    }
    // Fallback (asset missing): simple filled rounded square.
    drawRR(cx - size * 0.36f, cy - size * 0.36f, size * 0.72f, size * 0.72f, size * 0.16f, c);
}

} // namespace fx
