#include "ftp_client.h"
#include "ftp_session.h"
#include "i18n.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <netdb.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <poll.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <map>
#include <mutex>
#include <minizip/unzip.h>
#ifdef __SWITCH__
#include <switch.h>
// Defined in main.cpp (libnx reads it at exit; 0 = hand over to hbloader).
extern "C" u32 __nx_applet_exit_mode;
#endif

namespace fx::platform::connections {


// Parse one LIST line (unix or windows). Returns false if unparseable.
static bool parseListLine(const string& line, bool& isDir, long long& size, long long& mtime, string& name) {
    // Windows: MM-DD-YY  hh:mmAM  <DIR>  name   |   MM-DD-YY hh:mmAM size name
    if (line.size() > 8 && isdigit((unsigned char)line[0]) && isdigit((unsigned char)line[1]) &&
        line[2] == '-' && isdigit((unsigned char)line[3]) && isdigit((unsigned char)line[4]) && line[5] == '-') {
        int mon = atoi(line.substr(0,2).c_str());
        int day = atoi(line.substr(3,2).c_str());
        int yy = atoi(line.substr(6,2).c_str());
        // tokenise rest
        vector<string> toks; string cur;
        for (size_t i = 8; i <= line.size(); i++) {
            if (i == line.size() || line[i] == ' ' || line[i] == '\t') {
                if (!cur.empty()) { toks.push_back(cur); cur.clear(); }
            } else cur += line[i];
        }
        if (toks.size() < 3) return false;
        // toks: [time, markerOrSize, name...]
        isDir = (toks[1] == "<DIR>");
        size = isDir ? 0 : atoll(toks[1].c_str());
        name.clear();
        for (size_t i = 2; i < toks.size(); i++) { if (i > 2) name += " "; name += toks[i]; }
        // time: parse hh:mmAM
        int hh = 0, mm = 0;
        if (sscanf(toks[0].c_str(), "%d:%d", &hh, &mm) == 2) {
            bool pm = toks[0].find("PM") != string::npos || toks[0].find("pm") != string::npos;
            if (pm && hh < 12) hh += 12;
            if (!pm && hh == 12) hh = 0;
        }
        struct tm tmv{}; tmv.tm_year = (yy < 70 ? 2000+yy : 1900+yy) - 1900;
        tmv.tm_mon = mon - 1; tmv.tm_mday = day; tmv.tm_hour = hh; tmv.tm_min = mm; tmv.tm_isdst = -1;
        mtime = (long long)mktime(&tmv);
        return !name.empty();
    }
    // Unix: perms links owner group size Mon DD YYYY-or-HH:MM name
    vector<string> toks; string cur; size_t namePos = string::npos;
    for (size_t i = 0; i <= line.size(); i++) {
        if (i == line.size() || line[i] == ' ' || line[i] == '\t') {
            if (!cur.empty() && toks.size() < 8) toks.push_back(cur);
            cur.clear();
            if (toks.size() == 8) { namePos = i; break; }
        } else cur += line[i];
    }
    if (toks.size() != 8) return false;
    char pc = toks[0][0];
    if (pc != 'd' && pc != '-' && pc != 'l') return false;
    isDir = (pc == 'd');
    size = atoll(toks[4].c_str());
    name = line.substr(namePos);
    while (!name.empty() && (name[0] == ' ' || name[0] == '\t')) name.erase(name.begin());
    if (pc == 'l') {
        size_t arrow = name.find(" -> ");
        if (arrow != string::npos) name = name.substr(0, arrow);
        isDir = false;
    }
    static const char* months[] = {"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
    int mon = 0;
    for (int i = 0; i < 12; i++) if (toks[5] == months[i]) mon = i + 1;
    int day = atoi(toks[6].c_str());
    int year = 0, hh = 0, mm = 0;
    if (toks[7].find(':') != string::npos) {
        sscanf(toks[7].c_str(), "%d:%d", &hh, &mm);
        time_t now = time(nullptr); struct tm ntm; localtime_r(&now, &ntm);
        year = ntm.tm_year + 1900;
        struct tm tmv{}; tmv.tm_year = year - 1900; tmv.tm_mon = mon - 1; tmv.tm_mday = day;
        tmv.tm_hour = hh; tmv.tm_min = mm; tmv.tm_isdst = -1;
        mtime = (long long)mktime(&tmv);
        if (mtime > (long long)now + 86400) { tmv.tm_year--; mtime = (long long)mktime(&tmv); }
    } else {
        year = atoi(toks[7].c_str());
        struct tm tmv{}; tmv.tm_year = year - 1900; tmv.tm_mon = mon - 1; tmv.tm_mday = day; tmv.tm_isdst = -1;
        mtime = (long long)mktime(&tmv);
    }
    return !name.empty() && name != "." && name != "..";
}

bool ftpList(const FtpConn& conn, const string& pass, const string& remotePath,
             vector<Entry>& out, string& err) {
    out.clear();
    FtpCtl c;
    if (!ftpLogin(conn, pass, c, err, nullptr)) return false;
    int dfd = -1, lfd = -1;
    string mem;
    bool ok = false;
    bootLog("ftp: LIST begin");
    if (beginData(c, conn, dfd, lfd, err, nullptr) &&
        sendAllFd(c.fd, "LIST " + (remotePath.empty() ? string("/") : remotePath) + "\r\n", err) &&
        (lfd < 0 || acceptData(lfd, dfd, nullptr, err)) &&
        recvDataAll(dfd, &mem, nullptr, nullptr, -1, err)) {
        close(dfd);
        dfd = -1;
        int code = 0;
        string reply;
        if (readFinalReply(c, code, reply, nullptr, err) && (code == 226 || code == 250)) ok = true;
        else if (err.empty()) err = firstLineOf(reply);
    }
    if (dfd >= 0) close(dfd);
    if (lfd >= 0) close(lfd);
    ftpQuit(c);
    if (!ok) return false;
    size_t pos = 0;
    while (pos < mem.size()) {
        size_t nl = mem.find('\n', pos);
        string line = mem.substr(pos, (nl == string::npos ? mem.size() : nl) - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) {
            bool isDir; long long size, mtime; string name;
            if (parseListLine(line, isDir, size, mtime, name)) {
                Entry e; e.name = name; e.dir = isDir; e.size = size; e.mtime = mtime;
                e.path = joinPath(remotePath == "" ? "/" : remotePath, name);
                e.kind = kindForName(name, isDir);
                out.push_back(e);
            }
        }
        if (nl == string::npos) break;
        pos = nl + 1;
    }
    return true;
}
bool ftpTest(const FtpConn& conn, const string& pass, string& err) {
    vector<Entry> tmp;
    return ftpList(conn, pass, conn.startPath.empty() ? "/" : conn.startPath, tmp, err);
}
static bool ftpQuote(const FtpConn& conn, const string& pass, const vector<string>& cmds, string& err) {
    FtpCtl c;
    if (!ftpLogin(conn, pass, c, err, nullptr)) return false;
    bool ok = true;
    for (auto& cmd : cmds) {
        int code = 0;
        string reply;
        if (!sendCmd(c, cmd, code, reply, nullptr, err) || code < 200 || code >= 400) {
            if (err.empty()) err = firstLineOf(reply);
            ok = false;
            break;
        }
    }
    ftpQuit(c);
    return ok;
}
// Like ftpQuote, but a 550 reply (already gone) counts as success:
// deletion is idempotent, so stale listings/races must not fail a delete
// whose goal (item gone) is already reached. Mirrors local ENOENT-ok.
static bool ftpQuoteAllowNotFound(const FtpConn& conn, const string& pass, const vector<string>& cmds, string& err) {
    FtpCtl c;
    if (!ftpLogin(conn, pass, c, err, nullptr)) return false;
    bool ok = true;
    for (auto& cmd : cmds) {
        int code = 0;
        string reply;
        if (!sendCmd(c, cmd, code, reply, nullptr, err)) { ok = false; break; }
        if (code == 550) { err.clear(); continue; }
        if (code < 200 || code >= 400) {
            if (err.empty()) err = firstLineOf(reply);
            ok = false;
            break;
        }
    }
    ftpQuit(c);
    return ok;
}
bool ftpMkdir(const FtpConn& conn, const string& pass, const string& remotePath, string& err) {
    return ftpQuote(conn, pass, {"MKD " + remotePath}, err);
}
bool ftpRename(const FtpConn& conn, const string& pass, const string& from, const string& to, string& err) {
    return ftpQuote(conn, pass, {"RNFR " + from, "RNTO " + to}, err);
}
bool ftpDeleteRecursive(const FtpConn& conn, const string& pass, const Entry& entry, string& err) {
    if (entry.dir) {
        vector<Entry> children;
        string e2;
        if (ftpList(conn, pass, entry.path, children, e2)) {
            for (auto& ch : children)
                if (!ftpDeleteRecursive(conn, pass, ch, err)) return false;
        }
        // LIST failed may simply mean the folder is already gone; the RMD
        // attempt surfaces real errors (login/transport) while 550 = done.
        return ftpQuoteAllowNotFound(conn, pass, {"RMD " + entry.path}, err);
    }
    return ftpQuoteAllowNotFound(conn, pass, {"DELE " + entry.path}, err);
}
bool ftpDownload(const FtpConn& conn, const string& pass, const string& remotePath,
                 const string& localPath, string& err, Progress* prog) {
    FtpCtl c;
    if (!ftpLogin(conn, pass, c, err, prog)) return false;
    string dir = dirNameOf(localPath);
    if (!dir.empty()) ensureDir(dir);
    FILE* f = fopen(localPath.c_str(), "wb");
    if (!f) { err = tr("Cannot create local file."); ftpQuit(c); return false; }
    long long total = -1;
    {
        int code = 0; string reply;
        if (sendCmd(c, "SIZE " + remotePath, code, reply, prog, err) && code == 213) {
            long long v = strtoll(reply.c_str() + 4, nullptr, 10);
            if (v > 0) total = v;
        }
        err.clear();
    }
    int dfd = -1, lfd = -1;
    bool ok = beginData(c, conn, dfd, lfd, err, prog) &&
              sendAllFd(c.fd, "RETR " + remotePath + "\r\n", err) &&
              (lfd < 0 || acceptData(lfd, dfd, prog, err)) &&
              recvDataAll(dfd, nullptr, f, prog, total, err);
    if (dfd >= 0) close(dfd);
    if (lfd >= 0) close(lfd);
    fclose(f);
    if (ok) {
        int code = 0; string reply;
        if (!readFinalReply(c, code, reply, prog, err) || (code != 226 && code != 250)) {
            if (err.empty()) err = firstLineOf(reply);
            ok = false;
        }
    }
    ftpQuit(c);
    return ok;
}
bool ftpUpload(const FtpConn& conn, const string& pass, const string& localPath,
               const string& remotePath, string& err, Progress* prog) {
    FtpCtl c;
    if (!ftpLogin(conn, pass, c, err, prog)) return false;
    FILE* f = fopen(localPath.c_str(), "rb");
    if (!f) { err = tr("Cannot read local file."); ftpQuit(c); return false; }
    long long sz = fileSizeOf(localPath);
    int dfd = -1, lfd = -1;
    bool ok = beginData(c, conn, dfd, lfd, err, prog) &&
              sendAllFd(c.fd, "STOR " + remotePath + "\r\n", err) &&
              (lfd < 0 || acceptData(lfd, dfd, prog, err)) &&
              sendDataFile(dfd, f, sz, prog, err);
    if (dfd >= 0) close(dfd);
    if (lfd >= 0) close(lfd);
    fclose(f);
    if (ok) {
        int code = 0; string reply;
        if (!readFinalReply(c, code, reply, prog, err) || (code != 226 && code != 250)) {
            if (err.empty()) err = firstLineOf(reply);
            ok = false;
        }
    }
    ftpQuit(c);
    return ok;
}

} // namespace fx::platform::connections
