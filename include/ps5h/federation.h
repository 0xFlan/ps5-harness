#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "ps5h/core.h"
#include "ps5h/json.h"

namespace ps5h {

// A harness session on the LAN. Every node speaks the same HTTP/JSON surface,
// so a PS5, a Mac, a PC and a Linux box can list each other and hand a bounded
// task to another session. The protocol has no platform-specific part; only the
// sockets that discover nodes are guarded by the host OS.
struct PeerNode {
  std::string name;
  std::string platform;  // ps5 | macos | windows | linux | unknown
  std::string build;
  std::string model;
  std::string role = "session";
};

// One link in the mesh. `token` is that node's serve token; it is never sent to
// a browser, returned by a tool or printed in a log.
struct PeerLink {
  std::string name;
  std::string origin;  // scheme://host:port, no path
  std::string token;
};

struct PeerStatus {
  bool reachable = false;
  std::string platform;
  std::string build;
  std::string model;
  bool busy = false;
  // The peer advertises only its own on-device model. A cloud provider key is
  // never shared, and a node without --share-compute reports false.
  bool compute = false;
  std::string compute_model;
  std::string error;
  long long checked_at = 0;
};

// A peer that currently advertises shared compute. The link carries its token
// for the process only; API replies never serialize this struct directly.
struct PeerCompute {
  PeerLink link;
  std::string model;
  bool busy = false;
};

struct PeerAsk {
  bool ok = false;
  std::string answer;
  std::string error;
  Json usage = Json::object();
  int steps = 0;
  long long elapsed_ms = 0;
};

std::string peer_platform();

// A peer name is a short label: letters, digits, '.', '_' and '-'.
bool valid_peer_name(const std::string& name);

// https accepts any host. http accepts only a literal private or loopback
// address with an explicit port, because a bearer token must not cross the
// public internet in cleartext. A path, query, fragment or user info is
// refused: the peer origin is an origin, not a URL.
bool valid_peer_origin(const std::string& origin, std::string* reason);

// The LAN session mesh. All methods are safe to call from the server threads
// and from tool handlers; a probe or a turn never holds the table lock.
class PeerMesh {
 public:
  static constexpr std::size_t kMaxLinks = 64;
  static constexpr std::size_t kMaxTaskChars = 16000;

  PeerMesh(HttpFn http, std::string token, PeerNode self);

  PeerNode self() const { return self_; }
  std::string token() const { return token_; }

  bool add_link(const PeerLink& link, std::string* error);
  bool remove_link(const std::string& name);
  std::vector<PeerLink> links() const;
  std::size_t link_count() const;
  PeerLink link(const std::string& name) const;

  // Live calls. Both return null/empty and set `error` on failure.
  Json node_info(const std::string& name, std::string* error);
  // Refresh the table and return reachable peers that advertise shared compute,
  // with non-busy peers first. No JSON or log line includes the link tokens.
  std::vector<PeerCompute> compute_candidates(LogFn log);
  PeerAsk ask(const std::string& name, const std::string& task,
              int timeout_seconds) const;

  // Cached liveness. `refresh` probes links with a small bounded worker pool so
  // a large LAN mesh stays light; `start_monitor` repeats it for the UI.
  Json peers_json() const;
  void refresh(LogFn log);
  void start_monitor(LogFn log);
  void stop_monitor();

  // The handler behind POST /api/peer/ask on this node. The server installs it
  // for the listener's lifetime; a command-line run leaves it empty.
  using LocalAskFn = std::function<Json(const std::string&, int*)>;
  void set_local_ask(LocalAskFn handler);
  Json local_ask(const std::string& task, int* status) const;

  // UDP broadcast discovery: sends the harness query to the LAN and collects
  // answers for at most `timeout_ms`. Replies are candidates only; a node joins
  // the mesh when its link is configured, because talking to it needs a token.
  Json discover(int port, int timeout_ms) const;

 private:
  struct Answer {
    Json document;
    PeerStatus status;
  };
  Answer probe(const PeerLink& link) const;
  void store_status(const std::string& name, const PeerStatus& status);
  PeerLink link_locked(const std::string& name) const;

  HttpFn http_;
  std::string token_;
  PeerNode self_;

  mutable std::mutex mutex_;
  std::vector<PeerLink> links_;
  std::vector<std::pair<std::string, PeerStatus>> status_;
  LocalAskFn local_ask_;

  std::atomic<bool> monitor_stop_{false};
  std::thread monitor_;
};

// Registers peer_list, peer_ask and peer_discover. `peer_ask` is a mutating
// tool: it makes another session act on its own machine, so plan mode removes
// it with the other write tools.
void register_peer_tools(ToolRegistry& registry, std::shared_ptr<PeerMesh> mesh);

}  // namespace ps5h
