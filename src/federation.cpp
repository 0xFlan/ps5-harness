#include "ps5h/federation.h"

#include "ps5h/model_limits.h"

#if !defined(_WIN32)
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "ps5h/net.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <utility>

#include "ps5h/policy.h"

namespace ps5h {
namespace {

constexpr int kProbeTimeoutSeconds = 4;
// A 20+ node LAN must stay light on a console. Probe a few links at a time
// instead of creating one thread per link; the link cap still bounds the work.
constexpr std::size_t kProbeWorkers = 8;
constexpr int kDefaultTurnTimeoutSeconds = 120;
constexpr int kMaxTurnTimeoutSeconds = kProtocolRequestTimeoutSeconds;

long long now_seconds() {
  return static_cast<long long>(std::time(nullptr));
}

bool has_control_or_space(const std::string& value) {
  for (unsigned char c : value) {
    if (std::iscntrl(c) != 0 || std::isspace(c) != 0) return true;
  }
  return false;
}

bool valid_token(const std::string& token) {
  return token.size() >= 16 && token.size() <= 512 &&
         !has_control_or_space(token);
}

std::string trim_slash(std::string origin) {
  while (!origin.empty() && origin.back() == '/') origin.pop_back();
  return origin;
}

std::string http_error_text(long status) {
  return "peer answered HTTP " + std::to_string(status);
}

std::string body_error(const Json& body, const std::string& fallback) {
  const std::string text = body["error"].as_string();
  return text.empty() ? fallback : clip(text, 300);
}

}  // namespace

std::string peer_platform() {
#if defined(PS5H_PS5_TARGET)
  return "ps5";
#elif defined(__APPLE__)
  return "macos";
#elif defined(_WIN32)
  return "windows";
#elif defined(__linux__)
  return "linux";
#else
  return "unknown";
#endif
}

bool valid_peer_name(const std::string& name) {
  if (name.empty() || name.size() > 40) return false;
  for (unsigned char c : name) {
    if (std::isalnum(c) == 0 && c != '.' && c != '_' && c != '-') return false;
  }
  return true;
}

bool valid_peer_origin(const std::string& origin, std::string* reason) {
  if (reason != nullptr) reason->clear();
  auto refuse = [reason](const std::string& text) {
    if (reason != nullptr) *reason = text;
    return false;
  };
  if (origin.empty() || origin.size() > 300) {
    return refuse("peer URL must be 1..300 characters");
  }
  if (has_control_or_space(origin)) {
    return refuse("peer URL must not contain spaces or control characters");
  }
  const std::size_t scheme_end = origin.find("://");
  if (scheme_end == std::string::npos || scheme_end == 0) {
    return refuse("peer URL is not an absolute URL");
  }
  const std::size_t authority_end = origin.find_first_of("/?#", scheme_end + 3);
  const std::string authority = origin.substr(
      scheme_end + 3, authority_end == std::string::npos
                          ? std::string::npos
                          : authority_end - (scheme_end + 3));
  if (authority.find('@') != std::string::npos) {
    return refuse("peer URL must not contain user info");
  }
  ParsedUrl parsed;
  if (!parse_url(origin, &parsed)) return refuse("peer URL is malformed");
  if (parsed.path != "/" || origin.find('?') != std::string::npos ||
      origin.find('#') != std::string::npos) {
    return refuse("peer URL must be an origin without a path, query or fragment");
  }
  if (parsed.port.empty()) {
    if (parsed.scheme != "https") {
      return refuse("cleartext peer URL must name an explicit port");
    }
  } else {
    char* end = nullptr;
    errno = 0;
    const unsigned long port = std::strtoul(parsed.port.c_str(), &end, 10);
    if (errno != 0 || end == parsed.port.c_str() || *end != '\0' || port == 0 ||
        port > 65535) {
      return refuse("peer URL port must be 1..65535");
    }
  }
  if (parsed.scheme == "https") return true;
  if (parsed.scheme != "http") {
    return refuse("peer URL scheme must be http or https");
  }
  if (parsed.host != "localhost" && !is_private_address(parsed.host)) {
    return refuse(
        "cleartext peer URL must use localhost or a private IPv4 address");
  }
  return true;
}

PeerMesh::PeerMesh(HttpFn http, std::string token, PeerNode self)
    : http_(std::move(http)), token_(std::move(token)), self_(std::move(self)) {
  if (!valid_peer_name(self_.name)) self_.name = "harness";
  if (self_.platform.empty()) self_.platform = peer_platform();
}

bool PeerMesh::add_link(const PeerLink& link, std::string* error) {
  auto fail = [error](const std::string& text) {
    if (error != nullptr) *error = text;
    return false;
  };
  if (!valid_peer_name(link.name)) {
    return fail("peer name must be 1..40 letters, digits, '.', '_' or '-'");
  }
  std::string reason;
  if (!valid_peer_origin(link.origin, &reason)) return fail(reason);
  if (!valid_token(link.token)) {
    return fail("peer token must be 16..512 characters without spaces");
  }
  const PeerLink normalized{link.name, trim_slash(link.origin), link.token};
  std::lock_guard<std::mutex> lock(mutex_);
  for (PeerLink& existing : links_) {
    if (existing.name == normalized.name) {
      existing = normalized;
      return true;
    }
  }
  if (links_.size() >= kMaxLinks) {
    return fail("the mesh already holds " + std::to_string(kMaxLinks) +
                " peers");
  }
  links_.push_back(normalized);
  return true;
}

bool PeerMesh::remove_link(const std::string& name) {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto before = links_.size();
  links_.erase(std::remove_if(links_.begin(), links_.end(),
                              [&name](const PeerLink& link) {
                                return link.name == name;
                              }),
               links_.end());
  status_.erase(std::remove_if(status_.begin(), status_.end(),
                               [&name](const std::pair<std::string, PeerStatus>& item) {
                                 return item.first == name;
                               }),
                status_.end());
  return links_.size() != before;
}

std::vector<PeerLink> PeerMesh::links() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return links_;
}

