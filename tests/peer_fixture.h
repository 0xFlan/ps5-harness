#pragma once

// Test-only loopback peer for native control tests. It advertises shared
// compute on /api/node and answers /api/peer/ask with a deterministic echo.
// The server needs no external network and checks the configured peer token.

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>

#include "ps5h/json.h"
#include "ps5h/net.h"

namespace ps5h_test {

class PeerServer {
 public:
  PeerServer() = default;
  ~PeerServer() { stop(); }

  PeerServer(const PeerServer&) = delete;
  PeerServer& operator=(const PeerServer&) = delete;

  bool start() {
    if (thread_.joinable()) return true;
    ps5h::net::ensure();
    using ps5h::net::Socket;
    const Socket listener = ::socket(AF_INET, SOCK_STREAM, 0);
    if (!ps5h::net::valid(listener)) return false;
    if (!ps5h::net::set_reuseaddr(listener)) {
      ps5h::net::close_socket(listener);
      return false;
    }
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    if (::bind(listener, reinterpret_cast<sockaddr*>(&address),
               sizeof(address)) != 0) {
      ps5h::net::close_socket(listener);
      return false;
    }
    if (::listen(listener, 4) != 0) {
      ps5h::net::close_socket(listener);
      return false;
    }
#if defined(_WIN32)
    int length = static_cast<int>(sizeof(address));
#else
    socklen_t length = sizeof(address);
#endif
    if (::getsockname(listener, reinterpret_cast<sockaddr*>(&address),
                      &length) != 0) {
      ps5h::net::close_socket(listener);
      return false;
    }
    port_ = static_cast<int>(ntohs(address.sin_port));
    if (port_ <= 0) {
      ps5h::net::close_socket(listener);
      return false;
    }
    listen_.store(listener);
    stopped_.store(false);
    thread_ = std::thread([this, listener]() { serve(listener); });
    return true;
  }

  void stop() {
    stopped_.store(true);
    using ps5h::net::Socket;
    const Socket listener = listen_.exchange(ps5h::net::kInvalid);
    if (ps5h::net::valid(listener)) {
      ps5h::net::shutdown_socket(listener);
      ps5h::net::close_socket(listener);
    }
    if (thread_.joinable()) thread_.join();
  }

  int port() const { return port_; }

  std::string last_authorization() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return last_authorization_;
  }

