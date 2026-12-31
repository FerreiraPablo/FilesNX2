#pragma once
#include "theme.h"
#include "core.h"
#include "fs.h"
#include "render.h"
#include <SDL.h>
#include <set>
#include <map>
#include <memory>
#include <mutex>

#ifdef __SWITCH__
#include <switch.h>
#endif

namespace fx {

struct RectF {
    float x = 0, y = 0, w = 0, h = 0;
    bool contains(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

// Rubber-band mapping for overscroll: beyond [0,max] movement is damped.
inline float rubberizeScroll(float raw, float maxV) {
    if (raw < 0) return raw * 0.35f;
    if (raw > maxV) return maxV + (raw - maxV) * 0.35f;
    return raw;
}

enum class Zone { Sidebar, Toolbar, Header, Pane, Divider, Sheet };
enum class LastInput { Touch, Mouse, Keyboard, Pad };

struct Pane {
    Loc loc;
    std::vector<Loc> histBack, histFwd;
    std::vector<Entry> entries;          // unfiltered, unsorted raw listing
    std::vector<int> view;               // indices into entries after filter+sort
    int viewMode = 0;                    // 0 grid, 1 list
    int sortMode = 0;                    // 0 name, 1 date, 2 size, 3 kind
    bool sortAsc = true;
    int focusIdx = 0;                    // index into view
    std::set<std::string> selected;      // entry.path set
    bool selecting = false;
    float scroll = 0, scrollTarget = 0;
    double lastScrollInput = 0;
    std::string search;
    bool loading = false;
    std::string loadErr;
    int listGen = 0;
    float navShift = 0;                  // animated content offset on navigate
    bool navForward = true;
    // computed layout (design px, relative to pane content origin)
    std::vector<RectF> itemRects;
    int cols = 1;
    float cellW = 0, cellH = 0, contentH = 0, originX = 0, originY = 0;
};

struct SideRow {
    enum Kind { Nav, AddConn, TrashRow, SettingsRow, Sep, SectionHead } kind = Nav;
    std::string label;
    Icon icon = Icon::Folder;
    Loc loc;
    int connId = -1;
    bool active = false;
    std::string status; // for ftp: "", "busy", "error"
    RectF rect;
};

struct ToolbarBtn {
    std::string id;
    Icon icon = Icon::Folder;
    std::string label;
    RectF rect;
    bool enabled = true;
    bool selected = false;
    bool accent = false;
};

struct PendingList {
    int pane = 0;
    int gen = 0;
    Loc loc;
    bool done = false;
    bool ok = false;
    std::vector<Entry> entries;
    std::string err;
    std::mutex m;
};

struct Toast {
    std::string msg;
    std::string actionLabel;
    int action = 0;
    double until = 0;
    float anim = 0;
};

struct ClipState {
    Loc src;
    std::vector<Entry> items;
    bool cut = false;
    bool valid = false;
};

struct DragItem {
    Loc src;
    Entry entry;
};

struct DragState {
    bool active = false;
    bool controllerGrab = false;
    std::vector<DragItem> items;
    int sourcePane = -1;
    Spring x{ }, y{ };
    float grabDX = 0, grabDY = 0;    // pointer minus ghost centre offset
    int hoverPane = -1;
    int hoverViewIdx = -1;
    int hoverSideIdx = -1;
    double hoverSince = 0;
    bool dropping = false;
    float dropAnim = 0;              // 0..1 shrink-back animation
    float dropFromX = 0, dropFromY = 0, dropToX = 0, dropToY = 0;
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

enum SheetKind { SheetNone, SheetConfirm, SheetMenu, SheetFtpForm, SheetSettings, SheetProperties, SheetJobs };

struct MenuItem {
    std::string label;
    Icon icon = Icon::Folder;
    int action = 0;
    bool danger = false;
    bool disabled = false;
};

enum Act {
    ActNone = 0,
    ActOpen, ActAddFavorite, ActRemoveFavorite, ActCopy, ActCut, ActPaste,
    ActDuplicate, ActRename, ActTrash, ActDeleteForever, ActProperties,
    ActNewFolder, ActNewText, ActSelectAll, ActDoneSelecting,
    ActRestore, ActEmptyTrash, ActEditConnection, ActDeleteConnection,
    ActConnect, ActCancelDrag, ActExtract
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

struct SheetState {
    SheetKind kind = SheetNone;
    // confirm
    std::string title, message;
    std::string confirmLabel = "OK";
    bool destructive = false;
    int confirmAction = 0;
    Loc payloadLoc;
    std::vector<Entry> payloadItems;
    int payloadPane = -1;
    // menu
    std::vector<MenuItem> menu;
    float anchorX = 0, anchorY = 0;
    // ftp form
    struct Field { std::string key, label, value; bool secret = false; };
    std::vector<Field> fields;
    int editConnId = -1;
    bool fPassive = true, fFtps = false, fImplicit = false, fVerify = true;
    std::string formErr, formStatus;
    bool testing = false;
    int activeField = -1;
    bool inlineEdit = false;
    // properties
    std::vector<std::pair<std::string,std::string>> propLines;
    Spring anim = springSmooth(0);
    bool closing = false;
    int focusIdx = 0;
    int settingsTab = 0; // SheetSettings category (0 Appearance, 1 Browsing, 2 Security, 3 Connections, 4 App)
    int connSel = 0;       // selected connection row in Settings > Connections
    Spring tabPill;            // sliding selection pill in the settings sidebar (x = row Y)
    bool tabPillInit = false;
    int settingsTabShown = 0;  // last tab whose content was drawn (transition trigger)
    float tabAnimT = 1.0f;     // tab content transition progress 0..1
    int tabAnimDir = 1;
};

class App {
public:
    bool init(SDL_Window* win, SDL_Renderer* r);
    void shutdown();
    void frame(float dt);
    void onEvent(const SDL_Event& e);
    bool quit() const { return quit_; }

private:
    SDL_Window* win_ = nullptr;
    Renderer rend_;
    Theme theme_;
    bool darkNow_ = false;
    Store store_;
    JobRunner jobs_;
    bool quit_ = false;
    double timeSec_ = 0;
    float textFactor_ = 1.0f;

    // layout springs
    Spring sidebarXS_{ };        // animated sidebar width (0..320)
    bool sidebarCollapsed_ = false;
    Spring barAnim_ = springSmooth(1);
    std::vector<Spring> paneSpringsX_, paneSpringsW_;
    struct PaneRect { float x = 0, w = 0, y = 0, h = 0; };
    std::vector<PaneRect> paneRects_;
    float contentTop_ = lay::toolbarH;
    float contentBottom_ = lay::designH - lay::promptBarH;

    std::vector<Pane> panes_;
    int activePane_ = 0;
    int splitCount_ = 1;
    float divider1_ = 0.5f, divider2_ = 0.5f;

    Zone zone_ = Zone::Pane;
    LastInput lastInput_ = LastInput::Pad;
    int toolbarFocus_ = 0;
    int headerFocus_ = 0;
    std::string headerFocusId_;
    int headerFocusPane_ = -1;
    int sidebarFocus_ = 0;
    int dividerFocus_ = 0;
    std::vector<ToolbarBtn> toolbarBtns_;
    std::vector<SideRow> sideRows_;
    float sideScroll_ = 0, sideScrollT_ = 0;
    std::map<int, bool> connBusyIds_;

    // pointer
    struct Pointer {
        bool down = false;
        int id = -1;
        bool touch = false;
        float x = 0, y = 0, sx = 0, sy = 0, lx = 0, ly = 0;
        double t0 = 0;
        bool longPressed = false;
        int downPane = -1, downViewIdx = -1;
        int tapViewIdx = -1; // full-cell index for touch taps starting outside the thumb zone
        bool candidateDrag = false;
        bool rubber = false;
        float rbX0 = 0, rbY0 = 0, rbX1 = 0, rbY1 = 0;
        bool moved = false;
        bool rubberCandidate = false;
        float scrollStart = 0;
        int rubberPane = -1;
        std::set<std::string> rbBase;
        int downButton = 1;
        bool ctrlHeld = false, shiftHeld = false;
        double lastClickT = 0;
        int lastClickPane = -1, lastClickIdx = -1;
    } ptr_;
    std::map<int, std::pair<float,float>> fingers_;
    float pinchD0_ = 0, pinchZoom0_ = 1;
    float pinchMidX0_ = 0, pinchMidY0_ = 0; // last pinch midpoint (focal tracking)
    float mouseX_ = 0, mouseY_ = 0;
    bool mouseInside_ = false;

    // drag & drop
    DragState drag_;
    ClipState clip_;

    // sheets / toasts / lock
    SheetState sheet_;
    std::vector<Toast> toasts_;
    bool locked_ = false;
    std::string lockPin_;
    int lockFocus_ = 0;
    std::string lockErr;

    // viewer
    ViewerState viewer_;
    AudioState player_;
    TextState text_;
    JsonState json_;

    // async listings
    std::vector<std::shared_ptr<PendingList>> pendings_;
    std::shared_ptr<PendingList> ftpTestPend_;
    float lastDt_ = 0.016f;

    // thumbnails (decoded on worker threads, never on the UI thread)
    std::unordered_map<std::string, TexPtr> thumbCache_;
    std::vector<std::string> thumbOrder_;
    std::vector<Entry> thumbQueue_;
    std::set<std::string> thumbQueued_;
    std::set<std::string> thumbBad_;
    struct ThumbResult {
        std::string key;
        TexPtr tex;
    };
    std::mutex thumbMutex_;
    std::vector<Entry> thumbWorkQ_;
    std::vector<ThumbResult> thumbResults_;
    std::thread thumbThread_;
    bool thumbStop_ = false;
    void thumbWorkerLoop();
    double lastBootLogT_ = 0;

    // inline text editing (keyboard/mouse)
    bool inlineEdit_ = false;
    std::string* inlineTarget_ = nullptr;
    int inlineMax_ = 0;

#ifdef __SWITCH__
    PadState pad_{};
    uint64_t hidMouseSampling_ = 0;
    uint64_t hidLastSampling_[4] = {0, 0, 0, 0};
    int32_t hidSlotX_[4] = {0, 0, 0, 0};
    int32_t hidSlotY_[4] = {0, 0, 0, 0};
    uint32_t hidMouseButtons_ = 0;
    int32_t hidPrevX_ = 0, hidPrevY_ = 0;
    bool hidMouseSeen_ = false;
    bool sdlMouseThisFrame_ = false;
    void pollMouse();
#if defined(FEP_S2)
    PadState pointerPad_{};
    PadPointer pointer_{};
    bool pointerOpen_ = false;
    bool pointerDown_ = false;
    uint64_t pointerMovedAtMs_ = 0;
    uint64_t pointerClickMask_ = 0;
    void pollPointer();
    bool controllerCursorShown(uint64_t nowMs) const;
#endif
    uint64_t padDownPrev_ = 0, padHeldPrev_ = 0;
    double aHeldSince_ = -1;
    bool padPendingOpen_ = false;
    int padPendingPane_ = -1, padPendingIdx_ = -1;
    float stickRepT_[4] = {0,0,0,0};
    bool stickDirPrev_[4] = {false,false,false,false};
#endif
    double stickFocusAcc_ = 0;
    // hit-test caches rebuilt every draw
    struct HeaderBtn { std::string id; RectF rect; int pane = 0; bool enabled = true; bool focusable = false; };
    std::vector<HeaderBtn> headerBtns_;
    std::vector<std::vector<std::pair<RectF, Loc>>> pathSegs_;
    std::vector<RectF> pathFields_;
    // divider dragging
    int dividerDragIdx_ = -1;
    float dividerStartX_ = 0, dividerStartRatio_ = 0.5f;
    bool dividerDown_ = false;
    // controller double-tap tracking
    double padLastATime_ = 0;
    int padLastAPane_ = -1, padLastAIdx_ = -1;
    // queued sheet click (set by pointerDown, consumed by sheet drawing)
    float sheetClickX_ = -1, sheetClickY_ = -1;
    bool sheetClickQueued_ = false;
    std::vector<std::pair<RectF, int>> toastRects_;
    Loc lastDeletedLoc_;
    std::vector<Entry> lastDeletedItems_;
    Loc parentLocOf(const Loc& l) const;
    void handleToolbarId(const std::string& id, int paneIdx);
    void handleHeaderId(const std::string& id, int paneIdx);
    void searchPathEdit(int paneIdx);
    int sheetFocusableCount();
    void sheetActivateFocused();

    // ---- helpers ----
    void applyTheme();
    bool isDarkNow() const;
    void toast(const std::string& msg, const std::string& actionLabel = "", int action = 0);
    void updateToasts(float dt);

    // layout / geometry
    void computeLayout(float dt);
    void computePaneItems(Pane& p, float paneW);
    float paneContentW(int i) const;
    int paneAt(float x, float y) const;
    int viewIdxAt(int pane, float x, float y) const; // design coords
    int viewIdxAtThumb(int pane, float x, float y) const; // icon/thumbnail zone only (touch hit)
    void rebuildView(Pane& p);
    void sortEntries(Pane& p);
    const Entry* entryAt(int pane, int viewIdx) const;
    Entry* entryAt(int pane, int viewIdx);

    // navigation / data
    void navigate(int paneIdx, const Loc& loc, bool pushHist = true, bool forwardDir = true);
    void goBack(int paneIdx);
    void goForward(int paneIdx);
    void refreshPane(int paneIdx);
    void finishPendingLists();
    void startFtpList(int paneIdx, const Loc& loc, const FtpConn& conn, const std::string& pass);
    void addRecentFor(const Loc& loc);
    Loc effectiveHome() const;

    // selection helpers
    bool isSelected(const Pane& p, const Entry& e) const { return p.selected.count(e.path) > 0; }
    std::vector<Entry> selectedEntries(int paneIdx) const;
    void enterSelecting(int paneIdx, bool on);

    // actions
    bool showSwkbd(const std::string& initial, std::string& out, const std::string& header = "",
                   bool numeric = false, bool password = false, int maxLen = 128, int minLen = 0);
    void openEntry(int paneIdx, int viewIdx);
    bool tryOpenWithFormats(int paneIdx, int viewIdx, const Entry& e); // formats.cpp registry
    void openAppEntry(int paneIdx, int viewIdx);
    void openArchiveEntry(int paneIdx, int viewIdx);
    void openTextEntry(int paneIdx, int viewIdx);
    void openAudioPlayer(int paneIdx, int viewIdx);
    void launchNroEntry(const string& path);
    void openContextMenu(int paneIdx, int viewIdx, float x, float y);
    void doMenuAction(int action, int paneIdx, int viewIdx);
    void enqueueTransfer(const Loc& src, const Loc& dst, const std::vector<Entry>& items, bool moveMode);
    void enqueueDelete(const Loc& src, const std::vector<Entry>& items, bool toTrash);
    void requestDelete(const Loc& src, const std::vector<Entry>& items, bool permanent);
    void confirmedDelete();
    void requestEmptyTrash();
    void confirmedEmptyTrash();
    void requestDeleteConnection(int connId);
    void confirmedDeleteConnection();
    void pasteClipboard(int dstPaneIdx);
    void newFolderIn(int paneIdx);
    void newTextIn(int paneIdx);
    void renameEntry(int paneIdx, int viewIdx);
    void duplicateSelected(int paneIdx);
    void toggleFavoriteFor(int paneIdx, int viewIdx);
    void toggleFavoriteHere(int paneIdx);
    bool isFavorite(const Loc& l) const;
    void persistPanes();
    void restorePanes();

    // sheets
    void openConfirm(const std::string& title, const std::string& msg, const std::string& confirmLabel,
                     bool destructive, int action, const Loc& loc, const std::vector<Entry>& items, int paneIdx);
    void requestQuit();
    void openMenu(float x, float y, const std::vector<MenuItem>& items);
    void openProperties(int paneIdx, int viewIdx);
    void openFtpForm(int connId);
    void submitFtpForm(bool testOnly);
    void closeSheet();
    void finishCloseSheet();
    void sheetActionButton(int idx);
    void handleSheetClick(float x, float y, bool activate);
    void handleSheetPad(uint64_t down);
    void drawSheet();
    void drawConfirmSheet(bool clicked, float clickX, float clickY, float slide);
    void drawMenuSheet(bool clicked, float clickX, float clickY, float slide, float alpha);
    void drawFtpFormSheet(bool clicked, float clickX, float clickY, float slide);
    void drawSettingsSheet(bool clicked, float clickX, float clickY, float slide);
    void drawPropertiesSheet(bool clicked, float clickX, float clickY, float slide);
    void drawJobsSheet(bool clicked, float clickX, float clickY, float slide);

    // input
    void pointerDown(float x, float y, bool touch, int id, int button);
    void pointerMove(float x, float y);
    void pointerUp(float x, float y, bool touch, int id, int button);
    void pointerWheel(float dy);
    void startDragIfNeeded(float x, float y);
    void updateDragHover();
    void dropDrag();
    void cancelDrag();
    void pollPad(float dt);
    void padAction(uint64_t down, float dt);
    void padMoveFocus(int dx, int dy);
    std::vector<HeaderBtn> headerBtnsForPane(int pane) const;
    bool keyAction(const SDL_Event& e);

    // text viewer
    void openTextViewer(int paneIdx, int viewIdx);
    void closeTextViewer();
    void finishCloseText();
    void rewrapText();
    void drawTextViewer();
    void rewrapMarkdown();
    void drawTextMarkdown(float cardX, float cardY0, float cardW, float cardY1);
    void textScrollBy(float dy);
    float textFontSize() const;
    float textLineHeight() const;
    float textMaxScroll() const;
    // json editor
    void openJsonEditor(int paneIdx, int viewIdx);
    void closeJsonEditor(bool discard);
    void finishCloseJson();
    void requestCloseJson();
    void buildJsonRows();
    void drawJsonEditor();
    void jsonScrollBy(float dy);
    float jsonMaxScroll() const;
    Json* jsonFindPath(const std::string& path);
    void jsonActivateRow(int rowIdx);
    void jsonSave();
    void enqueueExtract(const Loc& src, const Entry& entry);

    // viewer
    void openViewer(int paneIdx, int viewIdx);
    bool loadViewerPixels(const std::string& path);
    void rebuildViewerTex();
    void viewerRotate(int steps);
    void viewerApplyCrop();
    bool viewerSave(bool asCopy);
    void closeViewer();
    void finishCloseViewer();
    void drawViewer();
    void viewerPointer(int kind, float x, float y);

    // audio player (source/player.cpp; engine/decoders in source/audio.cpp)
    bool loadAudioTrack(int idx, bool autoplay);
    void audioNextTrack(bool autoAdvance);
    void audioPrevTrack();
    void toggleAudioPlay();
    void closeAudioPlayer();
    void finishCloseAudioPlayer();
    void updateAudioPlayer(float dt);
    void drawAudioPlayer();
    void playerPointer(int kind, float x, float y);

    // drawing
    void draw();
    void drawSidebar();
    void drawToolbar();
    void drawPane(int i);
    void drawPathbar(int i, const RectF& r);
    void drawGridItem(int paneIdx, int viewIdx, const RectF& cell, bool isFocus, bool isHoverDrop);
    void drawListItem(int paneIdx, int viewIdx, const RectF& row, bool isFocus, bool isHoverDrop);
    void drawPromptBar();
    void drawDragGhost();
    void drawToasts();
    void drawCursor();
    void drawLock();
    void drawJobsBadge(int x, int y);
    std::string promptFor(const std::string& action, const std::string& device) const;
    void drawPromptItem(float x, float y, const std::string& device, const std::string& name,
                        const std::string& label, float& advanceX);
    Icon iconFor(const Entry& e) const;
    TexPtr thumbFor(const Entry& e, const Loc& loc);
    void processThumbQueue();
    std::vector<ToolbarBtn> buildToolbarButtons(float toolbarWidth);

    // sidebar model
    void rebuildSideRows();
    void activateSideRow(int idx);
};

} // namespace fx

// Defined in app.cpp; used by fs.cpp job runner to resolve FTP connections.
namespace fx { const FtpConn* jobResolveConn(int id); void jobRegisterStore(Store* s); }