std::size_t PeerMesh::link_count() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return links_.size();
}

PeerLink PeerMesh::link_locked(const std::string& name) const {
  for (const PeerLink& link : links_) {
    if (link.name == name) return link;
  }
  return PeerLink{};
}

PeerLink PeerMesh::link(const std::string& name) const {
  std::lock_guard<std::mutex> lock(mutex_);
  return link_locked(name);
}

void PeerMesh::store_status(const std::string& name, const PeerStatus& status) {
  std::lock_guard<std::mutex> lock(mutex_);
  for (auto& item : status_) {
    if (item.first == name) {
      item.second = status;
      return;
    }
  }
  status_.emplace_back(name, status);
}

PeerMesh::Answer PeerMesh::probe(const PeerLink& link) const {
  Answer answer;
  answer.status.checked_at = now_seconds();
  HttpRequest request;
  request.method = "GET";
  request.url = link.origin + "/api/node";
  request.headers.emplace_back("Authorization", "Bearer " + link.token);
  request.headers.emplace_back("Accept", "application/json");
  request.timeout_seconds = kProbeTimeoutSeconds;
  request.max_body_bytes = 256u * 1024u;
  request.follow_redirects = false;

  HttpResponse response;
  try {
    response = http_(request);
  } catch (...) {
    answer.status.error = "peer request failed";
    return answer;
  }
  if (!response.error.empty()) {
    answer.status.error = "peer request failed: " + clip(response.error, 200);
    return answer;
  }
  if (response.status == 401 || response.status == 403) {
    answer.status.error = "peer rejected the token";
    return answer;
  }
  if (response.status != 200) {
    answer.status.error = http_error_text(response.status);
    return answer;
  }
  Json body;
  try {
    body = Json::parse(response.body);
  } catch (const JsonError& failure) {
    answer.status.error = std::string("peer sent invalid JSON: ") + failure.what();
    return answer;
  }
  if (!body.is_object()) {
    answer.status.error = "peer sent a non-object reply";
    return answer;
  }
  answer.document = body;
  answer.status.reachable = true;
  answer.status.platform = body["platform"].as_string();
  answer.status.build = body["build"].as_string();
  answer.status.model = body["model"].as_string();
  answer.status.busy = body["busy"].as_bool(false);
  answer.status.compute = body["compute"].as_bool(false);
  answer.status.compute_model = body["compute_model"].as_string();
  return answer;
}