  std::string last_task() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return last_task_;
  }

 private:
  static std::string lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) {
                     return static_cast<char>(std::tolower(c));
                   });
    return value;
  }

  static std::string trim(const std::string& value) {
    const std::size_t first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return std::string();
    const std::size_t last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
  }

  static bool send_all(ps5h::net::Socket socket, const std::string& data) {
    std::size_t offset = 0;
    while (offset < data.size()) {
#if defined(MSG_NOSIGNAL)
      const int flags = MSG_NOSIGNAL;
#else
      const int flags = 0;
#endif
      const int wrote = ::send(
          socket, data.data() + offset,
          static_cast<int>(data.size() - offset), flags);
      if (wrote <= 0) return false;
      offset += static_cast<std::size_t>(wrote);
    }
    return true;
  }

  static void respond(ps5h::net::Socket socket, int status,
                      const std::string& body) {
    const char* reason = status == 200   ? "OK"
                         : status == 400 ? "Bad Request"
                         : status == 401 ? "Unauthorized"
                         : status == 404 ? "Not Found"
                         : status == 405 ? "Method Not Allowed"
                                         : "Internal Server Error";
    const std::string reply =
        "HTTP/1.1 " + std::to_string(status) + " " + reason + "\r\n" +
        "Content-Type: application/json\r\nContent-Length: " +
        std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
    send_all(socket, reply);
  }

  void serve(ps5h::net::Socket listener) {
    while (!stopped_.load()) {
      sockaddr_in peer{};
#if defined(_WIN32)
      int peer_length = static_cast<int>(sizeof(peer));
#else
      socklen_t peer_length = sizeof(peer);
#endif
      const ps5h::net::Socket client =
          ::accept(listener, reinterpret_cast<sockaddr*>(&peer), &peer_length);
      if (!ps5h::net::valid(client)) {
        if (stopped_.load()) return;
        continue;
      }
#if defined(SO_NOSIGPIPE)
      const int one = 1;
      ::setsockopt(client, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
      ps5h::net::set_recv_timeout(client, 2000);
      handle(client);
      ps5h::net::close_socket(client);
    }
  }

  void handle(ps5h::net::Socket client) {
    std::string buffer;
    std::size_t header_end = std::string::npos;
    std::size_t content_length = 0;
    char chunk[4096];
    while (buffer.size() < 128u * 1024u) {
      const int got = ::recv(client, chunk, static_cast<int>(sizeof(chunk)), 0);
      if (got <= 0) break;
      buffer.append(chunk, static_cast<std::size_t>(got));
      if (header_end == std::string::npos) {
        header_end = buffer.find("\r\n\r\n");
        if (header_end != std::string::npos) {
          const std::string headers = buffer.substr(0, header_end);
          const std::string lowered = lower(headers);
          const std::size_t marker = lowered.find("content-length:");
          if (marker != std::string::npos) {
            const std::size_t line_end = lowered.find("\r\n", marker);
            const std::string value = trim(headers.substr(
                marker + 15,
                line_end == std::string::npos ? std::string::npos
                                              : line_end - marker - 15));
            content_length = static_cast<std::size_t>(std::strtoul(
                value.c_str(), nullptr, 10));
          }
        }
      }
      if (header_end != std::string::npos) {
        const std::size_t body_start = header_end + 4;
        if (buffer.size() >= body_start + content_length) break;
      }
    }
    if (header_end == std::string::npos) {
      respond(client, 400, "{\"ok\":false,\"error\":\"bad request\"}");
      return;
    }
    const std::string head = buffer.substr(0, header_end);
    const std::size_t first_line_end = head.find("\r\n");
    const std::string request_line =
        first_line_end == std::string::npos ? head : head.substr(0, first_line_end);
    const std::size_t first_space = request_line.find(' ');
    const std::size_t second_space =
        first_space == std::string::npos
            ? std::string::npos
            : request_line.find(' ', first_space + 1);
    if (first_space == std::string::npos || second_space == std::string::npos) {
      respond(client, 400, "{\"ok\":false,\"error\":\"bad request line\"}");
      return;
    }
    const std::string method = request_line.substr(0, first_space);
    std::string path = request_line.substr(
        first_space + 1, second_space - first_space - 1);
    const std::size_t query = path.find('?');
    if (query != std::string::npos) path.resize(query);
    const std::string body =
        buffer.substr(header_end + 4,
                      std::min(content_length, buffer.size() - header_end - 4));
    std::string authorization;
    std::size_t line_start = first_line_end == std::string::npos
                                 ? head.size()
                                 : first_line_end + 2;
    while (line_start < head.size()) {
      const std::size_t line_end = head.find("\r\n", line_start);
      const std::string line = head.substr(
          line_start, line_end == std::string::npos ? std::string::npos
                                                    : line_end - line_start);
      const std::size_t colon = line.find(':');
      if (colon != std::string::npos &&
          lower(trim(line.substr(0, colon))) == "authorization") {
        authorization = trim(line.substr(colon + 1));
      }
      if (line_end == std::string::npos) break;
      line_start = line_end + 2;
    }
    {
      std::lock_guard<std::mutex> lock(mutex_);
      last_authorization_ = authorization;
    }
    if (authorization != "Bearer peer-token-0123456789") {
      respond(client, 401, "{\"ok\":false,\"error\":\"bad peer token\"}");
      return;
    }
    if (path == "/api/node") {
      if (method != "GET") {
        respond(client, 405, "{\"ok\":false,\"error\":\"method not allowed\"}");
        return;
      }
      respond(client, 200,
              "{\"ok\":true,\"service\":\"ps5-harness\",\"protocol\":2,"
              "\"node\":\"stub-peer\",\"platform\":\"linux\","
              "\"build\":\"test\",\"model\":\"stub-peer-model\","
              "\"busy\":false,\"compute\":true,"
              "\"compute_model\":\"stub-peer-model\",\"peer_turns\":true}");
      return;
    }
    if (path == "/api/peer/ask") {
      if (method != "POST") {
        respond(client, 405, "{\"ok\":false,\"error\":\"method not allowed\"}");
        return;
      }
      ps5h::Json payload;
      try {
        payload = ps5h::Json::parse(body);
      } catch (...) {
        respond(client, 400, "{\"ok\":false,\"error\":\"bad json\"}");
        return;
      }
      const std::string task = payload["task"].as_string();
      {
        std::lock_guard<std::mutex> lock(mutex_);
        last_task_ = task;
      }
      if (task == "fail") {
        respond(client, 500, "{\"ok\":false,\"error\":\"simulated peer failure\"}");
        return;
      }
      ps5h::Json reply = ps5h::Json::object();
      reply["ok"] = true;
      reply["answer"] = "peer echo: " + task;
      reply["node"] = "stub-peer";
      reply["steps"] = 1;
      ps5h::Json usage = ps5h::Json::object();
      usage["total_tokens"] = 3;
      usage["steps"] = 1;
      reply["usage"] = usage;
      respond(client, 200, reply.dump());
      return;
    }
    respond(client, 404, "{\"ok\":false,\"error\":\"not found\"}");
  }

  int port_ = 0;
  std::atomic<ps5h::net::Socket> listen_{ps5h::net::kInvalid};
  std::atomic<bool> stopped_{false};
  mutable std::mutex mutex_;
  std::string last_authorization_;
  std::string last_task_;
  std::thread thread_;
};

}  // namespace ps5h_test
