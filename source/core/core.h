#pragma once
#include <string>
#include <vector>
#include <memory>
#include <cstdint>
#include <ctime>

namespace fx {

using std::string;
using std::vector;

string toLower(string s);
bool startsWith(const string& s, const string& p);
bool endsWith(const string& s, const string& p);
string trim(const string& s);
string baseNameOf(const string& path);          // last component
string dirNameOf(const string& path);           // parent path ("" if none, "/" aware)
string joinPath(const string& a, const string& b);
vector<string> pathComponents(const string& path); // ignores empty + "."
string extOf(const string& name);               // lower-case, no dot
string formatSize(long long bytes);
string formatDate(time_t t);
string formatDateTime(time_t t);
bool ensureDir(const string& path);             // mkdir -p semantics for existing style paths
bool writeTextFile(const string& path, const string& data);
bool readTextFile(const string& path, string& out);
bool fileExists(const string& path);
long long fileSizeOf(const string& path);
string uniquePath(const string& path);          // path, path 2, path 3...
long long nowSeconds();
void bootLog(const char* msg); // appends to sdmc:/switch/FileExplorerPremium/boot.log

// ---- SHA-256 (for key derivation; not a general crypto suite) ----
struct Sha256 {
    uint32_t h[8]; uint64_t len = 0; uint8_t buf[64]; size_t bufLen = 0;
    void init();
    void update(const void* data, size_t n);
    void finish(uint8_t out[32]);
};
void sha256Of(const void* data, size_t n, uint8_t out[32]);
string hexEncode(const uint8_t* data, size_t n);
bool hexDecode(const string& hex, vector<uint8_t>& out);

// XOR keystream derived from a 32-byte key: block i = SHA256(key || i)
void xorKeystream(const uint8_t key[32], const uint8_t* in, size_t n, uint8_t* out);

// ---- Minimal JSON ----
struct Json {
    enum Type { Null, Bool, Num, Str, Arr, Obj } type = Null;
    bool b = false;
    double n = 0;
    string s;
    vector<Json> arr;
    vector<std::pair<string, Json>> obj;
    const Json* find(const string& key) const {
        if (type != Obj) return nullptr;
        for (auto& kv : obj) if (kv.first == key) return &kv.second;
        return nullptr;
    }
    string asStr(const string& def = "") const { return type == Str ? s : def; }
    long long asInt(long long def = 0) const { return type == Num ? (long long)n : def; }
    bool asBool(bool def = false) const { return type == Bool ? b : def; }
};
Json jsonParse(const string& text);
string jsonStringifyPretty(const Json& j, int indent = 0);
string jsonEscape(const string& s);
string jsonStringify(const Json& j);

// ---- Locations & entries ----
enum class Src { Local, Remote, Ftp = Remote, Trash };

struct Loc {
    Src src = Src::Local;
    int conn = -1;              // Ftp connection id (Ftp only)
    string path = "sdmc:/";     // Local: absolute sdmc:/... ; Ftp: /remote/path ; Trash: "" (root)
    bool operator==(const Loc& o) const { return src == o.src && conn == o.conn && path == o.path; }
};

string locEncode(const Loc& l);
bool locDecode(const string& s, Loc& out);
string locDisplayName(const Loc& l, const string& connTitle = "");

enum class EntryKind { Folder, Image, Video, Audio, Text, Archive, Code, App, Other };

struct Entry {
    string name;
    string displayName; // optional friendly label (e.g. .nro nacp title); empty = use name
    string path;       // within source (local absolute, ftp remote path, trash item name)
    bool dir = false;
    long long size = 0;
    long long mtime = 0;
    EntryKind kind = EntryKind::Other;
};

Loc childLoc(const Loc& parent, const Entry& e);
EntryKind kindForName(const string& name, bool dir);
const char* kindLabel(EntryKind k);

// ---- FTP connections & settings ----
struct FtpConn {
    int id = 0;
    string title;
    string host, user;
    string passEnc;             // hex(xor(password))
    int port = 21;
    bool ftps = false;
    bool ftpsImplicit = false;
    bool passive = true;
    bool verify = true;
    string startPath = "/";
    int kind = 0;                 // connection provider kind (0 = FTP; see platform/connection.h)
    string resolvedIp;            // runtime only: pre-resolved host (not serialized)
};

struct Settings {
    int themeMode = 0;          // 0 auto, 1 light, 2 dark
    int accent = 0;
    int textScale = 3;          // 0 S, 1 M, 2 L, 3 XL (default XL on first launch)
    bool reduceMotion = false;
    bool showHidden = false;
    bool showNroTitles = false; // show .nro nacp titles instead of filenames (default: filenames)
    bool showGridSize = true;   // show file size under the name in grid view
    bool openDoubleTap = true;  // touch: double-tap opens items (single tap selects)
    bool selectLongPressOnly = true;  // touch: drag anywhere scrolls; selection/file-drag only via long-press (default on)
    bool skipTrash = false;       // local deletes are permanent immediately; Trash is never filled
    int language = 0;           // 0 en, 1 es, 2 fr, 3 pt (see i18n.h Lang)
    int splitCount = 1;
    string pinSaltHex;          // empty = no PIN
    string pinHashHex;          // sha256(salt || pin) hex
    vector<FtpConn> conns;
    vector<string> favorites;   // locEncode strings
    vector<string> recents;     // locEncode strings, newest first
    // persisted pane state
    struct PaneState { string loc; int view = 0; int sort = 0; float divider = 0.5f; };
    vector<PaneState> panes;
    float divider1 = 0.5f, divider2 = 0.5f;
};

class Store {
public:
    Settings settings;
    bool unlocked = false;      // true when password key can decrypt
    string pinCache;            // PIN while unlocked (memory only)

    void init(const string& baseDir);
    void load();
    void save();

    // PIN / key handling
    bool hasPin() const { return !settings.pinHashHex.empty(); }
    bool tryUnlock(const string& pin);            // sets unlocked if no pin or pin matches
    void lock() { unlocked = false; pinCache.clear(); }
    bool setPin(const string& pin);               // "" removes pin; re-encrypts passwords
    string decryptPass(const FtpConn& c) const;   // "" when locked or empty
    string encryptPass(const string& plain) const;

    FtpConn* findConn(int id);
    const FtpConn* findConn(int id) const;
    int nextConnId();
    void addFavorite(const Loc& l);
    void removeFavorite(const Loc& l);
    void addRecent(const Loc& l);

    string baseDir() const { return baseDir_; }
    string trashDir() const { return baseDir_ + "trash/"; }
    string cacheDir() const { return baseDir_ + "cache/"; }

private:
    string baseDir_;
    void deriveKey(uint8_t out[32]) const;
    string sessionSalt() const { return pinCache.empty() ? string("fep-device-v1") : pinCache; }
};

} // namespace fx
