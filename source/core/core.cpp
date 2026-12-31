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

// ---------------- string helpers ----------------
string toLower(string s) { for (char& c : s) c = (char)tolower((unsigned char)c); return s; }
bool startsWith(const string& s, const string& p) { return s.size() >= p.size() && s.compare(0, p.size(), p) == 0; }
bool endsWith(const string& s, const string& p) { return s.size() >= p.size() && s.compare(s.size()-p.size(), p.size(), p) == 0; }
string trim(const string& s) {
    size_t a = 0; while (a < s.size() && isspace((unsigned char)s[a])) a++;
    size_t b = s.size(); while (b > a && isspace((unsigned char)s[b-1])) b--;
    return s.substr(a, b-a);
}
string baseNameOf(const string& path) {
    if (path.empty()) return "";
    string p = path;
    while (p.size() > 1 && p.back() == '/') p.pop_back();
    size_t pos = p.find_last_of('/');
    if (pos == string::npos) return p;
    return p.substr(pos+1);
}
static bool isRootish(const string& p) {
    return p == "/" || p == "sdmc:/" || p == "sdmc:";
}
string dirNameOf(const string& path) {
    string p = path;
    while (p.size() > 1 && p.back() == '/') p.pop_back();
    size_t pos = p.find_last_of('/');
    if (pos == string::npos) return "";
    if (pos == 0) return "/";
    string d = p.substr(0, pos);
    if (d == "sdmc:") return "sdmc:/";
    return d;
}
string joinPath(const string& a, const string& b) {
    if (b.empty()) return a;
    if (!b.empty() && b[0] == '/') {
        // absolute-ish: if a is a drive root keep it, else replace
        if (a == "sdmc:/" || a == "sdmc:") return "sdmc:" + b;
        return b;
    }
    if (a.empty()) return b;
    if (a.back() == '/') return a + b;
    return a + "/" + b;
}
vector<string> pathComponents(const string& path) {
    vector<string> out;
    size_t i = 0;
    while (i < path.size()) {
        size_t j = path.find('/', i);
        if (j == string::npos) j = path.size();
        string c = path.substr(i, j-i);
        if (!c.empty() && c != "." && c != "sdmc:") {
            if (c == "..") { if (!out.empty()) out.pop_back(); }
            else out.push_back(c);
        }
        i = j + 1;
    }
    return out;
}
string extOf(const string& name) {
    size_t pos = name.find_last_of('.');
    if (pos == string::npos || pos == 0 || pos == name.size()-1) return "";
    // guard against dots in directory part
    size_t slash = name.find_last_of('/');
    if (slash != string::npos && pos < slash) return "";
    return toLower(name.substr(pos+1));
}
string formatSize(long long bytes) {
    char buf[32];
    if (bytes < 1024) { snprintf(buf, sizeof(buf), "%lld B", bytes); return buf; }
    const char* units[] = {"KB","MB","GB","TB"};
    double v = bytes; int u = -1;
    do { v /= 1024.0; u++; } while (v >= 1024.0 && u < 3);
    snprintf(buf, sizeof(buf), "%.1f %s", v, units[u]);
    return buf;
}
string formatDate(time_t t) {
    if (t <= 0) return "—";
    struct tm tmv; localtime_r(&t, &tmv);
    char buf[32]; strftime(buf, sizeof(buf), "%d %b %Y", &tmv); return buf;
}
string formatDateTime(time_t t) {
    if (t <= 0) return "—";
    struct tm tmv; localtime_r(&t, &tmv);
    char buf[48]; strftime(buf, sizeof(buf), "%d %b %Y, %H:%M", &tmv); return buf;
}
bool ensureDir(const string& path) {
    if (path.empty()) return false;
    // Build progressively; handle "sdmc:/a/b" and "/a/b"
    string cur;
    size_t i = 0;
    if (startsWith(path, "sdmc:")) { cur = "sdmc:"; i = 5; }
    else if (path[0] == '/') { cur = ""; }
    while (i < path.size()) {
        size_t j = path.find('/', i);
        if (j == string::npos) j = path.size();
        string comp = path.substr(i, j-i);
        if (!comp.empty()) {
            if (!cur.empty() && cur.back() != '/') cur += "/";
            if (cur.empty()) cur = "/";
            cur += comp;
            mkdir(cur.c_str(), 0777);
        }
        i = j + 1;
    }
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}
bool writeTextFile(const string& path, const string& data) {
    string dir = dirNameOf(path);
    if (!dir.empty()) ensureDir(dir);
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    size_t w = fwrite(data.data(), 1, data.size(), f);
    fclose(f);
    return w == data.size();
}
bool readTextFile(const string& path, string& out) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    char buf[8192]; size_t n;
    out.clear();
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
    fclose(f);
    return true;
}
bool fileExists(const string& path) { struct stat st; return stat(path.c_str(), &st) == 0; }
long long fileSizeOf(const string& path) {
    struct stat st; if (stat(path.c_str(), &st) != 0) return -1; return (long long)st.st_size;
}
string uniquePath(const string& path) {
    if (!fileExists(path)) return path;
    string dir = dirNameOf(path);
    string name = baseNameOf(path);
    string ext = extOf(name);
    string stem = ext.empty() ? name : name.substr(0, name.size() - ext.size() - 1);
    for (int i = 2; i < 10000; i++) {
        string cand = joinPath(dir, stem + " " + std::to_string(i) + (ext.empty() ? "" : "." + ext));
        if (!fileExists(cand)) return cand;
    }
    return path + " copy";
}
long long nowSeconds() { return (long long)time(nullptr); }
void bootLog(const char* msg) {
    static std::mutex bootLogMutex;
    std::lock_guard<std::mutex> lk(bootLogMutex);
    // Rotate once per process: drop the log if a previous version let it
    // grow past 1 MB (it appends forever otherwise).
    static bool sizeChecked = false;
    if (!sizeChecked) {
        sizeChecked = true;
        struct stat st;
        const char* logPath = "sdmc:/switch/FileExplorerPremium/boot.log";
        if (stat(logPath, &st) == 0 && st.st_size > 1024 * 1024) unlink(logPath);
    }
    mkdir("sdmc:/switch", 0777);
    mkdir("sdmc:/switch/FileExplorerPremium", 0777);
    FILE* f = fopen("sdmc:/switch/FileExplorerPremium/boot.log", "a");
    if (!f) return;
    fprintf(f, "%s\n", msg);
    fclose(f);
}

