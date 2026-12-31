#include "ftp_client.h"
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

// One-time network init. Runs before main() from userAppInit (the pattern
// libounce/ftpd-style S2 apps use: services up before any app thread exists),
// with an explicit SocketInitConfig (BsdServiceType_User, 3 sessions,
// generous buffers). No logging inside the init itself: the log file is not
// usable yet during userAppInit; results are recorded and traced later by
// ensureNetworkInit() once main is running. DNS (getaddrinfo) still happens
// separately on the main thread — see resolveHostIp.
static Result g_nifmRc = 0, g_sockRc = 0;
static bool g_netInitDone = false;
static bool g_netExited = false;
static bool g_netLogged = false;
static void networkInitOnce() {
    static std::once_flag once;
    std::call_once(once, []() {
#ifdef __SWITCH__
        g_nifmRc = nifmInitialize(NifmServiceType_User);
        SocketInitConfig cfg{};
        cfg.tcp_tx_buf_size = 1 * 1024 * 1024;
        cfg.tcp_rx_buf_size = 1 * 1024 * 1024;
        cfg.tcp_tx_buf_max_size = 4 * 1024 * 1024;
        cfg.tcp_rx_buf_max_size = 4 * 1024 * 1024;
        cfg.udp_tx_buf_size = 0x2400;
        cfg.udp_rx_buf_size = 0xA500;
        cfg.sb_efficiency = 8;
        cfg.num_bsd_sessions = 3;
        cfg.bsd_service_type = BsdServiceType_User;
        g_sockRc = socketInitialize(&cfg);
#endif
        g_netInitDone = true;
    });
}

namespace fx::platform::connections {
void networkPreInit() { networkInitOnce(); }
void ensureNetworkInit() {
    networkInitOnce();
    if (!g_netLogged) {
        g_netLogged = true;
        char buf[96];
        snprintf(buf, sizeof(buf), "net: nifmInitialize rc=0x%X socketInitialize rc=0x%X",
                 (unsigned)g_nifmRc, (unsigned)g_sockRc);
        bootLog(buf);
    }
}
void ensureNetworkExit() {
#ifdef __SWITCH__
    if (!g_netInitDone || g_netExited) return;
    g_netExited = true;
    socketExit();
    nifmExit();
#endif
}
// ================= FTP (raw sockets) =================
// libcurl is unusable for FTP on S2: its threaded resolver and connect path
// crash the process (boot.log: "timeout on name lookup is not supported",
// then death inside curl_easy_perform / connect). This is a small BSD-socket
// FTP client instead (non-blocking connect + poll slices, the pattern
// Chiral-FTP uses on S2). FTPS is not available in this build.

// Connect completion is waited on with poll(POLLOUT) (see tcpConnectNb);
// control/data reads slice on a 250ms SO_RCVTIMEO. sleepMs backs the
// active-mode accept loop only.
static void sleepMs(int ms) {
#ifdef __SWITCH__
    // Busy-wait on the system tick (short slices only).
    u64 start = svcGetSystemTick();
    u64 ticks = (u64)ms * (armGetSystemTickFreq() / 1000ULL);
    while (svcGetSystemTick() - start < ticks) {
    }
#else
    usleep(ms * 1000);
#endif
}

static bool tcpConnectNb(const string& ip, int port, int timeoutMs, Progress* prog, int& fdOut, string& err) {
    fdOut = -1;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) { err = string("socket() failed: ") + strerror(errno); return false; }
    sockaddr_in sa{};
#ifdef __SWITCH__
    sa.sin_len = sizeof(sa);
#endif
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, ip.c_str(), &sa.sin_addr) != 1) { err = trf("Bad address: %s", ip.c_str()); close(fd); return false; }
    int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    int crc = connect(fd, (sockaddr*)&sa, sizeof(sa));
    if (crc != 0) {
        // Completion via poll(POLLOUT) + SO_ERROR (the Chiral-FTP pattern).
        // getpeername never reports success on this stack even once the
        // handshake completes, which made every connect time out.
        int waited = 0;
        for (;;) {
            if (prog && prog->cancelled()) { err = tr("Cancelled."); close(fd); return false; }
            pollfd pfd{fd, POLLOUT, 0};
            int n = poll(&pfd, 1, 50);
            waited += 50;
            if (n > 0) {
                int soerr = 0;
                socklen_t elen = sizeof(soerr);
                int gsRc = getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &elen);
                if (gsRc == 0 && soerr != 0) {
                    err = string("connect failed: ") + strerror(soerr);
                    close(fd);
                    return false;
                }
                if (gsRc == 0) break; // connected
                if (pfd.revents & POLLERR) {
                    err = "connect failed";
                    close(fd);
                    return false;
                }
            } else if (n < 0 && errno != EINTR) {
                err = string("connect failed: ") + strerror(errno);
                close(fd);
                return false;
            }
            if (waited >= timeoutMs) { err = tr("Connection timed out."); close(fd); return false; }
        }
    }
    fcntl(fd, F_SETFL, flags);
    timeval tvRecv{0, 250000}; // 250ms: recv loops slice on this for cancel checks
    timeval tvSend{30, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tvRecv, sizeof(tvRecv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tvSend, sizeof(tvSend));
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    fdOut = fd;
    return true;
}