std::vector<PeerCompute> PeerMesh::compute_candidates(LogFn log) {
  refresh(log);
  std::lock_guard<std::mutex> lock(mutex_);
  std::vector<PeerCompute> ready;
  std::vector<PeerCompute> busy;
  for (const PeerLink& link : links_) {
    const PeerStatus* found = nullptr;
    for (const auto& item : status_) {
      if (item.first == link.name) {
        found = &item.second;
        break;
      }
    }
    if (found == nullptr || !found->reachable || !found->compute) continue;
    PeerCompute candidate;
    candidate.link = link;
    candidate.model = found->compute_model;
    candidate.busy = found->busy;
    if (candidate.busy) {
      busy.push_back(std::move(candidate));
    } else {
      ready.push_back(std::move(candidate));
    }
  }
  ready.insert(ready.end(), busy.begin(), busy.end());
  return ready;
}

Json PeerMesh::node_info(const std::string& name, std::string* error) {
  const PeerLink target = link(name);
  if (target.name.empty()) {
    if (error != nullptr) *error = "unknown peer '" + name + "'";
    return Json();
  }
  const Answer answer = probe(target);
  store_status(name, answer.status);
  if (error != nullptr) *error = answer.status.error;
  return answer.document;
}

PeerAsk PeerMesh::ask(const std::string& name, const std::string& task,
                      int timeout_seconds) const {
  PeerAsk result;
  if (task.empty() || task.size() > kMaxTaskChars) {
    result.error = "task must be 1.." + std::to_string(kMaxTaskChars) + " bytes";
    return result;
  }
  const PeerLink target = link(name);
  if (target.name.empty()) {
    result.error = "unknown peer '" + name + "'";
    return result;
  }
  int timeout = timeout_seconds;
  if (timeout <= 0) timeout = kDefaultTurnTimeoutSeconds;
  timeout = std::max(5, std::min(timeout, kMaxTurnTimeoutSeconds));

  Json body = Json::object();
  body["task"] = task;
  body["timeout_seconds"] = timeout;

  HttpRequest request;
  request.method = "POST";
  request.url = target.origin + "/api/peer/ask";
  request.headers.emplace_back("Authorization", "Bearer " + target.token);
  request.headers.emplace_back("Content-Type", "application/json");
  request.headers.emplace_back("Accept", "application/json");
  request.body = body.dump();
  request.timeout_seconds = timeout;
  request.max_body_bytes = 1024u * 1024u;
  request.follow_redirects = false;

  const auto started = std::chrono::steady_clock::now();
  HttpResponse response;
  try {
    response = http_(request);
  } catch (...) {
    result.error = "peer request failed";
    return result;
  }
  result.elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now() - started)
                          .count();
  if (!response.error.empty()) {
    result.error = "peer request failed: " + clip(response.error, 200);
    return result;
  }
  if (response.status == 401 || response.status == 403) {
    result.error = "peer refused the turn (token rejected or turns disabled)";
    return result;
  }
  if (response.status == 409) {
    result.error = "peer session is busy with another turn";
    return result;
  }
  if (response.status == 404) {
    result.error = "peer does not expose /api/peer/ask (older build?)";
    return result;
  }
  if (response.status != 200) {
    result.error = http_error_text(response.status);
    return result;
  }
  Json reply;
  try {
    reply = Json::parse(response.body);
  } catch (const JsonError& failure) {
    result.error = std::string("peer sent invalid JSON: ") + failure.what();
    return result;
  }
  result.ok = reply["ok"].as_bool(false);
  result.answer = reply["answer"].as_string();
  result.steps = static_cast<int>(reply["usage"]["steps"].as_number(0));
  result.usage = reply["usage"];
  if (!result.ok) {
    result.error = body_error(reply, "peer turn did not finish");
  }
  return result;
}