// ---------------- SHA-256 ----------------
static const uint32_t kK[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
};
#define ROD(x,n) (((x)>>(n))|((x)<<(32-(n))))
static void shaBlock(uint32_t h[8], const uint8_t* p) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
        w[i] = ((uint32_t)p[i*4]<<24)|((uint32_t)p[i*4+1]<<16)|((uint32_t)p[i*4+2]<<8)|p[i*4+3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ROD(w[i-15],7)^ROD(w[i-15],18)^(w[i-15]>>3);
        uint32_t s1 = ROD(w[i-2],17)^ROD(w[i-2],19)^(w[i-2]>>10);
        w[i] = w[i-16]+s0+w[i-7]+s1;
    }
    uint32_t a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],hh=h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = ROD(e,6)^ROD(e,11)^ROD(e,25);
        uint32_t ch = (e&f)^(~e&g);
        uint32_t t1 = hh+S1+ch+kK[i]+w[i];
        uint32_t S0 = ROD(a,2)^ROD(a,13)^ROD(a,22);
        uint32_t mj = S0+((a&b)^(a&c)^(b&c));
        hh=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+mj;
    }
    h[0]+=a;h[1]+=b;h[2]+=c;h[3]+=d;h[4]+=e;h[5]+=f;h[6]+=g;h[7]+=hh;
}
#undef ROD
void Sha256::init() {
    h[0]=0x6a09e667;h[1]=0xbb67ae85;h[2]=0x3c6ef372;h[3]=0xa54ff53a;
    h[4]=0x510e527f;h[5]=0x9b05688c;h[6]=0x1f83d9ab;h[7]=0x5be0cd19;
    len = 0; bufLen = 0;
}
void Sha256::update(const void* data, size_t n) {
    const uint8_t* p = (const uint8_t*)data;
    len += n;
    while (n) {
        size_t take = 64 - bufLen; if (take > n) take = n;
        memcpy(buf + bufLen, p, take); bufLen += take; p += take; n -= take;
        if (bufLen == 64) { shaBlock(h, buf); bufLen = 0; }
    }
}
void Sha256::finish(uint8_t out[32]) {
    uint64_t bits = len * 8;
    uint8_t pad = 0x80; update(&pad, 1); // careful: update() bumps len; use raw instead below
    // NOTE: the update above changed len accounting; recompute padding manually:
    // Simpler path: we already appended 0x80 via update (len now wrong by +1 temp).
    // Adjust: bits were precomputed, fine.
    uint8_t zero = 0;
    while (bufLen != 56) {
        // feed zero without len confusion: use update (len irrelevant now)
        size_t before = bufLen;
        update(&zero, 1);
        if (bufLen == before) break;
    }
    uint8_t lb[8];
    for (int i = 0; i < 8; i++) lb[i] = (uint8_t)(bits >> (56 - i*8));
    // append length bytes raw
    for (int i = 0; i < 8; i++) { buf[bufLen++] = lb[i]; if (bufLen == 64) { shaBlock(h, buf); bufLen = 0; } }
    for (int i = 0; i < 8; i++) { out[i*4]=(uint8_t)(h[i]>>24); out[i*4+1]=(uint8_t)(h[i]>>16); out[i*4+2]=(uint8_t)(h[i]>>8); out[i*4+3]=(uint8_t)h[i]; }
}
void sha256Of(const void* data, size_t n, uint8_t out[32]) {
    Sha256 s; s.init(); if (n) s.update(data, n); s.finish(out);
}
string hexEncode(const uint8_t* data, size_t n) {
    static const char* H = "0123456789abcdef";
    string s; s.reserve(n*2);
    for (size_t i = 0; i < n; i++) { s += H[data[i]>>4]; s += H[data[i]&15]; }
    return s;
}
bool hexDecode(const string& hex, vector<uint8_t>& out) {
    out.clear();
    if (hex.size() % 2) return false;
    auto val = [](char c) -> int {
        if (c>='0'&&c<='9') return c-'0';
        if (c>='a'&&c<='f') return c-'a'+10;
        if (c>='A'&&c<='F') return c-'A'+10;
        return -1;
    };
    for (size_t i = 0; i < hex.size(); i += 2) {
        int a = val(hex[i]), b = val(hex[i+1]);
        if (a < 0 || b < 0) return false;
        out.push_back((uint8_t)((a<<4)|b));
    }
    return true;
}
void xorKeystream(const uint8_t key[32], const uint8_t* in, size_t n, uint8_t* out) {
    uint8_t block[32]; size_t done = 0; uint32_t ctr = 0;
    while (done < n) {
        Sha256 s; s.init(); s.update(key, 32);
        uint8_t cb[4] = {(uint8_t)(ctr>>24),(uint8_t)(ctr>>16),(uint8_t)(ctr>>8),(uint8_t)ctr};
        s.update(cb, 4); s.finish(block);
        size_t take = (n - done < 32) ? (n - done) : 32;
        for (size_t i = 0; i < take; i++) out[done+i] = in[done+i] ^ block[i];
        done += take; ctr++;
    }
}