struct FtpCtl {
    int fd = -1;
    string buf;
    string peerIp;
};

static void closeCtl(FtpCtl& c) {
    if (c.fd >= 0) { close(c.fd); c.fd = -1; }
}

static bool ctlFill(FtpCtl& c, Progress* prog, string& err) {
    int waited = 0;
    while (waited < 30000) {
        if (prog && prog->cancelled()) { err = tr("Cancelled."); return false; }
        char tmp[4096];
        ssize_t r = recv(c.fd, tmp, sizeof(tmp), 0);
        if (r > 0) { c.buf.append(tmp, (size_t)r); return true; }
        if (r == 0) { err = tr("Server closed the connection."); return false; }
        int e = errno;
        if (e == EINTR) continue;
        if (e == EAGAIN || e == EWOULDBLOCK) { waited += 250; continue; }
        err = string("recv failed: ") + strerror(e);
        return false;
    }
    err = tr("Timed out waiting for server.");
    return false;
}

static bool ctlLine(FtpCtl& c, string& line, Progress* prog, string& err) {
    for (;;) {
        size_t nl = c.buf.find('\n');
        if (nl != string::npos) {
            line = c.buf.substr(0, nl);
            c.buf.erase(0, nl + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            return true;
        }
        if (!ctlFill(c, prog, err)) return false;
    }
}

static bool sendAllFd(int fd, const string& data, string& err) {
    size_t off = 0;
    while (off < data.size()) {
        ssize_t n = send(fd, data.data() + off, data.size() - off, 0);
        if (n > 0) { off += (size_t)n; continue; }
        if (n < 0 && errno == EINTR) continue;
        err = string("send failed: ") + strerror(errno);
        return false;
    }
    return true;
}

static int replyCodeOf(const string& line) {
    if (line.size() < 3 || !isdigit((unsigned char)line[0]) || !isdigit((unsigned char)line[1]) || !isdigit((unsigned char)line[2])) return 0;
    return atoi(line.substr(0, 3).c_str());
}

static bool readReply(FtpCtl& c, int& code, string& reply, Progress* prog, string& err) {
    string line;
    if (!ctlLine(c, line, prog, err)) return false;
    reply = line;
    code = replyCodeOf(line);
    if (line.size() > 3 && line[3] == '-') {
        for (;;) {
            string l2;
            if (!ctlLine(c, l2, prog, err)) return false;
            reply += "\n" + l2;
            int c2 = replyCodeOf(l2);
            if (c2 == code && (l2.size() == 3 || l2[3] == ' ')) break;
        }
    }
    return true;
}

// Read replies until a final (>=200) one, skipping 1xx preliminaries.
static bool readFinalReply(FtpCtl& c, int& code, string& reply, Progress* prog, string& err) {
    for (;;) {
        if (!readReply(c, code, reply, prog, err)) return false;
        if (code >= 200 || code == 0) return true;
    }
}

static bool sendCmd(FtpCtl& c, const string& cmd, int& code, string& reply, Progress* prog, string& err) {
    if (!sendAllFd(c.fd, cmd + "\r\n", err)) return false;
    return readReply(c, code, reply, prog, err);
}

static string firstLineOf(const string& s) {
    size_t p = s.find('\n');
    return p == string::npos ? s : s.substr(0, p);
}

static bool ftpLogin(const FtpConn& conn, const string& pass, FtpCtl& c, string& err, Progress* prog) {
    if (conn.ftps) { err = tr("FTPS is not available in this build."); return false; }
    networkInitOnce();
    std::string ip = conn.resolvedIp.empty() ? resolveHostIp(conn.host) : conn.resolvedIp;
    if (ip.empty()) { err = trf("Could not resolve host: %s", conn.host.c_str()); return false; }
    c.peerIp = ip;
    if (!tcpConnectNb(ip, conn.port, 15000, prog, c.fd, err)) return false;
    int code = 0;
    string reply;
    if (!readReply(c, code, reply, prog, err)) { closeCtl(c); return false; }
    { char b[64]; snprintf(b, sizeof(b), "ftp: greeting code=%d", code); bootLog(b); }
    if (code != 220) { err = trf("Server greeting failed (%d)", code); closeCtl(c); return false; }
    if (!sendCmd(c, "USER " + conn.user, code, reply, prog, err)) { closeCtl(c); return false; }
    if (code == 331) {
        if (!sendCmd(c, "PASS " + pass, code, reply, prog, err)) { closeCtl(c); return false; }
    }
    { char b[64]; snprintf(b, sizeof(b), "ftp: login code=%d", code); bootLog(b); }
    if (code != 230) {
        err = trf("Login failed (%d) %s", code, firstLineOf(reply).c_str());
        closeCtl(c);
        return false;
    }
    int tcode = 0;
    string treply;
    sendCmd(c, "TYPE I", tcode, treply, prog, err); // non-fatal if refused
    err.clear();
    return true;
}

static void ftpQuit(FtpCtl& c) {
    if (c.fd >= 0) {
        string e;
        sendAllFd(c.fd, "QUIT\r\n", e);
        closeCtl(c);
    }
}

// Prepare a data channel. Passive: dataFd connected before the transfer
// command. Active: listenFd listening, accept after the command (PORT sent).
static bool beginData(FtpCtl& c, const FtpConn& conn, int& dataFd, int& listenFd, string& err, Progress* prog) {
    dataFd = -1;
    listenFd = -1;
    int code = 0;
    string reply;
    if (conn.passive) {
        int port = 0;
        string ip = c.peerIp;
        bool got = false;
        if (sendCmd(c, "EPSV", code, reply, prog, err) && code == 229) {
            size_t o = reply.find('('), cl = reply.find(')', o);
            if (o != string::npos && cl != string::npos && cl > o + 4) {
                char d = reply[o + 1];
                string inside = reply.substr(o + 1, cl - o - 1);
                vector<string> toks;
                size_t p0 = 0;
                for (;;) {
                    size_t q = inside.find(d, p0);
                    if (q == string::npos) { toks.push_back(inside.substr(p0)); break; }
                    toks.push_back(inside.substr(p0, q - p0));
                    p0 = q + 1;
                }
                if (toks.size() >= 5 && !toks[3].empty()) { port = atoi(toks[3].c_str()); got = port > 0; }
            }
        }
        if (!got) {
            if (!sendCmd(c, "PASV", code, reply, prog, err)) return false;
            if (code != 227) { err = trf("Passive mode refused (%d)", code); return false; }
            int h1, h2, h3, h4, p1, p2;
            size_t o = reply.find('(');
            if (o == string::npos || sscanf(reply.c_str() + o + 1, "%d,%d,%d,%d,%d,%d", &h1, &h2, &h3, &h4, &p1, &p2) != 6) {
                err = tr("Bad PASV reply.");
                return false;
            }
            ip = std::to_string(h1) + "." + std::to_string(h2) + "." + std::to_string(h3) + "." + std::to_string(h4);
            port = p1 * 256 + p2;
        }
        if (!tcpConnectNb(ip, port, 15000, prog, dataFd, err)) {
            if (ip != c.peerIp) return tcpConnectNb(c.peerIp, port, 15000, prog, dataFd, err);
            return false;
        }
        bootLog("ftp: data connected (passive)");
        return true;
    }
    // Active mode
    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    if (lfd < 0) { err = string("socket() failed: ") + strerror(errno); return false; }
    sockaddr_in la{};
#ifdef __SWITCH__
    la.sin_len = sizeof(la);
#endif
    la.sin_family = AF_INET;
    la.sin_addr.s_addr = htonl(INADDR_ANY);
    la.sin_port = 0;
    if (bind(lfd, (sockaddr*)&la, sizeof(la)) != 0 || listen(lfd, 1) != 0) {
        err = string("listen failed: ") + strerror(errno);
        close(lfd);
        return false;
    }
    socklen_t ll = sizeof(la);
    if (getsockname(lfd, (sockaddr*)&la, &ll) != 0) { err = tr("getsockname failed"); close(lfd); return false; }
    // Local address the server should call back: discover via a UDP
    // "connect" to the peer (sends nothing, just picks the egress iface).
    unsigned int hip = 0;
    {
        int ufd = socket(AF_INET, SOCK_DGRAM, 0);
        if (ufd >= 0) {
            sockaddr_in usa{};
#ifdef __SWITCH__
            usa.sin_len = sizeof(usa);
#endif
            usa.sin_family = AF_INET;
            usa.sin_port = htons((uint16_t)conn.port);
            inet_pton(AF_INET, c.peerIp.c_str(), &usa.sin_addr);
            if (connect(ufd, (sockaddr*)&usa, sizeof(usa)) == 0) {
                sockaddr_in loc{};
                socklen_t ll2 = sizeof(loc);
                if (getsockname(ufd, (sockaddr*)&loc, &ll2) == 0)
                    hip = (unsigned int)ntohl(loc.sin_addr.s_addr);
            }
            close(ufd);
        }
    }
    if (!hip) { err = tr("Active mode: no local address."); close(lfd); return false; }
    unsigned int prt = (unsigned int)ntohs(la.sin_port);
    char cmd[96];
    snprintf(cmd, sizeof(cmd), "PORT %u,%u,%u,%u,%u,%u",
             (hip >> 24) & 255, (hip >> 16) & 255, (hip >> 8) & 255, hip & 255,
             (prt >> 8) & 255, prt & 255);
    if (!sendCmd(c, cmd, code, reply, prog, err) || code != 200) {
        if (err.empty()) err = trf("PORT refused (%d)", code);
        close(lfd);
        return false;
    }
    listenFd = lfd;
    return true;
}

static bool acceptData(int listenFd, int& dataFd, Progress* prog, string& err) {
    int lflags = fcntl(listenFd, F_GETFL, 0);
    fcntl(listenFd, F_SETFL, lflags | O_NONBLOCK);
    int waited = 0;
    while (waited < 30000) {
        if (prog && prog->cancelled()) { err = tr("Cancelled."); return false; }
        dataFd = accept(listenFd, nullptr, nullptr);
        if (dataFd >= 0) {
            timeval tvRecv{0, 250000};
            timeval tvSend{30, 0};
            setsockopt(dataFd, SOL_SOCKET, SO_RCVTIMEO, &tvRecv, sizeof(tvRecv));
            setsockopt(dataFd, SOL_SOCKET, SO_SNDTIMEO, &tvSend, sizeof(tvSend));
            return true;
        }
        int e = errno;
        if (e == EINTR) continue;
        if (e == EAGAIN || e == EWOULDBLOCK) { sleepMs(50); waited += 50; continue; }
        err = string("accept failed: ") + strerror(e);
        return false;
    }
    err = tr("Timed out waiting for data connection.");
    return false;
}

static bool recvDataAll(int fd, string* mem, FILE* file, Progress* prog, long long totalSize, string& err) {
    char tmp[16384];
    long long doneBytes = 0;
    int idle = 0;
    for (;;) {
        if (prog && prog->cancelled()) { err = tr("Cancelled."); return false; }
        ssize_t r = recv(fd, tmp, sizeof(tmp), 0);
        if (r > 0) {
            idle = 0;
            if (mem) mem->append(tmp, (size_t)r);
            if (file) fwrite(tmp, 1, (size_t)r, file);
            doneBytes += r;
            if (prog) {
                prog->totalBytes = totalSize;
                prog->doneBytes = doneBytes;
                prog->pct = totalSize > 0 ? (float)((double)doneBytes / (double)totalSize) : -1;
            }
            continue;
        }
        if (r == 0) return true;
        int e = errno;
        if (e == EINTR) continue;
        if (e == EAGAIN || e == EWOULDBLOCK) {
            idle += 250; // socket RCVTIMEO is 250ms
            if (idle > 30000) { err = tr("Data connection timed out."); return false; }
            continue;
        }
        err = string("recv failed: ") + strerror(e);
        return false;
    }
}

static bool sendDataFile(int fd, FILE* f, long long size, Progress* prog, string& err) {
    char tmp[16384];
    long long doneBytes = 0;
    for (;;) {
        if (prog && prog->cancelled()) { err = tr("Cancelled."); return false; }
        size_t r = fread(tmp, 1, sizeof(tmp), f);
        if (r == 0) {
            if (feof(f)) break;
            err = tr("Read failed.");
            return false;
        }
        size_t off = 0;
        while (off < r) {
            ssize_t n = send(fd, tmp + off, r - off, 0);
            if (n > 0) { off += (size_t)n; continue; }
            if (n < 0 && errno == EINTR) continue;
            err = string("send failed: ") + strerror(errno);
            return false;
        }
        doneBytes += (long long)r;
        if (prog) {
            prog->totalBytes = size;
            prog->doneBytes = doneBytes;
            prog->pct = size > 0 ? (float)((double)doneBytes / (double)size) : -1;
        }
    }
    return true;
}


std::string resolveHostIp(const std::string& host) {
    if (host.empty()) return "";
    in_addr a4;
    if (inet_pton(AF_INET, host.c_str(), &a4) == 1) return host;
    bootLog("net: getaddrinfo begin");
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    int gai = getaddrinfo(host.c_str(), nullptr, &hints, &res);
    std::string ip;
    if (gai == 0 && res) {
        if (res->ai_family == AF_INET) {
            char b2[64] = {0};
            if (inet_ntop(AF_INET, &((sockaddr_in*)res->ai_addr)->sin_addr, b2, sizeof(b2))) ip = b2;
        }
    }
    if (res) freeaddrinfo(res);
    char buf[128];
    snprintf(buf, sizeof(buf), "net: getaddrinfo rc=%d ip=%s", gai, ip.c_str());
    bootLog(buf);
    return ip;
}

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
        return ftpQuote(conn, pass, {"RMD " + entry.path}, err);
    }
    return ftpQuote(conn, pass, {"DELE " + entry.path}, err);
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
