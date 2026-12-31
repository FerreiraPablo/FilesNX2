#include "updater.h"
#include "updater_ca.h"
#include "ftp_client.h"  // resolveHostIp (main thread only)
#include "ftp_session.h" // tcpConnectNb
#include "i18n.h"
#include <mbedtls/ssl.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/x509_crt.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <sys/socket.h>
#ifdef __SWITCH__
#include <switch.h> // randomGet (OS-seeded); arc4random_buf in this libc links to a missing _getentropy_r
#endif
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <poll.h>
#include <pthread.h>
#include <thread>

#ifndef FEP_VERSION
#define FEP_VERSION "0.0.0"
#endif

namespace fx::platform {
namespace {

using namespace connections;

// ================= version =================

std::string stripV(const std::string& s) {
    return (!s.empty() && s[0] == 'v') ? s.substr(1) : s;
}

void parseVer(const std::string& s, long long out[4]) {
    out[0] = out[1] = out[2] = out[3] = 0;
    std::string t = stripV(s);
    size_t pos = 0;
    for (int i = 0; i < 4 && pos < t.size(); i++) {
        size_t dot = t.find('.', pos);
        std::string part = t.substr(pos, dot == std::string::npos ? dot : dot - pos);
        out[i] = strtoll(part.c_str(), nullptr, 10);
        if (dot == std::string::npos) break;
        pos = dot + 1;
    }
}

// ================= DNS bridge (main thread only) =================

std::mutex g_resMutex;
std::mutex g_resCallMutex; // serializes resolveBridge callers (one DNS request at a time)
std::string g_resHost, g_resIp;
bool g_resReq = false, g_resDone = false;

// Sleep-polling bridge (like our other workers; avoids condition_variable,
// which is untested on this stack).
bool resolveBridge(const std::string& host, std::string& ipOut, const bool* cancel) {
    std::lock_guard<std::mutex> callLock(g_resCallMutex); // held for the whole request: poll resolves exactly this host
    {
        std::lock_guard<std::mutex> lk(g_resMutex);
        g_resHost = host;
        g_resIp.clear();
        g_resDone = false;
        g_resReq = true;
    }
    bootLog(("update: resolve requested " + host).c_str());
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (true) {
        {
            std::lock_guard<std::mutex> lk(g_resMutex);
            if (g_resDone) {
                ipOut = g_resIp;
                g_resReq = false;
                return !ipOut.empty();
            }
        }
        if (cancel && *cancel) {
            std::lock_guard<std::mutex> lk(g_resMutex);
            g_resReq = false;
            return false;
        }
        if (std::chrono::steady_clock::now() > deadline) {
            std::lock_guard<std::mutex> lk(g_resMutex);
            g_resReq = false;
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}

// ================= TLS connection =================

struct BioCtx {
    int fd = -1;
    const bool* cancel = nullptr;
};

int bioSend(void* ctx, const unsigned char* buf, size_t len) {
    BioCtx* bc = (BioCtx*)ctx;
    size_t sent = 0;
    while (sent < len) {
        if (bc->cancel && *bc->cancel) return MBEDTLS_ERR_SSL_WANT_WRITE;
        struct pollfd pfd{bc->fd, POLLOUT, 0};
        int r = poll(&pfd, 1, 250);
        if (r < 0) return MBEDTLS_ERR_NET_SEND_FAILED;
        if (r == 0) continue;
        int n = send(bc->fd, buf + sent, len - sent, 0);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN) continue;
            return MBEDTLS_ERR_NET_SEND_FAILED;
        }
        sent += (size_t)n;
    }
    return (int)sent;
}

int bioRecv(void* ctx, unsigned char* buf, size_t len) {
    BioCtx* bc = (BioCtx*)ctx;
    if (bc->cancel && *bc->cancel) return MBEDTLS_ERR_SSL_WANT_READ;
    struct pollfd pfd{bc->fd, POLLIN, 0};
    int r = poll(&pfd, 1, 250);
    if (r < 0) return MBEDTLS_ERR_NET_RECV_FAILED;
    if (r == 0) return MBEDTLS_ERR_SSL_WANT_READ;
    int n = recv(bc->fd, buf, (int)len, 0);
    if (n < 0) {
        if (errno == EINTR || errno == EAGAIN) return MBEDTLS_ERR_SSL_WANT_READ;
        return MBEDTLS_ERR_NET_RECV_FAILED;
    }
    return n; // 0 = EOF
}

int switchEntropy(void* /*ctx*/, unsigned char* buf, size_t len, size_t* olen) {
#ifdef __SWITCH__
    randomGet(buf, len);
#else
    static std::atomic<unsigned long long> ctr{0x9E3779B97F4A7C15ull};
    unsigned long long s = ctr.fetch_add(0x9E3779B97F4A7C15ull);
    for (size_t i = 0; i < len; i++) {
        s ^= s >> 30; s *= 0xBF58476D1CE4E5B9ull;
        s ^= s >> 27; s *= 0x94D049BB133111EBull;
        s ^= s >> 31;
        buf[i] = (unsigned char)(s & 0xFF);
    }
#endif
    if (olen) *olen = len;
    return 0;
}

struct HttpsConn {
    int fd = -1;
    BioCtx bio;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    mbedtls_x509_crt cacert;
    bool inited = false;