// ---------------- JSON ----------------
string jsonEscape(const string& s) {
    string o = "\"";
    for (unsigned char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            default:
                if (c < 0x20) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", c); o += b; }
                else o += (char)c;
        }
    }
    o += "\"";
    return o;
}
string jsonStringify(const Json& j) {
    switch (j.type) {
        case Json::Null: return "null";
        case Json::Bool: return j.b ? "true" : "false";
        case Json::Num: {
            if (j.n == (long long)j.n) return std::to_string((long long)j.n);
            char buf[32]; snprintf(buf, sizeof(buf), "%g", j.n); return buf;
        }
        case Json::Str: return jsonEscape(j.s);
        case Json::Arr: {
            string o = "[";
            for (size_t i = 0; i < j.arr.size(); i++) { if (i) o += ","; o += jsonStringify(j.arr[i]); }
            o += "]"; return o;
        }
        case Json::Obj: {
            string o = "{";
            for (size_t i = 0; i < j.obj.size(); i++) {
                if (i) o += ",";
                o += jsonEscape(j.obj[i].first); o += ":"; o += jsonStringify(j.obj[i].second);
            }
            o += "}"; return o;
        }
    }
    return "null";
}
struct JsonParser {
    const char* p; const char* end;
    void ws() { while (p < end && (*p==' '||*p=='\n'||*p=='\r'||*p=='\t')) p++; }
    Json value() {
        Json v; ws(); if (p >= end) return v;
        char c = *p;
        if (c == '{') {
            v.type = Json::Obj; p++;
            ws();
            if (p < end && *p == '}') { p++; return v; }
            while (p < end) {
                Json k = value();
                ws(); if (p < end && *p == ':') p++;
                Json val = value();
                v.obj.push_back({k.s, val});
                ws();
                if (p < end && *p == ',') { p++; continue; }
                if (p < end && *p == '}') { p++; }
                break;
            }
            return v;
        }
        if (c == '[') {
            v.type = Json::Arr; p++;
            ws();
            if (p < end && *p == ']') { p++; return v; }
            while (p < end) {
                v.arr.push_back(value());
                ws();
                if (p < end && *p == ',') { p++; continue; }
                if (p < end && *p == ']') { p++; }
                break;
            }
            return v;
        }
        if (c == '"') {
            v.type = Json::Str; p++;
            while (p < end && *p != '"') {
                if (*p == '\\' && p + 1 < end) {
                    p++;
                    char e = *p++;
                    switch (e) {
                        case 'n': v.s += '\n'; break;
                        case 'r': v.s += '\r'; break;
                        case 't': v.s += '\t'; break;
                        case 'b': v.s += '\b'; break;
                        case 'f': v.s += '\f'; break;
                        case '/': v.s += '/'; break;
                        case '\\': v.s += '\\'; break;
                        case '"': v.s += '"'; break;
                        case 'u': {
                            unsigned cp = 0;
                            for (int i = 0; i < 4 && p < end && isxdigit((unsigned char)*p); i++, p++)
                                cp = cp*16 + (isdigit((unsigned char)*p) ? *p-'0' : (tolower((unsigned char)*p)-'a'+10));
                            if (cp < 0x80) v.s += (char)cp;
                            else if (cp < 0x800) { v.s += (char)(0xC0|(cp>>6)); v.s += (char)(0x80|(cp&63)); }
                            else { v.s += (char)(0xE0|(cp>>12)); v.s += (char)(0x80|((cp>>6)&63)); v.s += (char)(0x80|(cp&63)); }
                            break;
                        }
                        default: v.s += e; break;
                    }
                } else v.s += *p++;
            }
            if (p < end) p++;
            return v;
        }
        if (!strncmp(p, "true", 4)) { v.type = Json::Bool; v.b = true; p += 4; return v; }
        if (!strncmp(p, "false", 5)) { v.type = Json::Bool; v.b = false; p += 5; return v; }
        if (!strncmp(p, "null", 4)) { p += 4; return v; }
        char* e2 = nullptr;
        double d = strtod(p, &e2);
        if (e2 != p) { v.type = Json::Num; v.n = d; p = e2; }
        return v;
    }
};
string jsonStringifyPretty(const Json& j, int indent) {
    std::string pad(indent * 2, ' ');
    std::string padIn((indent + 1) * 2, ' ');
    switch (j.type) {
        case Json::Null: return "null";
        case Json::Bool: return j.b ? "true" : "false";
        case Json::Num: {
            if (j.n == (long long)j.n) return std::to_string((long long)j.n);
            char buf[32]; snprintf(buf, sizeof(buf), "%g", j.n); return buf;
        }
        case Json::Str: return jsonEscape(j.s);
        case Json::Arr: {
            if (j.arr.empty()) return "[]";
            std::string o = "[\n";
            for (size_t i = 0; i < j.arr.size(); i++) {
                o += padIn + jsonStringifyPretty(j.arr[i], indent + 1);
                if (i + 1 < j.arr.size()) o += ",";
                o += "\n";
            }
            o += pad + "]";
            return o;
        }
        case Json::Obj: {
            if (j.obj.empty()) return "{}";
            std::string o = "{\n";
            for (size_t i = 0; i < j.obj.size(); i++) {
                o += padIn + jsonEscape(j.obj[i].first) + ": " + jsonStringifyPretty(j.obj[i].second, indent + 1);
                if (i + 1 < j.obj.size()) o += ",";
                o += "\n";
            }
            o += pad + "}";
            return o;
        }
    }
    return "null";
}
Json jsonParse(const string& text) {
    JsonParser jp{text.data(), text.data() + text.size()};
    return jp.value();
}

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

