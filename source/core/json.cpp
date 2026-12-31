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

} // namespace fx