    HttpsConn() {
        mbedtls_entropy_init(&entropy);
        mbedtls_ctr_drbg_init(&drbg);
        mbedtls_ssl_init(&ssl);
        mbedtls_ssl_config_init(&conf);
        mbedtls_x509_crt_init(&cacert);
    }
    ~HttpsConn() { close(); }
    void close() {
        if (inited) {
            mbedtls_ssl_free(&ssl);
            mbedtls_ssl_config_free(&conf);
            mbedtls_x509_crt_free(&cacert);
            mbedtls_ctr_drbg_free(&drbg);
            mbedtls_entropy_free(&entropy);
            inited = false;
        }
        if (fd >= 0) { ::close(fd); fd = -1; }
    }
};

bool tlsConnect(const std::string& host, int port, const bool* cancel, HttpsConn& conn, string& err) {
    std::string ip;
    if (!resolveBridge(host, ip, cancel)) { err = "Could not resolve host."; return false; }
    Progress prog;
    prog.cancelFlag = const_cast<bool*>(cancel);
    if (!tcpConnectNb(ip, port, 15000, cancel ? &prog : nullptr, conn.fd, err)) return false;
    bootLog("update: tcp connected");
    // The default socket buffers (few KB) throttle bulk transfers to
    // window/RTT — raise them so downloads can actually fill the pipe.
    int bufSize = 512 * 1024;
    setsockopt(conn.fd, SOL_SOCKET, SO_RCVBUF, &bufSize, sizeof(bufSize));
    setsockopt(conn.fd, SOL_SOCKET, SO_SNDBUF, &bufSize, sizeof(bufSize));
    {
        int actual = 0;
        socklen_t alen = sizeof(actual);
        if (getsockopt(conn.fd, SOL_SOCKET, SO_RCVBUF, &actual, &alen) == 0) {
            char buf[80];
            snprintf(buf, sizeof(buf), "update: rcvbuf actual=%d", actual);
            bootLog(buf);
        }
    }
    conn.bio.fd = conn.fd;
    conn.bio.cancel = cancel;

    mbedtls_entropy_add_source(&conn.entropy, switchEntropy, nullptr, 32, MBEDTLS_ENTROPY_SOURCE_STRONG);
    const char pers[] = "FilesUpdater";
    if (mbedtls_ctr_drbg_seed(&conn.drbg, mbedtls_entropy_func, &conn.entropy,
                              (const unsigned char*)pers, sizeof(pers) - 1) != 0) {
        err = "TLS init failed."; return false;
    }
    {
        std::string chain = std::string(kISRGRootX1Pem) + kISRGRootX2Pem;
        int caRet = mbedtls_x509_crt_parse(&conn.cacert, (const unsigned char*)chain.data(), chain.size() + 1); // PEM needs the NUL in buflen
        if (caRet != 0) {
            char buf[64];
            snprintf(buf, sizeof(buf), "TLS CA load failed (%d).", caRet);
            err = buf;
            return false;
        }
        bootLog("update: ca ok");
    }
    if (mbedtls_ssl_config_defaults(&conn.conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                    MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
        err = "TLS config failed."; return false;
    }
    mbedtls_ssl_conf_authmode(&conn.conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&conn.conf, &conn.cacert, nullptr);
    mbedtls_ssl_conf_rng(&conn.conf, mbedtls_ctr_drbg_random, &conn.drbg);
    if (mbedtls_ssl_setup(&conn.ssl, &conn.conf) != 0) { err = "TLS setup failed."; return false; }
    conn.inited = true;
    mbedtls_ssl_set_bio(&conn.ssl, &conn.bio, bioSend, bioRecv, nullptr);
    if (mbedtls_ssl_set_hostname(&conn.ssl, host.c_str()) != 0) { err = "TLS SNI failed."; return false; }

    bootLog("update: handshake begin");
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (true) {
        if (cancel && *cancel) { err = tr("Cancelled."); return false; }
        if (std::chrono::steady_clock::now() > deadline) { err = "TLS handshake timed out."; return false; }
        int ret = mbedtls_ssl_handshake(&conn.ssl);
        if (ret == 0) break;
        if (ret != MBEDTLS_ERR_SSL_WANT_READ && ret != MBEDTLS_ERR_SSL_WANT_WRITE) {
            char buf[64];
            snprintf(buf, sizeof(buf), "TLS handshake failed (%d).", ret);
            err = buf;
            return false;
        }
    }
    uint32_t verify = mbedtls_ssl_get_verify_result(&conn.ssl);
    if (verify != 0) { err = "TLS certificate verification failed."; return false; }
    bootLog("update: tls ok");
    return true;
}

bool sendAll(HttpsConn& conn, const std::string& data, const bool* cancel) {
    const unsigned char* p = (const unsigned char*)data.data();
    size_t left = data.size();
    while (left > 0) {
        if (cancel && *cancel) return false;
        int ret = mbedtls_ssl_write(&conn.ssl, p, left);
        if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        if (ret <= 0) return false;
        p += ret;
        left -= (size_t)ret;
    }
    return true;
}

struct SslReader {
    HttpsConn& conn;
    const bool* cancel = nullptr;
    std::vector<unsigned char> buf; // heap: keeps big buffers off the worker stack
    size_t pos = 0, len = 0;
    bool eof = false;
    std::chrono::steady_clock::time_point lastData = std::chrono::steady_clock::now();

    explicit SslReader(HttpsConn& c) : conn(c), buf(65536) {}

    int fill() { // 1 data, 0 EOF, -1 fail/cancel/timeout
        if (pos < len) return 1;
        if (eof) return 0;
        while (true) {
            if (cancel && *cancel) return -1;
            if (std::chrono::steady_clock::now() - lastData > std::chrono::seconds(30)) return -1;
            int ret = mbedtls_ssl_read(&conn.ssl, buf.data(), (int)buf.size());
            if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
            if (ret == 0 || ret == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) { eof = true; return 0; }
            if (ret < 0) return -1;
            pos = 0;
            len = (size_t)ret;
            lastData = std::chrono::steady_clock::now();
            return 1;
        }
    }
    long readSome(char* out, size_t n) {
        int f = fill();
        if (f <= 0) return f;
        size_t take = std::min(n, len - pos);
        memcpy(out, buf.data() + pos, take);
        pos += take;
        return (long)take;
    }
    bool skipExact(size_t n) {
        char tmp[256];
        while (n > 0) {
            long r = readSome(tmp, std::min(n, sizeof(tmp)));
            if (r <= 0) return false;
            n -= (size_t)r;
        }
        return true;
    }
    bool readLine(std::string& out) {
        out.clear();
        char ch;
        while (true) {
            long r = readSome(&ch, 1);
            if (r <= 0) return false;
            if (ch == '\n') {
                if (!out.empty() && out.back() == '\r') out.pop_back();
                return true;
            }
            out += ch;
            if (out.size() > 16384) return false;
        }
    }
};

// ================= HTTP fetch =================

struct ParsedUrl { std::string host; int port = 443; std::string path = "/"; };

bool parseUrl(const std::string& url, ParsedUrl& u, string& err) {
    const std::string prefix = "https://";
    if (url.compare(0, prefix.size(), prefix) != 0) { err = "Unsupported URL."; return false; }
    size_t hostBegin = prefix.size();
    size_t slash = url.find('/', hostBegin);
    std::string hostPort = url.substr(hostBegin, slash == std::string::npos ? slash : slash - hostBegin);
    u.path = slash == std::string::npos ? "/" : url.substr(slash);
    size_t colon = hostPort.rfind(':');
    if (colon != std::string::npos) {
        u.host = hostPort.substr(0, colon);
        u.port = atoi(hostPort.substr(colon + 1).c_str());
        if (u.port <= 0) u.port = 443;
    } else {
        u.host = hostPort;
        u.port = 443;
    }
    if (u.host.empty()) { err = "Bad URL."; return false; }
    return true;
}

std::string lowerOf(std::string s) {
    for (char& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

struct FetchOpts {
    long long rangeBegin = -1, rangeEnd = -1; // inclusive byte range when >= 0
    long long* totalOut = nullptr;            // total size from Content-Range
    bool* rangeIgnored = nullptr;             // server answered 200 to a Range request
    int* statusOut = nullptr;                 // final HTTP status
};

bool httpsFetchEx(const std::string& urlIn,
                  const std::function<bool(const char*, size_t)>& sink,
                  const std::function<void(long long, long long)>& progress,
                  const bool* cancel, string& err, FetchOpts* opts) {
    std::string url = urlIn;
    for (int redirect = 0; redirect <= 5; redirect++) {
        ParsedUrl u;
        if (!parseUrl(url, u, err)) return false;
        auto connPtr = std::make_unique<HttpsConn>();
        HttpsConn& conn = *connPtr;
        if (!tlsConnect(u.host, u.port, cancel, conn, err)) return false;
        std::string req = "GET " + u.path + " HTTP/1.1\r\nHost: " + u.host +
                          "\r\nUser-Agent: Files/" + currentAppVersion() +
                          "\r\nAccept: */*\r\nConnection: close\r\n";
        if (opts && opts->rangeBegin >= 0)
            req += "Range: bytes=" + std::to_string(opts->rangeBegin) + "-" +
                   (opts->rangeEnd >= 0 ? std::to_string(opts->rangeEnd) : std::string()) + "\r\n";
        req += "\r\n";
        if (!sendAll(conn, req, cancel)) {
            err = (cancel && *cancel) ? string(tr("Cancelled.")) : string("Could not send request.");
            return false;
        }
        SslReader reader(conn);
        reader.cancel = cancel;
        std::string statusLine;
        if (!reader.readLine(statusLine)) { err = "No response from server."; return false; }
        int status = 0;
        {
            size_t sp = statusLine.find(' ');
            if (sp != std::string::npos) status = atoi(statusLine.c_str() + sp + 1);
        }
        long long contentLength = -1;
        bool chunked = false;
        std::string location;
        std::string line;
        while (reader.readLine(line) && !line.empty()) {
            size_t colon = line.find(':');
            if (colon == std::string::npos) continue;
            std::string name = lowerOf(line.substr(0, colon));
            std::string value = line.substr(colon + 1);
            size_t b = value.find_first_not_of(" \t");
            if (b != std::string::npos) value = value.substr(b);
            if (name == "content-length") contentLength = strtoll(value.c_str(), nullptr, 10);
            else if (name == "transfer-encoding" && value.find("chunked") != std::string::npos) chunked = true;
            else if (name == "location") location = value;
            else if (name == "content-range" && opts && opts->totalOut) {
                size_t slash = value.rfind('/');
                if (slash != std::string::npos) *opts->totalOut = strtoll(value.c_str() + slash + 1, nullptr, 10);
            }
        }
        if ((status == 301 || status == 302 || status == 303 || status == 307 || status == 308) && !location.empty()) {
            if (redirect == 5) { err = "Too many redirects."; return false; }
            if (location.compare(0, 8, "https://") == 0) url = location;
            else if (location.compare(0, 2, "//") == 0) url = "https:" + location;
            else if (!location.empty() && location[0] == '/') url = "https://" + u.host + location;
            else { err = "Bad redirect."; return false; }
            continue;
        }
        if (status < 200 || status >= 300) {
            err = "HTTP " + std::to_string(status) + ".";
            return false;
        }
        if (opts && opts->statusOut) *opts->statusOut = status;
        if (opts && opts->rangeBegin >= 0 && status == 200) {
            if (opts->rangeIgnored) *opts->rangeIgnored = true;
            err = "Server ignored Range request.";
            return false;
        }
        long long doneNow = 0;
        bool sinkFailed = false;
        auto emit = [&](const char* data, size_t n) -> bool {
            doneNow += (long long)n;
            if (progress) progress(doneNow, chunked ? -1 : contentLength);
            if (!sink(data, n)) { sinkFailed = true; return false; }
            return true;
        };
        bool ok = true;
        std::vector<char> tmp(16384);
        if (chunked) {
            while (true) {
                std::string szLine;
                if (!reader.readLine(szLine)) { ok = false; break; }
                long sz = strtol(szLine.c_str(), nullptr, 16);
                if (sz == 0) {
                    std::string tl;
                    while (reader.readLine(tl) && !tl.empty()) {}
                    break;
                }
                if (sz < 0) { ok = false; break; }
                long remain = sz;
                while (remain > 0) {
                    long want = std::min<long>(remain, (long)sizeof(tmp));
                    long got = reader.readSome(tmp.data(), (size_t)want);
                    if (got <= 0) { ok = false; break; }
                    if (!emit(tmp.data(), (size_t)got)) { ok = false; break; }
                    remain -= got;
                }
                if (!ok) break;
                if (!reader.skipExact(2)) { ok = false; break; } // trailing CRLF
            }
        } else if (contentLength >= 0) {
            long long remain = contentLength;
            while (remain > 0) {
                long want = (long)std::min<long long>(remain, (long long)sizeof(tmp));
                long got = reader.readSome(tmp.data(), (size_t)want);
                if (got <= 0) { ok = false; break; }
                if (!emit(tmp.data(), (size_t)got)) { ok = false; break; }
                remain -= got;
            }
        } else {
            while (true) {
                long got = reader.readSome(tmp.data(), tmp.size());
                if (got < 0) { ok = false; break; }
                if (got == 0) break;
                if (!emit(tmp.data(), (size_t)got)) { ok = false; break; }
            }
        }
        if (!ok) {
            if (sinkFailed) err = err.empty() ? string("Cancelled.") : err;
            else if (err.empty()) err = "Download failed.";
            return false;
        }
        return true;
    }
    err = "Too many redirects.";
    return false;
}

bool httpsFetch(const std::string& urlIn,
                const std::function<bool(const char*, size_t)>& sink,
                const std::function<void(long long, long long)>& progress,
                const bool* cancel, string& err) {
    return httpsFetchEx(urlIn, sink, progress, cancel, err, nullptr);
}

std::atomic<bool> g_checkRunning{false};
bool g_checkCancel = false; // plain flag like Job::cancel (cross-thread bool read)
pthread_t g_checkThread{};
bool g_checkStarted = false;
std::mutex g_resultMutex;
UpdateInfo g_result;
bool g_hasResult = false;

void checkWorker() {
    UpdateInfo info;
    info.done = true;
    bootLog("update: check begin");
    std::string body;
    std::string err;
    bool tooBig = false;
    bool ok = httpsFetch("https://api.github.com/repos/FerreiraPablo/FilesNX2/releases/latest",
        [&](const char* data, size_t n) {
            if (body.size() + n > 2 * 1024 * 1024) { tooBig = true; return false; }
            body.append(data, n);
            return true;
        },
        nullptr, &g_checkCancel, err);
    if (!ok) {
        info.failed = true;
        info.error = tooBig ? "Response too large." : err;
        bootLog(("update: check failed: " + info.error).c_str());
    } else {
        Json j = jsonParse(body);
        const Json* tag = j.find("tag_name");
        std::string version = tag ? stripV(tag->asStr()) : std::string();
        std::string url;
        long long sz = 0;
        if (const Json* assets = j.find("assets")) {
            for (auto& a : assets->arr) {
                const Json* nm = a.find("name");
                if (nm && nm->asStr() == "FileExplorerPremium.nro") {
                    const Json* dl = a.find("browser_download_url");
                    const Json* asz = a.find("size");
                    url = dl ? dl->asStr() : std::string();
                    sz = asz ? asz->asInt(0) : 0;
                }
            }
        }
        if (version.empty() || url.empty()) {
            info.failed = true;
            info.error = "No update asset found.";
            bootLog("update: check failed: no asset");
        } else {
            info.version = version;
            info.url = url;
            info.size = sz;
            info.available = compareAppVersions(version, currentAppVersion()) > 0;
            char buf[128];
            snprintf(buf, sizeof(buf), "update: latest=%s current=%s available=%d",
                     version.c_str(), currentAppVersion().c_str(), info.available ? 1 : 0);
            bootLog(buf);
        }
    }
    {
        std::lock_guard<std::mutex> lk(g_resultMutex);
        g_result = info;
        g_hasResult = true;
    }
    g_checkRunning = false;
}

} // namespace

std::string currentAppVersion() { return FEP_VERSION; }

int compareAppVersions(const std::string& a, const std::string& b) {
    long long va[4], vb[4];
    parseVer(a, va);
    parseVer(b, vb);
    for (int i = 0; i < 4; i++) {
        if (va[i] < vb[i]) return -1;
        if (va[i] > vb[i]) return 1;
    }
    return 0;
}

void* checkThreadTrampoline(void*) {
    checkWorker();
    return nullptr;
}

void updaterStartCheck() {
    if (g_checkRunning.exchange(true)) return;
    g_checkCancel = false;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 1024 * 1024);
    pthread_t th{};
    if (pthread_create(&th, &attr, checkThreadTrampoline, nullptr) == 0) {
        g_checkThread = th;
        g_checkStarted = true; // joinable: updaterShutdown() joins (never detached)
    } else {
        g_checkRunning = false;
        std::lock_guard<std::mutex> lk(g_resultMutex);
        g_result = UpdateInfo();
        g_result.done = true;
        g_result.failed = true;
        g_result.error = "Could not start update worker.";
        g_hasResult = true;
    }
    pthread_attr_destroy(&attr);
}

void updaterShutdown() {
    g_checkCancel = true;
    if (g_checkStarted) {
        pthread_join(g_checkThread, nullptr);
        g_checkStarted = false;
    }
}

void updaterPollMainThread() {
    std::string host;
    {
        std::lock_guard<std::mutex> lk(g_resMutex);
        if (!g_resReq || g_resDone) return;
        host = g_resHost;
    }
    bootLog(("update: resolving " + host).c_str());
    std::string ip = resolveHostIp(host); // main thread only (libnx DNS)
    bootLog(("update: resolved " + host + " -> " + ip).c_str());
    {
        std::lock_guard<std::mutex> lk(g_resMutex);
        g_resIp = ip;
        g_resDone = true;
    }
}

bool updaterTakeResult(UpdateInfo& out) {
    std::lock_guard<std::mutex> lk(g_resultMutex);
    if (!g_hasResult) return false;
    out = g_result;
    g_hasResult = false;
    return true;
}

// Parallel range download: a single TLS stream is window/RTT limited
// (~270 KB/s observed), so split the file across connections. Each part is
// fetched with a Range request (redirects and the serialized DNS bridge
// are handled per part), then parts are concatenated in order.
static bool downloadParallel(const std::string& url, const std::string& localPath, long long total,
                             const std::function<void(long long, long long)>& progress,
                             const bool* cancelFlag, string& err) {
    const int kParts = 6;
    long long partSize = (total + kParts - 1) / kParts;
    struct PartCtx {
        std::string url, partPath;
        long long begin = 0, end = -1;
        const bool* extCancel = nullptr;
        bool cancelLocal = false;
        std::atomic<bool>* abortFlag = nullptr;
        std::atomic<long long>* doneCounter = nullptr;
        std::atomic<bool> doneFlag{false};
        bool ok = false;
        std::string err;
    };
    std::atomic<long long> doneTotal{0};
    std::atomic<bool> abortFlag{false};
    std::vector<std::unique_ptr<PartCtx>> ctxs;
    for (int i = 0; i < kParts; i++) {
        auto pc = std::make_unique<PartCtx>();
        pc->url = url;
        pc->partPath = localPath + ".part" + std::to_string(i);
        pc->begin = (long long)i * partSize;
        pc->end = std::min(total - 1, pc->begin + partSize - 1);
        pc->extCancel = cancelFlag;
        pc->abortFlag = &abortFlag;
        pc->doneCounter = &doneTotal;
        ctxs.push_back(std::move(pc));
    }
    auto trampoline = +[](void* arg) -> void* {
        PartCtx* pc = (PartCtx*)arg;
        FILE* f = fopen(pc->partPath.c_str(), "wb");
        if (!f) {
            pc->err = tr("Cannot create local file.");
            pc->abortFlag->store(true);
            pc->doneFlag.store(true);
            return nullptr;
        }
        FetchOpts opts;
        opts.rangeBegin = pc->begin;
        opts.rangeEnd = pc->end;
        string err;
        bool ok = httpsFetchEx(pc->url,
            [&](const char* data, size_t n) {
                if (pc->abortFlag->load() || (pc->extCancel && *pc->extCancel)) return false;
                if (fwrite(data, 1, n, f) != n) return false;
                pc->doneCounter->fetch_add((long long)n);
                return true;
            },
            nullptr, &pc->cancelLocal, err, &opts);
        fclose(f);
        pc->ok = ok;
        pc->err = err;
        if (!ok) pc->abortFlag->store(true);
        pc->doneFlag.store(true);
        return nullptr;
    };
    pthread_t ths[kParts];
    bool started[kParts] = {};
    int nStarted = 0;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 1024 * 1024);
    for (int i = 0; i < kParts; i++) {
        if (pthread_create(&ths[i], &attr, trampoline, ctxs[i].get()) == 0) {
            started[i] = true;
            nStarted++;
        } else {
            ctxs[i]->err = "Could not start download worker.";
            ctxs[i]->doneFlag.store(true);
            abortFlag.store(true);
        }
    }
    pthread_attr_destroy(&attr);
    // Monitor on this thread: aggregate progress, propagate cancel/abort.
    while (true) {
        bool allDone = nStarted > 0;
        for (int i = 0; i < kParts; i++)
            if (started[i] && !ctxs[i]->doneFlag.load()) { allDone = false; break; }
        if (allDone) break;
        if (abortFlag.load() || (cancelFlag && *cancelFlag)) {
            abortFlag.store(true);
            for (auto& pc : ctxs) pc->cancelLocal = true;
        }
        if (progress) progress(doneTotal.load(), total);
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
    }
    for (int i = 0; i < kParts; i++)
        if (started[i]) pthread_join(ths[i], nullptr);
    if (progress) progress(doneTotal.load(), total);

    bool okAll = nStarted == kParts;
    for (auto& pc : ctxs) {
        if (!pc->ok) {
            okAll = false;
            if (err.empty()) err = pc->err;
        }
    }
    if (!okAll) {
        for (auto& pc : ctxs) unlink(pc->partPath.c_str());
        if (err.empty()) err = tr("Download failed.");
        return false;
    }
    // Assemble parts in order.
    FILE* out = fopen(localPath.c_str(), "wb");
    if (!out) { err = tr("Cannot create local file."); return false; }
    char buf[65536];
    for (auto& pc : ctxs) {
        FILE* in = fopen(pc->partPath.c_str(), "rb");
        if (!in) { fclose(out); err = tr("Download failed."); return false; }
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
            if (fwrite(buf, 1, n, out) != n) { fclose(in); fclose(out); err = tr("Download failed."); return false; }
        }
        fclose(in);
    }
    fclose(out);
    for (auto& pc : ctxs) unlink(pc->partPath.c_str());
    if (fileSizeOf(localPath) != total) {
        err = tr("Downloaded file is incomplete.");
        unlink(localPath.c_str());
        return false;
    }
    return true;
}

bool httpsDownloadFile(const std::string& url, const std::string& localPath,
                       const std::function<void(long long, long long)>& progress,
                       const bool* cancelFlag, string& err) {
    auto t0 = std::chrono::steady_clock::now();
    bootLog(("update: download begin " + url).c_str());
    auto logDone = [&]() {
        long long ms = (long long)std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - t0).count();
        char buf[160];
        snprintf(buf, sizeof(buf), "update: download done %lld bytes in %lldms", fileSizeOf(localPath), ms);
        bootLog(buf);
    };
    // Probe Range support + total size with a 1-byte request.
    {
        long long total = 0;
        bool ignored = false;
        int probeStatus = 0;
        string probeErr;
        FetchOpts probe;
        probe.rangeBegin = 0;
        probe.rangeEnd = 0;
        probe.totalOut = &total;
        probe.rangeIgnored = &ignored;
        probe.statusOut = &probeStatus;
        bool probeOk = httpsFetchEx(url, [](const char*, size_t) { return true; }, nullptr, cancelFlag, probeErr, &probe);
        if (probeOk && !ignored && total >= 4 * 1024 * 1024) {
            char buf[128];
            snprintf(buf, sizeof(buf), "update: parallel download %lld bytes x6", total);
            bootLog(buf);
            if (downloadParallel(url, localPath, total, progress, cancelFlag, err)) {
                logDone();
                return true;
            }
            if (cancelFlag && *cancelFlag) {
                err = tr("Cancelled.");
                bootLog("update: download failed: Cancelled.");
                return false;
            }
            bootLog(("update: parallel download failed, retrying single-stream: " + err).c_str());
            err.clear();
        }
    }
    FILE* f = fopen(localPath.c_str(), "wb");
    if (!f) { err = tr("Cannot create local file."); return false; }
    bool sinkOk = true;
    bool ok = httpsFetch(url,
        [&](const char* data, size_t n) {
            if (fwrite(data, 1, n, f) != n) { sinkOk = false; return false; }
            return true;
        },
        progress, cancelFlag, err);
    fclose(f);
    if (!ok) {
        unlink(localPath.c_str());
        if (!sinkOk && err.empty()) err = tr("Download failed.");
        bootLog(("update: download failed: " + err).c_str());
        return false;
    }
    logDone();
    return true;
}

} // namespace fx::platform
