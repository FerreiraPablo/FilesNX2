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


bool beginData(FtpCtl& c, const FtpConn& conn, int& dataFd, int& listenFd, string& err, Progress* prog) {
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

bool acceptData(int listenFd, int& dataFd, Progress* prog, string& err) {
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

bool recvDataAll(int fd, string* mem, FILE* file, Progress* prog, long long totalSize, string& err) {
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

bool sendDataFile(int fd, FILE* f, long long size, Progress* prog, string& err) {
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

} // namespace fx::platform::connections
