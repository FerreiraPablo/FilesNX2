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

namespace fx::platform::connections {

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
void networkInitOnce() {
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

} // namespace fx::platform::connections