// ---------------- Store ----------------
void Store::init(const string& baseDir) {
    baseDir_ = baseDir;
    ensureDir(baseDir_);
    ensureDir(trashDir());
    ensureDir(cacheDir());
}
static Json strArr(const vector<string>& v) {
    Json j; j.type = Json::Arr;
    for (auto& s : v) { Json e; e.type = Json::Str; e.s = s; j.arr.push_back(e); }
    return j;
}
void Store::deriveKey(uint8_t out[32]) const {
    Sha256 s; s.init();
    string keySeed = sessionSalt() + "::fep-key-v1";
    s.update(keySeed.data(), keySeed.size());
    s.finish(out);
}
string Store::encryptPass(const string& plain) const {
    if (plain.empty()) return "";
    uint8_t key[32]; deriveKey(key);
    vector<uint8_t> buf(plain.begin(), plain.end()), enc(plain.size());
    xorKeystream(key, buf.data(), buf.size(), enc.data());
    return hexEncode(enc.data(), enc.size());
}
string Store::decryptPass(const FtpConn& c) const {
    if (c.passEnc.empty()) return "";
    if (!unlocked) return "";
    vector<uint8_t> enc;
    if (!hexDecode(c.passEnc, enc) || enc.empty()) return "";
    uint8_t key[32]; deriveKey(key);
    vector<uint8_t> dec(enc.size());
    xorKeystream(key, enc.data(), enc.size(), dec.data());
    return string((const char*)dec.data(), dec.size());
}
bool Store::tryUnlock(const string& pin) {
    if (!hasPin()) { unlocked = true; pinCache.clear(); return true; }
    vector<uint8_t> salt;
    if (!hexDecode(settings.pinSaltHex, salt)) return false;
    Sha256 s; s.init();
    s.update(salt.data(), salt.size());
    s.update(pin.data(), pin.size());
    uint8_t h[32]; s.finish(h);
    if (hexEncode(h, 32) == settings.pinHashHex) {
        unlocked = true; pinCache = pin; return true;
    }
    return false;
}
bool Store::setPin(const string& pin) {
    // decrypt everything with the current key first
    vector<string> plains;
    for (auto& c : settings.conns) plains.push_back(decryptPass(c));
    if (pin.empty()) {
        settings.pinSaltHex.clear(); settings.pinHashHex.clear();
        pinCache.clear(); unlocked = true;
    } else {
        uint8_t raw[16];
        Sha256 s; s.init(); string seed = "fep-salt-" + std::to_string(nowSeconds()) + "-" + pin;
        s.update(seed.data(), seed.size()); s.finish(raw);
        vector<uint8_t> salt(raw, raw+16);
        settings.pinSaltHex = hexEncode(salt.data(), salt.size());
        Sha256 h; h.init(); h.update(salt.data(), salt.size()); h.update(pin.data(), pin.size());
        uint8_t hh[32]; h.finish(hh);
        settings.pinHashHex = hexEncode(hh, 32);
        pinCache = pin; unlocked = true;
    }
    for (size_t i = 0; i < settings.conns.size(); i++)
        if (!plains[i].empty()) settings.conns[i].passEnc = encryptPass(plains[i]);
    return true;
}
FtpConn* Store::findConn(int id) {
    for (auto& c : settings.conns) if (c.id == id) return &c;
    return nullptr;
}
const FtpConn* Store::findConn(int id) const {
    for (auto& c : settings.conns) if (c.id == id) return &c;
    return nullptr;
}
int Store::nextConnId() {
    int m = 0;
    for (auto& c : settings.conns) m = std::max(m, c.id);
    return m + 1;
}
void Store::addFavorite(const Loc& l) {
    string e = locEncode(l);
    if (std::find(settings.favorites.begin(), settings.favorites.end(), e) == settings.favorites.end())
        settings.favorites.push_back(e);
}
void Store::removeFavorite(const Loc& l) {
    string e = locEncode(l);
    auto& v = settings.favorites;
    v.erase(std::remove(v.begin(), v.end(), e), v.end());
}
void Store::addRecent(const Loc& l) {
    string e = locEncode(l);
    auto& v = settings.recents;
    v.erase(std::remove(v.begin(), v.end(), e), v.end());
    v.insert(v.begin(), e);
    if (v.size() > 60) v.resize(60);
}
void Store::load() {
    string text;
    if (!readTextFile(baseDir_ + "settings.json", text)) return;
    Json j = jsonParse(text);
    if (j.type != Json::Obj) return;
    Settings& s = settings;
    auto getI = [&](const char* k, int def) { auto* v = j.find(k); return v ? (int)v->asInt(def) : def; };
    auto getB = [&](const char* k, bool def) { auto* v = j.find(k); return v ? v->asBool(def) : def; };
    auto getS = [&](const char* k) { auto* v = j.find(k); return v ? v->asStr() : string(); };
    s.themeMode = getI("themeMode", 0);
    s.accent = getI("accent", 0);
    s.textScale = getI("textScale", 1);
    s.reduceMotion = getB("reduceMotion", false);
    s.showHidden = getB("showHidden", false);
    s.showNroTitles = getB("showNroTitles", false);
    s.showGridSize = getB("showGridSize", true);
    s.openDoubleTap = getB("openDoubleTap", true);
    s.language = getI("language", 0);
    s.splitCount = getI("splitCount", 1);
    s.pinSaltHex = getS("pinSaltHex");
    s.pinHashHex = getS("pinHashHex");
    s.divider1 = (float)(j.find("divider1") ? j.find("divider1")->n : 0.5);
    s.divider2 = (float)(j.find("divider2") ? j.find("divider2")->n : 0.5);
    if (auto* v = j.find("favorites")) for (auto& e : v->arr) s.favorites.push_back(e.asStr());
    if (auto* v = j.find("recents")) for (auto& e : v->arr) s.recents.push_back(e.asStr());
    if (auto* v = j.find("conns")) {
        for (auto& ec : v->arr) {
            FtpConn c;
            c.id = (int)ec.find("id")->asInt(0);
            c.title = ec.find("title")->asStr();
            c.host = ec.find("host")->asStr();
            c.user = ec.find("user")->asStr();
            c.passEnc = ec.find("passEnc")->asStr();
            c.port = (int)ec.find("port")->asInt(c.port);
            c.ftps = ec.find("ftps")->asBool(false);
            c.ftpsImplicit = ec.find("ftpsImplicit")->asBool(false);
            c.passive = ec.find("passive")->asBool(true);
            c.verify = ec.find("verify")->asBool(true);
            c.startPath = ec.find("startPath")->asStr("/");
            if (c.startPath.empty()) c.startPath = "/";
            { auto* kv = ec.find("kind"); c.kind = kv ? (int)kv->asInt(0) : 0; }
            s.conns.push_back(c);
        }
    }
    if (auto* v = j.find("panes")) {
        for (auto& ep : v->arr) {
            Settings::PaneState ps;
            ps.loc = ep.find("loc") ? ep.find("loc")->asStr() : string("L:sdmc:/");
            ps.view = ep.find("view") ? (int)ep.find("view")->asInt(0) : 0;
            ps.sort = ep.find("sort") ? (int)ep.find("sort")->asInt(0) : 0;
            s.panes.push_back(ps);
        }
    }
}
void Store::save() {
    Settings& s = settings;
    Json j; j.type = Json::Obj;
    auto putI = [&](const char* k, long long v) { Json e; e.type = Json::Num; e.n = (double)v; j.obj.push_back({k, e}); };
    auto putB = [&](const char* k, bool v) { Json e; e.type = Json::Bool; e.b = v; j.obj.push_back({k, e}); };
    auto putS = [&](const char* k, const string& v) { Json e; e.type = Json::Str; e.s = v; j.obj.push_back({k, e}); };
    auto putF = [&](const char* k, double v) { Json e; e.type = Json::Num; e.n = v; j.obj.push_back({k, e}); };
    putI("themeMode", s.themeMode); putI("accent", s.accent); putI("textScale", s.textScale);
    putB("reduceMotion", s.reduceMotion); putB("showHidden", s.showHidden); putB("showNroTitles", s.showNroTitles); putB("showGridSize", s.showGridSize); putB("openDoubleTap", s.openDoubleTap); putI("language", s.language); putI("splitCount", s.splitCount);
    putS("pinSaltHex", s.pinSaltHex); putS("pinHashHex", s.pinHashHex);
    putF("divider1", s.divider1); putF("divider2", s.divider2);
    j.obj.push_back({"favorites", strArr(s.favorites)});
    j.obj.push_back({"recents", strArr(s.recents)});
    Json conns; conns.type = Json::Arr;
    for (auto& c : s.conns) {
        Json e; e.type = Json::Obj;
        auto pI = [&](const char* k, long long v) { Json x; x.type = Json::Num; x.n = (double)v; e.obj.push_back({k, x}); };
        auto pB = [&](const char* k, bool v) { Json x; x.type = Json::Bool; x.b = v; e.obj.push_back({k, x}); };
        auto pS = [&](const char* k, const string& v) { Json x; x.type = Json::Str; x.s = v; e.obj.push_back({k, x}); };
        pI("id", c.id); pS("title", c.title); pS("host", c.host); pS("user", c.user);
        pS("passEnc", c.passEnc); pI("port", c.port);
        pB("ftps", c.ftps); pB("ftpsImplicit", c.ftpsImplicit); pB("passive", c.passive); pB("verify", c.verify);
        pS("startPath", c.startPath); pI("kind", c.kind);
        conns.arr.push_back(e);
    }
    j.obj.push_back({"conns", conns});
    Json panes; panes.type = Json::Arr;
    for (auto& p : s.panes) {
        Json e; e.type = Json::Obj;
        Json a; a.type = Json::Str; a.s = p.loc; e.obj.push_back({"loc", a});
        Json b; b.type = Json::Num; b.n = p.view; e.obj.push_back({"view", b});
        Json c; c.type = Json::Num; c.n = p.sort; e.obj.push_back({"sort", c});
        panes.arr.push_back(e);
    }
    j.obj.push_back({"panes", panes});
    writeTextFile(baseDir_ + "settings.json", jsonStringify(j));
}

} // namespace fx
