#pragma once
#include "ftp_client.h"
#include <cstdio>

namespace fx::platform::connections {

// Internal FTP session/data-plane helpers shared between ftp_session.cpp,
// ftp_data.cpp, and ftp_ops.cpp. Not public API (see ftp_client.h).

// One-time socket/nifm init (defined in ftp_network.cpp).
void networkInitOnce();

struct FtpCtl {
    int fd = -1;
    string buf;
    string peerIp;
};

void sleepMs(int ms);
bool tcpConnectNb(const string& ip, int port, int timeoutMs, Progress* prog, int& fdOut, string& err);
void closeCtl(FtpCtl& c);
bool ctlFill(FtpCtl& c, Progress* prog, string& err);
bool ctlLine(FtpCtl& c, string& line, Progress* prog, string& err);
bool sendAllFd(int fd, const string& data, string& err);
int replyCodeOf(const string& line);
bool readReply(FtpCtl& c, int& code, string& reply, Progress* prog, string& err);
bool readFinalReply(FtpCtl& c, int& code, string& reply, Progress* prog, string& err);
bool sendCmd(FtpCtl& c, const string& cmd, int& code, string& reply, Progress* prog, string& err);
string firstLineOf(const string& s);
bool ftpLogin(const FtpConn& conn, const string& pass, FtpCtl& c, string& err, Progress* prog);
void ftpQuit(FtpCtl& c);
bool beginData(FtpCtl& c, const FtpConn& conn, int& dataFd, int& listenFd, string& err, Progress* prog);
bool acceptData(int listenFd, int& dataFd, Progress* prog, string& err);
bool recvDataAll(int fd, string* mem, FILE* file, Progress* prog, long long totalSize, string& err);
bool sendDataFile(int fd, FILE* f, long long size, Progress* prog, string& err);

} // namespace fx::platform::connections
