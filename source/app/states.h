#pragma once
#include "core.h"
#include "render.h"
#include "theme.h"
#include <set>
#include <string>
#include <vector>

namespace fx {

// Viewer/editor component states (contract: formats/formats.h). Each UI
// handler component owns exactly one struct here and implements matching
// App methods in its own module:
//   ViewerState -> ui/viewers/viewer_image.cpp   (image viewer + crop editor)
//   AudioState  -> ui/viewers/viewer_audio.cpp   (audio player UI; engine in media/)
//   TextState   -> ui/viewers/viewer_text.cpp    (plain-text reader)
//                  + ui/viewers/viewer_markdown.cpp (Markdown parse/render)
//   JsonState   -> ui/viewers/editor_json.cpp    (JSON tree editor)

struct RectF {
    float x = 0, y = 0, w = 0, h = 0;
    bool contains(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

struct ViewerState {
    bool open = false;
    Loc srcLoc;
    Entry entry;
    std::string localPath;
    bool isTemp = false;
    std::vector<unsigned char> pixels;
    int iw = 0, ih = 0;
    TexPtr tex;
    TexPtr scaledCache;
    std::string scaledKey;
    int pixVersion = 0;
    bool texDirty = true;
    float zoom = 1, panX = 0, panY = 0;
    float zoomT = 1, panXT = 0, panYT = 0;
    bool cropMode = false;
    float cropX = 0, cropY = 0, cropW = 0, cropH = 0;
    int aspectIdx = 0;
    Spring openAnim;
    bool closing = false;
    RectF heroRect;
    bool opening = false;
    std::string saveErr;
};

struct AudioState {
    bool open = false, closing = false;
    Loc loc;
    std::vector<Entry> playlist;
    int index = -1;
    std::string localPath;
    bool isTemp = false;
    std::string title, artist, album, year;
    TexPtr cover;
    bool hasCover = false;
    Color gradTop{24, 24, 28}, gradBot{12, 12, 14};
    Color playAccent{0x0A, 0x84, 0xFF}; // vibrant accent sampled from cover art
    TexPtr gradTex; Color gradTexTop{0,0,0}, gradTexBot{0,0,0}; bool gradTexInit = false;
    bool playing = false;
    float duration = 0;
    bool shuffle = false;
    int repeat = 0; // 0 off, 1 all, 2 one
    Spring anim = springSmooth(0);
    float trackFade = 1.0f;
    bool seekDragging = false;
    float seekFrac = 0;
    float wavePhase = 0, waveAlpha = 0; // decorative seek-bar wave (playing only)
    float stickSeekAcc = 0;
    float volume = 1.0f;
    RectF coverRect;         // album art rect (volume dial tap target)
    bool volOverlay = false; // volume dial shown over the cover
    bool volDragging = false;
    int lastVolStep = -1;    // haptic tick tracking (10% steps)
    RectF seekRect, playRect, prevRect, nextRect, shuffleRect, repeatRect, closeRect;
};

struct TextState {
    bool open = false;
    Loc loc;
    Entry entry;
    std::string localPath;
    bool isTemp = false;
    std::string content;
    std::vector<std::string> lines;
    float scroll = 0, scrollT = 0;
    double lastScrollInput = 0;
    int fontIdx = 1;
    RectF backRect, fontMinusRect, fontPlusRect;
    bool dragging = false;
    bool closing = false;
    Spring anim = springSmooth(0);
    // Markdown rendering
    bool markdown = false;
    struct MdRun {
        std::string text;
        int weight = 400;
        bool italic = false;
        bool code = false;
        bool link = false;
        float sizeScale = 1.0f;
        float x = 0;
        float w = 0;
    };
    struct MdLine {
        enum Kind { Para, H1, H2, H3, List, Quote, Code, Hr, Blank } kind = Para;
        std::vector<MdRun> runs;
        float height = 0;
        std::string codeText;
        int listNum = 0;
    };
    std::vector<MdLine> mdLines;
    float mdTotalH = 0;
};

struct JsonState {
    bool open = false;
    Loc loc;
    Entry entry;
    std::string localPath;
    bool isTemp = false;
    Json root;
    bool rootValid = false;
    bool dirty = false;
    float scroll = 0, scrollT = 0;
    double lastScrollInput = 0;
    struct Row {
        int depth = 0;
        std::string key;
        std::string path;
        int kind = 0; // Json::Type
        bool hasChildren = false;
        bool collapsed = false;
        long long count = 0;
    };
    std::vector<Row> rows;
    std::set<std::string> collapsed;
    RectF backRect, saveRect;
    Spring anim = springSmooth(0);
    bool closing = false;
    bool dragging = false;
    float dragStartY = 0, dragStartScroll = 0;
    bool dragMoved = false;
};

} // namespace fx
