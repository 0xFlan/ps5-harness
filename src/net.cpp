#include "ps5h/net.h"

#include <algorithm>
#include <cstring>

#if defined(_WIN32)
#include <iphlpapi.h>
#else
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <unistd.h>
#endif

namespace ps5h::net {
namespace {

#if defined(_WIN32)
struct WinsockStart {
  WinsockStart() {
    WSADATA data{};
    if (WSAStartup(MAKEWORD(2, 2), &data) == 0) {
      std::atexit([] { WSACleanup(); });
    }
  }
};
const WinsockStart g_winsock_start;
#endif

}  // namespace

void ensure() {
#if defined(_WIN32)
  static const bool started = [] {
    WSADATA data{};
    return WSAStartup(MAKEWORD(2, 2), &data) == 0;
  }();
  (void)started;
#endif
}

bool valid(Socket socket) {
#if defined(_WIN32)
  return socket != INVALID_SOCKET;
#else
  return socket >= 0;
#endif
}

int last_error() {
#if defined(_WIN32)
  return WSAGetLastError();
#else
  return errno;
#endif
}

bool interrupted(int error) {
#if defined(_WIN32)
  return error == WSAEINTR;
#else
  return error == EINTR;
#endif
}

bool would_block(int error) {
#if defined(_WIN32)
  return error == WSAEWOULDBLOCK || error == WSAEINPROGRESS;
#else
  return error == EAGAIN || error == EWOULDBLOCK || error == EINPROGRESS;
#endif
}

bool aborted(int error) {
#if defined(_WIN32)
  return error == WSAECONNABORTED || error == WSAECONNRESET;
#else
  return error == ECONNABORTED || error == ECONNRESET;
#endif
}

void close_socket(Socket socket) {
  if (!valid(socket)) return;
#if defined(_WIN32)
  ::closesocket(socket);
#else
  ::close(socket);
#endif
}

void shutdown_socket(Socket socket) {
  if (!valid(socket)) return;
#if defined(_WIN32)
  ::shutdown(socket, SD_BOTH);
#else
  ::shutdown(socket, SHUT_RDWR);
#endif
}

bool set_reuseaddr(Socket socket) {
  int one = 1;
#if defined(_WIN32)
  return ::setsockopt(socket, SOL_SOCKET, SO_REUSEADDR,
                      reinterpret_cast<const char*>(&one),
                      static_cast<int>(sizeof one)) == 0;
#else
  return ::setsockopt(socket, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one) == 0;
#endif
}

bool set_broadcast(Socket socket) {
  int one = 1;
#if defined(_WIN32)
  return ::setsockopt(socket, SOL_SOCKET, SO_BROADCAST,
                      reinterpret_cast<const char*>(&one),
                      static_cast<int>(sizeof one)) == 0;
#else
  return ::setsockopt(socket, SOL_SOCKET, SO_BROADCAST, &one, sizeof one) == 0;
#endif
}

bool set_recv_timeout(Socket socket, int milliseconds) {
  if (milliseconds <= 0) return false;
#if defined(_WIN32)
  DWORD value = static_cast<DWORD>(milliseconds);
  return ::setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO,
                      reinterpret_cast<const char*>(&value),
                      static_cast<int>(sizeof value)) == 0;
#else
  timeval value{};
  value.tv_sec = milliseconds / 1000;
  value.tv_usec = (milliseconds % 1000) * 1000;
  return ::setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, &value, sizeof value) == 0;
#endif
}

int poll_sockets(pollfd* descriptors, int count, int timeout_ms) {
  if (count < 0) return -1;
#if defined(_WIN32)
  return ::WSAPoll(descriptors, static_cast<ULONG>(count), timeout_ms);
#else
  return ::poll(descriptors, static_cast<nfds_t>(count), timeout_ms);
#endif
}

std::string ipv4_text(const struct in_addr& address) {
  char text[INET_ADDRSTRLEN] = {};
#if defined(_WIN32)
  if (InetNtopA(AF_INET, &address, text, sizeof text) == nullptr) {
    return std::string();
  }
#else
  if (::inet_ntop(AF_INET, &address, text, sizeof text) == nullptr) {
    return std::string();
  }
#endif
  return std::string(text);
}

bool network_ready() {
#if defined(_WIN32)
  return true;
#else
  struct ifaddrs* interfaces = nullptr;
  if (::getifaddrs(&interfaces) != 0) return false;
  bool loopback = false;
  bool non_loopback = false;
  for (struct ifaddrs* it = interfaces; it != nullptr; it = it->ifa_next) {
    if (it->ifa_addr == nullptr || it->ifa_addr->sa_family != AF_INET) continue;
    if ((it->ifa_flags & IFF_LOOPBACK) != 0) {
      if ((it->ifa_flags & IFF_UP) != 0) loopback = true;
      continue;
    }
    non_loopback = true;
    if ((it->ifa_flags & IFF_UP) != 0) {
      ::freeifaddrs(interfaces);
      return true;
    }
  }
  ::freeifaddrs(interfaces);
  return !non_loopback && loopback;
#endif
}

std::vector<std::string> local_ipv4_addresses() {
  std::vector<std::string> addresses;
#if defined(_WIN32)
  ULONG size = 16 * 1024;
  std::vector<unsigned char> buffer(size);
  const ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                      GAA_FLAG_SKIP_DNS_SERVER;
  ULONG result = ERROR_BUFFER_OVERFLOW;
  for (int attempt = 0; attempt < 3; ++attempt) {
    result = GetAdaptersAddresses(AF_INET, flags, nullptr,
                                  reinterpret_cast<IP_ADAPTER_ADDRESSES*>(
                                      buffer.data()),
                                  &size);
    if (result != ERROR_BUFFER_OVERFLOW) break;
    buffer.resize(size);
  }
  if (result != NO_ERROR) return addresses;
  for (IP_ADAPTER_ADDRESSES* adapter =
           reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
       adapter != nullptr; adapter = adapter->Next) {
    if (adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
    if (adapter->OperStatus != IfOperStatusUp) continue;
    for (IP_ADAPTER_UNICAST_ADDRESS* unicast = adapter->FirstUnicastAddress;
         unicast != nullptr; unicast = unicast->Next) {
      if (unicast->Address.lpSockaddr == nullptr ||
          unicast->Address.lpSockaddr->sa_family != AF_INET) {
        continue;
      }
      const auto* address =
          reinterpret_cast<const sockaddr_in*>(unicast->Address.lpSockaddr);
      const std::string value = ipv4_text(address->sin_addr);
      if (value.empty() || value.rfind("127.", 0) == 0) continue;
      if (std::find(addresses.begin(), addresses.end(), value) ==
          addresses.end()) {
        addresses.push_back(value);
      }
    }
  }
#else
  struct ifaddrs* interfaces = nullptr;
  if (::getifaddrs(&interfaces) != 0) return addresses;
  for (struct ifaddrs* it = interfaces; it != nullptr; it = it->ifa_next) {
    if (it->ifa_addr == nullptr || it->ifa_addr->sa_family != AF_INET) continue;
    if ((it->ifa_flags & IFF_UP) == 0 || (it->ifa_flags & IFF_LOOPBACK) != 0) {
      continue;
    }
    const auto* address = reinterpret_cast<const sockaddr_in*>(it->ifa_addr);
    const std::string value = ipv4_text(address->sin_addr);
    if (value.empty()) continue;
    if (std::find(addresses.begin(), addresses.end(), value) ==
        addresses.end()) {
      addresses.push_back(value);
    }
  }
  ::freeifaddrs(interfaces);
#endif
  return addresses;
}

}  // namespace ps5h::net