Json PeerMesh::peers_json() const {
  std::lock_guard<std::mutex> lock(mutex_);
  Json out = Json::object();
  out["ok"] = true;
  Json self = Json::object();
  self["name"] = self_.name;
  self["platform"] = self_.platform;
  self["build"] = self_.build;
  self["model"] = self_.model;
  self["role"] = self_.role;
  out["self"] = self;
  out["count"] = static_cast<long long>(links_.size());
  out["limit"] = static_cast<long long>(kMaxLinks);
  out["turns"] = static_cast<bool>(local_ask_);
  Json peers = Json::array();
  const long long now = now_seconds();
  for (const PeerLink& link : links_) {
    Json item = Json::object();
    item["name"] = link.name;
    item["origin"] = link.origin;
    PeerStatus status;
    for (const auto& entry : status_) {
      if (entry.first == link.name) {
        status = entry.second;
        break;
      }
    }
    item["reachable"] = status.reachable;
    item["platform"] = status.platform;
    item["build"] = status.build;
    item["model"] = status.model;
    item["busy"] = status.busy;
    item["compute"] = status.compute;
    item["compute_model"] = status.compute_model;
    item["error"] = status.error;
    item["checked_at"] = status.checked_at;
    item["age_seconds"] = status.checked_at == 0 ? -1 : now - status.checked_at;
    peers.push_back(item);
  }
  out["peers"] = peers;
  return out;
}

void PeerMesh::refresh(LogFn log) {
  const std::vector<PeerLink> current = links();
  if (current.empty()) return;
  const std::size_t worker_count =
      std::min<std::size_t>(current.size(), kProbeWorkers);
  std::atomic<std::size_t> next{0};
  std::vector<std::thread> workers;
  workers.reserve(worker_count);
  for (std::size_t slot = 0; slot < worker_count; ++slot) {
    workers.emplace_back([this, &current, &next, log]() {
      while (true) {
        const std::size_t index = next.fetch_add(1);
        if (index >= current.size()) return;
        const PeerLink& link = current[index];
        const Answer answer = probe(link);
        store_status(link.name, answer.status);
        if (!answer.status.reachable && log) {
          log("peer " + link.name + " (" + link.origin + "): " +
              answer.status.error);
        }
      }
    });
  }
  for (std::thread& worker : workers) {
    if (worker.joinable()) worker.join();
  }
}

void PeerMesh::start_monitor(LogFn log) {
  stop_monitor();
  monitor_stop_.store(false);
  monitor_ = std::thread([this, log]() {
    while (!monitor_stop_.load()) {
      refresh(log);
      for (int tick = 0; tick < 100; ++tick) {
        if (monitor_stop_.load()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
      }
    }
  });
}

void PeerMesh::stop_monitor() {
  monitor_stop_.store(true);
  if (!monitor_.joinable()) return;
  if (monitor_.get_id() == std::this_thread::get_id()) {
    monitor_.detach();
  } else {
    monitor_.join();
  }
}

void PeerMesh::set_local_ask(LocalAskFn handler) {
  std::lock_guard<std::mutex> lock(mutex_);
  local_ask_ = std::move(handler);
}

Json PeerMesh::local_ask(const std::string& task, int* status) const {
  LocalAskFn handler;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    handler = local_ask_;
  }
  if (!handler) {
    if (status != nullptr) *status = 503;
    Json out = Json::object();
    out["ok"] = false;
    out["error"] = "remote turns are not available on this node";
    return out;
  }
  return handler(task, status);
}

