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

} // namespace fx
