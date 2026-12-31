#pragma once
#include "core.h"
#include "fs.h" // Progress

// Namespace mirrors the directory: platform/connections/.
namespace fx::platform::connections {

// ---------- FTP client (raw BSD sockets; connections/ftp_{network,session,data,ops}.cpp) ----------
// Low-level protocol client behind the IConnectionProvider contract
// (connections/connection.h). UI/jobs code should go through the provider;
// only the provider implementation and network lifecycle call these directly.

// Network lifecycle (libnx sockets/nifm must come up before app threads).
void networkPreInit();   // pre-main (userAppInit): socket+nifm init, no logging
void ensureNetworkInit(); // call on the main thread at startup (traces init results)
void ensureNetworkExit(); // call on the main thread at shutdown
string resolveHostIp(const string& host); // main-thread only (libnx DNS crashes off-thread)

bool ftpList(const FtpConn& conn, const string& pass, const string& remotePath,
             vector<Entry>& out, string& err);
bool ftpTest(const FtpConn& conn, const string& pass, string& err);
bool ftpMkdir(const FtpConn& conn, const string& pass, const string& remotePath, string& err);
bool ftpRename(const FtpConn& conn, const string& pass, const string& from, const string& to, string& err);
bool ftpDeleteRecursive(const FtpConn& conn, const string& pass, const Entry& entry, string& err);
bool ftpDownload(const FtpConn& conn, const string& pass, const string& remotePath,
                 const string& localPath, string& err, Progress* prog);
bool ftpUpload(const FtpConn& conn, const string& pass, const string& localPath,
               const string& remotePath, string& err, Progress* prog);
string ftpUrlFor(const FtpConn& conn, const string& remotePath);

} // namespace fx::platform::connections