Json PeerMesh::discover(int port, int timeout_ms) const {
  Json out = Json::object();
  Json nodes = Json::array();
  if (port < 1 || port > 65535) {
    out["ok"] = false;
    out["error"] = "discovery port must be 1..65535";
    out["nodes"] = nodes;
    return out;
  }
  timeout_ms = std::max(100, std::min(timeout_ms, 5000));
  const net::Socket fd = ::socket(AF_INET, SOCK_DGRAM, 0);
  if (!net::valid(fd)) {
    out["ok"] = false;
    out["error"] = "cannot open a discovery socket";
    out["nodes"] = nodes;
    return out;
  }
  net::set_broadcast(fd);
  const std::string query = "PS5H_DISCOVER_V1";

  auto send_to = [&](std::uint32_t address) {
    sockaddr_in target{};
    target.sin_family = AF_INET;
    target.sin_port = htons(static_cast<unsigned short>(port));
    target.sin_addr.s_addr = address;
    ::sendto(fd, query.data(), static_cast<int>(query.size()), 0,
             reinterpret_cast<sockaddr*>(&target), sizeof target);
  };
  send_to(htonl(INADDR_BROADCAST));

  // A limited broadcast is dropped by some access points and by networks that
  // put each client on its own segment. Also target each interface's subnet
  // broadcast so a PS5 on Wi-Fi and a laptop on Ethernet still meet. Windows
  // sends the limited broadcast on its default interface; that covers the
  // common one-LAN case without per-adapter netmask enumeration.
#if !defined(_WIN32)
  struct ifaddrs* interfaces = nullptr;
  if (::getifaddrs(&interfaces) == 0) {
    for (struct ifaddrs* it = interfaces; it != nullptr; it = it->ifa_next) {
      if (it->ifa_addr == nullptr || it->ifa_addr->sa_family != AF_INET) continue;
      if ((it->ifa_flags & IFF_UP) == 0 || (it->ifa_flags & IFF_BROADCAST) == 0) {
        continue;
      }
      const auto* address = reinterpret_cast<const sockaddr_in*>(it->ifa_addr);
      const auto* mask = reinterpret_cast<const sockaddr_in*>(it->ifa_netmask);
      if (mask == nullptr) continue;
      const std::uint32_t subnet =
          address->sin_addr.s_addr | ~mask->sin_addr.s_addr;
      if (subnet == address->sin_addr.s_addr) continue;
      send_to(subnet);
    }
    ::freeifaddrs(interfaces);
  }
#endif

  std::vector<std::string> seen;
  const auto deadline = std::chrono::steady_clock::now() +
                        std::chrono::milliseconds(timeout_ms);
  char buffer[8192];
  while (true) {
    const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                               deadline - std::chrono::steady_clock::now())
                               .count();
    if (remaining <= 0) break;
    pollfd descriptor{};
    descriptor.fd = fd;
    descriptor.events = POLLIN;
    const int ready = net::poll_sockets(
        &descriptor, 1, static_cast<int>(std::min<long long>(remaining, 250)));
    if (ready <= 0) continue;
    sockaddr_in from{};
    socklen_t from_length = sizeof from;
    const ssize_t got = ::recvfrom(fd, buffer, static_cast<int>(sizeof buffer - 1), 0,
                                   reinterpret_cast<sockaddr*>(&from), &from_length);
    if (got <= 0) continue;
    Json reply;
    try {
      reply = Json::parse(std::string(buffer, static_cast<std::size_t>(got)));
    } catch (const JsonError&) {
      continue;
    }
    if (reply["service"].as_string() != "ps5-harness") continue;
    const std::string node = reply["node"].as_string();
    const std::string build = reply["build"].as_string();
    std::string key = node + "|" + build;
    const Json& urls = reply["urls"];
    if (urls.is_array() && urls.size() > 0) key += "|" + urls[0].as_string();
    if (std::find(seen.begin(), seen.end(), key) != seen.end()) continue;
    seen.push_back(key);
    Json item = Json::object();
    item["node"] = node;
    item["platform"] = reply["platform"].as_string();
    item["build"] = build;
    item["title_id"] = reply["title_id"].as_string();
    item["http_port"] = reply["http_port"];
    item["https_port"] = reply["https_port"];
    item["urls"] = urls.is_array() ? urls : Json::array();
    item["addresses"] =
        reply["addresses"].is_array() ? reply["addresses"] : Json::array();
    item["self"] = !node.empty() && node == self_.name && build == self_.build;
    nodes.push_back(item);
  }
  net::close_socket(fd);
  out["ok"] = true;
  out["nodes"] = nodes;
  return out;
}

