#include "connection.h"
#include "ftp_client.h"

namespace fx::platform::connections {
namespace {

// FTP provider: delegates to the raw-socket FTP client (connections/ftp_client.cpp)
// (free functions declared in fs.h).
class FtpProvider : public IConnectionProvider {
public:
    bool test(const FtpConn& conn, const string& pass, string& err) override {
        return ftpTest(conn, pass, err);
    }
    bool list(const FtpConn& conn, const string& pass, const string& remotePath,
              vector<Entry>& out, string& err) override {
        return ftpList(conn, pass, remotePath, out, err);
    }
    bool download(const FtpConn& conn, const string& pass, const string& remotePath,
                  const string& localPath, string& err, Progress* prog) override {
        return ftpDownload(conn, pass, remotePath, localPath, err, prog);
    }
    bool upload(const FtpConn& conn, const string& pass, const string& localPath,
                const string& remotePath, string& err, Progress* prog) override {
        return ftpUpload(conn, pass, localPath, remotePath, err, prog);
    }
    bool mkdir(const FtpConn& conn, const string& pass, const string& remotePath, string& err) override {
        return ftpMkdir(conn, pass, remotePath, err);
    }
    bool rename(const FtpConn& conn, const string& pass, const string& from,
                const string& to, string& err) override {
        return ftpRename(conn, pass, from, to, err);
    }
    bool removeRecursive(const FtpConn& conn, const string& pass, const Entry& entry, string& err) override {
        return ftpDeleteRecursive(conn, pass, entry, err);
    }
    string resolveAddress(const FtpConn& conn) override {
        return !conn.resolvedIp.empty() ? conn.resolvedIp : resolveHostIp(conn.host);
    }
};

FtpProvider g_ftpProvider;

} // namespace

IConnectionProvider* providerForKind(int kind) {
    switch (kind) {
        case ConnFtp: return &g_ftpProvider;
        default: return &g_ftpProvider; // unknown/future kinds fall back to FTP rather than crashing
    }
}

IConnectionProvider* providerForConn(const FtpConn& conn) {
    return providerForKind(conn.kind);
}

} // namespace fx::platform::connections
