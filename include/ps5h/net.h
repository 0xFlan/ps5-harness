#pragma once

#include <cstddef>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#endif

namespace ps5h::net {

#if defined(_WIN32)
using Socket = SOCKET;
constexpr Socket kInvalid = INVALID_SOCKET;
#else
using Socket = int;
constexpr Socket kInvalid = -1;
#endif

// Starts Winsock once per process on Windows. Safe to call anywhere; POSIX
// builds do nothing.
void ensure();
bool valid(Socket socket);

// The error that belongs to the last socket call. Do not compare it with errno
// on Windows: Winsock reports WSAE* values.
int last_error();
bool interrupted(int error);
bool would_block(int error);
bool aborted(int error);

void close_socket(Socket socket);
void shutdown_socket(Socket socket);
bool set_reuseaddr(Socket socket);
bool set_broadcast(Socket socket);
bool set_recv_timeout(Socket socket, int milliseconds);

// WSAPoll on Windows, poll elsewhere. Returns the ready count, 0 on timeout or
// -1 on error.
int poll_sockets(pollfd* descriptors, int count, int timeout_ms);

// Non-loopback, up IPv4 addresses. Empty when there is no LAN interface.
std::vector<std::string> local_ipv4_addresses();

// True when a listener can be reopened. POSIX keeps the console rule: a
// non-loopback interface must be up, or loopback must exist when there is no
// other interface. Windows always has loopback.
bool network_ready();
std::string ipv4_text(const struct in_addr& address);

}  // namespace ps5h::net