void register_peer_tools(ToolRegistry& registry, std::shared_ptr<PeerMesh> mesh) {
  if (!mesh) return;
  {
    Tool tool;
    tool.name = "peer_list";
    tool.description =
        "List the harness sessions on this LAN that this node knows, with their "
        "platform, build and whether they answer. A peer is another session on "
        "another machine; this tool only reads.";
    tool.parameters = Json::object();
    tool.parameters["type"] = "object";
    tool.parameters["properties"] = Json::object();
    tool.timeout_ms = 30000;
    std::shared_ptr<PeerMesh> shared = mesh;
    tool.handler = [shared](const Json&) -> Json {
      shared->refresh(nullptr);
      return shared->peers_json();
    };
    registry.add(std::move(tool));
  }
  {
    Tool tool;
    tool.name = "peer_ask";
    tool.description =
        "Hand a bounded task to the agent session running on another machine "
        "and return its answer. That session acts on its own files and screen "
        "under its own policy. Use peer_list first. Do not send secrets.";
    Json properties = Json::object();
    properties["peer"] = Json::object();
    properties["peer"]["type"] = "string";
    properties["peer"]["description"] = "Peer name from peer_list";
    properties["task"] = Json::object();
    properties["task"]["type"] = "string";
    properties["task"]["description"] = "The task for the remote session";
    properties["timeout_seconds"] = Json::object();
    properties["timeout_seconds"]["type"] = "number";
    properties["timeout_seconds"]["description"] =
        "How long to wait for the answer (default 120, maximum 600)";
    tool.parameters = Json::object();
    tool.parameters["type"] = "object";
    tool.parameters["properties"] = properties;
    tool.parameters["required"] = Json::array();
    tool.parameters["required"].push_back("peer");
    tool.parameters["required"].push_back("task");
    tool.timeout_ms = 620000;
    std::shared_ptr<PeerMesh> shared = mesh;
    tool.handler = [shared](const Json& arguments) -> Json {
      const std::string peer = arguments["peer"].as_string();
      const std::string task = arguments["task"].as_string();
      int timeout = 0;
      if (arguments["timeout_seconds"].is_number()) {
        timeout = static_cast<int>(arguments["timeout_seconds"].as_number());
      }
      const PeerAsk result = shared->ask(peer, task, timeout);
      Json out = Json::object();
      out["ok"] = result.ok;
      out["peer"] = peer;
      if (result.ok) {
        out["answer"] = result.answer;
      } else {
        out["error"] = result.error;
      }
      out["usage"] = result.usage;
      out["steps"] = result.steps;
      out["elapsed_ms"] = result.elapsed_ms;
      return out;
    };
    registry.add(std::move(tool));
  }
  {
    Tool tool;
    tool.name = "peer_discover";
    tool.description =
        "Find harness sessions on this LAN with a UDP broadcast. Returns "
        "candidates and their addresses only; joining one still needs its "
        "token in the config file.";
    Json properties = Json::object();
    properties["port"] = Json::object();
    properties["port"]["type"] = "number";
    properties["port"]["description"] = "Discovery port (default 8799)";
    properties["timeout_ms"] = Json::object();
    properties["timeout_ms"]["type"] = "number";
    properties["timeout_ms"]["description"] =
        "How long to listen (default 1500, maximum 5000)";
    tool.parameters = Json::object();
    tool.parameters["type"] = "object";
    tool.parameters["properties"] = properties;
    tool.timeout_ms = 15000;
    std::shared_ptr<PeerMesh> shared = mesh;
    tool.handler = [shared](const Json& arguments) -> Json {
      int port = 8799;
      if (arguments["port"].is_number()) {
        port = static_cast<int>(arguments["port"].as_number());
      }
      int timeout_ms = 1500;
      if (arguments["timeout_ms"].is_number()) {
        timeout_ms = static_cast<int>(arguments["timeout_ms"].as_number());
      }
      return shared->discover(port, timeout_ms);
    };
    registry.add(std::move(tool));
  }
}

}  // namespace ps5h
