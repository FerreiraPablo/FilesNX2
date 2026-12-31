#pragma once
#include "fs.h" // FtpConn, Entry, Progress

// Namespace mirrors the directory: platform/connections/.
namespace fx::platform::connections {

// Connection kinds stored on FtpConn::kind. Append only (persisted).
enum ConnKind { ConnFtp = 0 };

// A remote-storage provider: the single contract every connection type
// implements. Panes, jobs, viewers and players talk only to this interface
// (via providerForConn), never to a protocol directly. Adding a new
// connection type = one new provider class + one factory case.
class IConnectionProvider {
public:
    virtual ~IConnectionProvider() = default;
    virtual bool test(const FtpConn& conn, const string& pass, string& err) = 0;
    virtual bool list(const FtpConn& conn, const string& pass, const string& remotePath,
                      vector<Entry>& out, string& err) = 0;
    virtual bool download(const FtpConn& conn, const string& pass, const string& remotePath,
                          const string& localPath, string& err, Progress* prog) = 0;
    virtual bool upload(const FtpConn& conn, const string& pass, const string& localPath,
                        const string& remotePath, string& err, Progress* prog) = 0;
    virtual bool mkdir(const FtpConn& conn, const string& pass, const string& remotePath, string& err) = 0;
    virtual bool rename(const FtpConn& conn, const string& pass, const string& from,
                        const string& to, string& err) = 0;
    virtual bool removeRecursive(const FtpConn& conn, const string& pass, const Entry& entry, string& err) = 0;
    // Resolve the connection host to an IP literal. Implementations must be
    // callable on the main thread only (libnx DNS crashes off-thread).
    virtual string resolveAddress(const FtpConn& conn) { (void)conn; return string(); }
};

IConnectionProvider* providerForKind(int kind);
IConnectionProvider* providerForConn(const FtpConn& conn);

} // namespace fx::platform::connections
