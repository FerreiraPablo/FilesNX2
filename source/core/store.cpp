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
    s.textScale = getI("textScale", 3);
    s.reduceMotion = getB("reduceMotion", false);
    s.showHidden = getB("showHidden", false);
    s.showNroTitles = getB("showNroTitles", false);
    s.showGridSize = getB("showGridSize", true);
    s.openDoubleTap = getB("openDoubleTap", true);
    s.selectLongPressOnly = getB("selectLongPressOnly", false);
    s.skipTrash = getB("skipTrash", false);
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
    putB("reduceMotion", s.reduceMotion); putB("showHidden", s.showHidden); putB("showNroTitles", s.showNroTitles); putB("showGridSize", s.showGridSize); putB("openDoubleTap", s.openDoubleTap); putB("selectLongPressOnly", s.selectLongPressOnly); putB("skipTrash", s.skipTrash); putI("language", s.language); putI("splitCount", s.splitCount);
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
