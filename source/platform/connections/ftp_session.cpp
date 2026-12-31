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


// ================= FTP (raw sockets) =================
// libcurl is unusable for FTP on S2: its threaded resolver and connect path
// crash the process (boot.log: "timeout on name lookup is not supported",
// then death inside curl_easy_perform / connect). This is a small BSD-socket
// FTP client instead (non-blocking connect + poll slices, the pattern
// Chiral-FTP uses on S2). FTPS is not available in this build.

// Connect completion is waited on with poll(POLLOUT) (see tcpConnectNb);
// control/data reads slice on a 250ms SO_RCVTIMEO. sleepMs backs the
// active-mode accept loop only.
void sleepMs(int ms) {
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

bool tcpConnectNb(const string& ip, int port, int timeoutMs, Progress* prog, int& fdOut, string& err) {
    fdOut = -1;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) { err = string("socket() failed: ") + strerror(errno); return false; }
    {
        int bufSize = 512 * 1024; // bulk transfers need a real window, not the few-KB default
        setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &bufSize, sizeof(bufSize));
        setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &bufSize, sizeof(bufSize));
    }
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

void closeCtl(FtpCtl& c) {
    if (c.fd >= 0) { close(c.fd); c.fd = -1; }
}

bool ctlFill(FtpCtl& c, Progress* prog, string& err) {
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

bool ctlLine(FtpCtl& c, string& line, Progress* prog, string& err) {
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

bool sendAllFd(int fd, const string& data, string& err) {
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

int replyCodeOf(const string& line) {
    if (line.size() < 3 || !isdigit((unsigned char)line[0]) || !isdigit((unsigned char)line[1]) || !isdigit((unsigned char)line[2])) return 0;
    return atoi(line.substr(0, 3).c_str());
}

bool readReply(FtpCtl& c, int& code, string& reply, Progress* prog, string& err) {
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
bool readFinalReply(FtpCtl& c, int& code, string& reply, Progress* prog, string& err) {
    for (;;) {
        if (!readReply(c, code, reply, prog, err)) return false;
        if (code >= 200 || code == 0) return true;
    }
}

bool sendCmd(FtpCtl& c, const string& cmd, int& code, string& reply, Progress* prog, string& err) {
    if (!sendAllFd(c.fd, cmd + "\r\n", err)) return false;
    return readReply(c, code, reply, prog, err);
}

string firstLineOf(const string& s) {
    size_t p = s.find('\n');
    return p == string::npos ? s : s.substr(0, p);
}

bool ftpLogin(const FtpConn& conn, const string& pass, FtpCtl& c, string& err, Progress* prog) {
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

void ftpQuit(FtpCtl& c) {
    if (c.fd >= 0) {
        string e;
        sendAllFd(c.fd, "QUIT\r\n", e);
        closeCtl(c);
    }
}

// Prepare a data channel. Passive: dataFd connected before the transfer
// command. Active: listenFd listening, accept after the command (PORT sent).

} // namespace fx::platform::connections
