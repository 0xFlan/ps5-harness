#if !defined(_WIN32)
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "ps5h/net.h"
#include "ps5h/permissions.h"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>

#include "ps5h/agent.h"
#include "ps5h/console_ui.h"
#include "ps5h/core.h"
#include "ps5h/json.h"
#include "ps5h/policy.h"
#include "ps5h/recall.h"
#include "ps5h/secrets.h"
#include "ps5h/server.h"
#include "ps5h/session.h"

using namespace ps5h;

namespace {

int free_port() {
  const net::Socket fd = ::socket(AF_INET, SOCK_STREAM, 0);
  assert(net::valid(fd));
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port = 0;
  assert(::bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof address) == 0);
  socklen_t length = sizeof address;
  assert(::getsockname(fd, reinterpret_cast<sockaddr*>(&address), &length) == 0);
  const int port = ntohs(address.sin_port);
  net::close_socket(fd);
  return port;
}

int free_udp_port() {
  const net::Socket fd = ::socket(AF_INET, SOCK_DGRAM, 0);
  assert(net::valid(fd));
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port = 0;
  assert(::bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof address) == 0);
  socklen_t length = sizeof address;
  assert(::getsockname(fd, reinterpret_cast<sockaddr*>(&address), &length) == 0);
  const int port = ntohs(address.sin_port);
  net::close_socket(fd);
  return port;
}

std::string udp_discover(int port) {
  const net::Socket fd = ::socket(AF_INET, SOCK_DGRAM, 0);
  assert(net::valid(fd));
  assert(net::set_recv_timeout(fd, 2000));
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port = htons(static_cast<unsigned short>(port));
  const std::string query = "PS5H_DISCOVER_V1\n";
  assert(::sendto(fd, query.data(), static_cast<int>(query.size()), 0,
                  reinterpret_cast<sockaddr*>(&address), sizeof address) ==
         static_cast<int>(query.size()));
  char buffer[4096];
  const ssize_t got = ::recv(fd, buffer, static_cast<int>(sizeof buffer), 0);
  net::close_socket(fd);
  assert(got > 0);
  return std::string(buffer, static_cast<std::size_t>(got));
}

std::string request(int port, const std::string& method, const std::string& path,
                    const std::string& token,
                    const std::string& body = std::string(),
                    bool tolerate_failure = false) {
  const net::Socket fd = ::socket(AF_INET, SOCK_STREAM, 0);
  assert(net::valid(fd));
  assert(net::set_recv_timeout(fd, 2000));
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port = htons(static_cast<unsigned short>(port));
  if (::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof address) != 0) {
    net::close_socket(fd);
    if (!tolerate_failure) assert(false);
    return std::string();
  }
  std::string head = method + " " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\n";
  if (!token.empty()) head += "Authorization: Bearer " + token + "\r\n";
  if (!body.empty()) {
    head += "Content-Type: application/json\r\nContent-Length: " +
            std::to_string(body.size()) + "\r\n";
  }
  head += "Connection: close\r\n\r\n";
  const ssize_t head_sent = ::send(fd, head.data(), static_cast<int>(head.size()), 0);
  if (head_sent != static_cast<ssize_t>(head.size())) {
    net::close_socket(fd);
    if (!tolerate_failure) assert(false);
    return std::string();
  }
  if (!body.empty()) {
    const ssize_t body_sent = ::send(fd, body.data(), static_cast<int>(body.size()), 0);
    if (body_sent != static_cast<ssize_t>(body.size())) {
      net::close_socket(fd);
      if (!tolerate_failure) assert(false);
      return std::string();
    }
  }
  std::string response;
  char buffer[4096];
  ssize_t got = 0;
  while ((got = ::recv(fd, buffer, static_cast<int>(sizeof buffer), 0)) > 0) {
    response.append(buffer, static_cast<std::size_t>(got));
  }
  net::close_socket(fd);
  if (got < 0 && !tolerate_failure) assert(false);
  return response;
}

std::string body_of(const std::string& response) {
  const std::size_t split = response.find("\r\n\r\n");
  assert(split != std::string::npos);
  return response.substr(split + 4);
}

int wait_for_server(int port) {
  for (int i = 0; i < 100; ++i) {
    const net::Socket fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (!net::valid(fd)) return -1;
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(static_cast<unsigned short>(port));
    const int result =
        ::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof address);
    net::close_socket(fd);
    if (result == 0) return 0;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  return -1;
}

int child_server(int port, int discovery_port, const std::string& token,
                 const std::string& network_gate, bool native_desktop = false,
                 bool local_runtime = true) {
#if defined(_WIN32)
  std::freopen("NUL", "w", stderr);
#else
  std::freopen("/dev/null", "w", stderr);
#endif
  assert(::setenv("PS5H_TEST_NETWORK_GATE", network_gate.c_str(), 1) == 0);
  ToolRegistry registry;
  ModelConfig config;
  config.base_url = "http://127.0.0.1:9/v1";
  config.model = "stub";
  // Exercise the raw compute proxy against this stub without starting a real
  // llama.cpp server. The endpoint is loopback-only, exactly as production.
  // The remote-only fixture leaves local_model false, like a console that was
  // started with an HTTPS endpoint and no local model.
  if (local_runtime) {
    config.local_model = true;
    config.local_model_path = "/tmp/compute-test.gguf";
    config.local_model_port = 9;
  }
  UrlPolicy policy;
  policy.https_only = false;
  policy.deny_private_ranges = false;
  HttpFn http = [](const HttpRequest& request) -> HttpResponse {
    std::string model = "stub";
    try {
      const Json body = Json::parse(request.body);
      model = body["model"].as_string("stub");
    } catch (...) {
    }
    HttpResponse response;
    // The automatic compute pool starts with compute-a. It is busy here, so
    // the agent must move on to compute-b without falling back to the provider.
    if (request.url.find("/api/compute/v1/chat/completions") !=
            std::string::npos &&
        request.url.find("127.0.0.1:81") != std::string::npos) {
      response.status = 409;
      response.body = "{\"ok\":false,\"error\":\"compute is busy\"}";
      return response;
    }
    response.status = 200;
    response.body =
        "{\"choices\":[{\"message\":{\"role\":\"assistant\",\"content\":"
        "\"hello from " + model +
        "\"}}],\"usage\":{\"prompt_tokens\":3,"
        "\"completion_tokens\":2,\"total_tokens\":5}}";
    return response;
  };
  LogFn quiet = [](const std::string&) {};
  RuntimeBudget budget;
  budget.workers = 1;
  Agent agent(config, http, registry,
              [](const std::string&) { return std::string(); }, quiet, quiet,
              policy, SecretSet{}, budget);
  AgentOptions options;
  options.max_steps = 2;
  options.system_prompt = "server test";
  ChatSession session;
  session.reset(options.system_prompt);
  session.context_chars = 8000;
  ActivityLog activity;
  ServerOptions server;
  server.port = port;
  server.discovery_port = discovery_port;
  server.token = token;
  server.build_id = "test";
  server.model = "stub";
  server.policy = policy;
  server.context_chars = 8000;
  // This fixture pins the transcript budget, so a model change must not
  // replace it. The model-driven path is covered by the desktop model test.
  server.context_chars_fixed = true;
  PermissionSettings permission_settings;
  permission_settings.workspace = "/tmp";
  permission_settings.mode = SandboxMode::WorkspaceWrite;
  permission_settings.approvals = ApprovalPolicy::Never;
  permission_settings.network = false;
  permission_settings.interactive = false;
  server.permissions = std::make_shared<PermissionManager>(permission_settings);
  const auto checkpoint_path =
      std::filesystem::temp_directory_path() /
      ("ps5h-server-checkpoints-" +
       std::to_string(static_cast<long long>(
           std::chrono::steady_clock::now().time_since_epoch().count())));
  std::filesystem::create_directories(checkpoint_path);
  const std::string checkpoint_dir = checkpoint_path.string();
  std::string checkpoint_error;
  PathGuard checkpoint_guard =
      PathGuard::from_roots({checkpoint_dir}, &checkpoint_error);
  assert(checkpoint_error.empty() && !checkpoint_guard.empty());
  server.checkpoints = std::make_shared<CheckpointManager>(checkpoint_dir,
                                                          checkpoint_guard);
  assert(server.checkpoints->valid());
  server.session_path = checkpoint_dir + "/session.json";
  // Saved conversations for the sidebar and for reopening. Seed one record
  // before the listener starts so the list route has a stable row.
  server.archive = std::make_shared<SessionArchive>(
      checkpoint_dir + "/sessions", server.permissions);
  server.resume_base_prompt = "server test";
  server.workspace_root = checkpoint_dir;
  server.read_guard = checkpoint_guard;
  {
    Json seed = Json::array();
    Json seeded_system = Json::object();
    seeded_system["role"] = "system";
    seeded_system["content"] = "server test";
    seed.push_back(seeded_system);
    Json seeded_user = Json::object();
    seeded_user["role"] = "user";
    seeded_user["content"] = "archived probe";
    seed.push_back(seeded_user);
    Json seeded_answer = Json::object();
    seeded_answer["role"] = "assistant";
    seeded_answer["content"] = "archived answer";
    seed.push_back(seeded_answer);
    std::string seed_error;
    assert(server.archive->save("sess-server-archive", seed, &seed_error,
                                checkpoint_dir));
  }
  server.native_desktop = native_desktop;
  server.http = http;
  server.share_compute = true;
  server.local_runtime_ready = local_runtime;
  // One console surface, as the harness creates for --serve.
  server.ui = std::make_shared<ConsoleUi>();
  // One LAN session mesh. The peer transport fails immediately, so the probe
  // path is exercised without touching a real network; /api/peer/ask still runs
  // a full turn against the model stub above.
  HttpFn peer_http = [](const HttpRequest& request) -> HttpResponse {
    HttpResponse response;
    const bool compute_a =
        request.url.find("http://127.0.0.1:81/api/node") != std::string::npos;
    const bool compute_b =
        request.url.find("http://127.0.0.1:82/api/node") != std::string::npos;
    if (compute_a || compute_b) {
      const std::string name = compute_a ? "compute-a" : "compute-b";
      const std::string model = compute_a ? "pool-a" : "pool-b";
      response.status = 200;
      response.body =
          "{\"ok\":true,\"service\":\"ps5-harness\",\"protocol\":2,"
          "\"node\":\"" + name +
          "\",\"platform\":\"linux\",\"build\":\"test\","
          "\"model\":\"remote\",\"busy\":false,\"compute\":true,"
          "\"compute_model\":\"" + model + "\"}";
      return response;
    }
    if (request.url.rfind("http://127.0.0.1:83/", 0) == 0) {
      if (request.method == "GET" &&
          request.url.find("http://127.0.0.1:83/api/node") != std::string::npos) {
        response.status = 200;
        response.body =
            "{\"ok\":true,\"service\":\"ps5-harness\",\"protocol\":2,"
            "\"node\":\"echo-peer\",\"platform\":\"linux\","
            "\"build\":\"test\",\"model\":\"echo-model\","
            "\"busy\":false,\"compute\":false,\"peer_turns\":true}";
        return response;
      }
      if (request.url.find("http://127.0.0.1:83/api/peer/ask") !=
          std::string::npos) {
        if (request.method != "POST") {
          response.status = 405;
          response.body = "{\"ok\":false,\"error\":\"method not allowed\"}";
          return response;
        }
        std::string authorization;
        for (const auto& header : request.headers) {
          if (header.first == "Authorization") authorization = header.second;
        }
        if (authorization != "Bearer echo-token-0123456789") {
          response.status = 401;
          response.body = "{\"ok\":false,\"error\":\"bad peer token\"}";
          return response;
        }
        Json payload;
        try {
          payload = Json::parse(request.body);
        } catch (...) {
          response.status = 400;
          response.body = "{\"ok\":false,\"error\":\"bad json\"}";
          return response;
        }
        const std::string task = payload["task"].as_string();
        if (task == "fail") {
          response.status = 500;
          response.body =
              "{\"ok\":false,\"error\":\"simulated peer failure\"}";
          return response;
        }
        const int timeout = static_cast<int>(
            payload["timeout_seconds"].as_number(0));
        Json reply = Json::object();
        reply["ok"] = true;
        reply["answer"] =
            "echo:" + task + ":timeout=" + std::to_string(timeout);
        reply["node"] = "echo-peer";
        reply["steps"] = 1;
        Json usage = Json::object();
        usage["total_tokens"] = 7;
        usage["steps"] = 1;
        reply["usage"] = usage;
        response.status = 200;
        response.body = reply.dump();
        return response;
      }
      response.status = 404;
      response.body = "{\"ok\":false,\"error\":\"not found\"}";
      return response;
    }
    response.error = "connection refused";
    return response;
  };
  PeerNode self;
  self.name = "test-node";
  self.platform = "test";
  self.build = "test";
  self.model = "stub";
  server.mesh = std::make_shared<PeerMesh>(peer_http, token, self);
  std::string link_error;
  assert(server.mesh->add_link(
      PeerLink{"offline", "http://127.0.0.1:1", "peer-token-0123456789"},
      &link_error));
  server.allow_peer_turns = true;
  return run_server(server, agent, session, options, registry, activity, quiet);
}

#if !defined(_WIN32)
void set_network_gate(const std::string& path, bool down) {
  if (down) {
    FILE* file = std::fopen(path.c_str(), "wb");
    assert(file != nullptr);
    assert(std::fputc('x', file) == 'x');
    std::fclose(file);
    return;
  }
  assert(::unlink(path.c_str()) == 0);
}

long long wait_for_generation(int port, const std::string& token,
                              long long previous, int timeout_ms = 10000) {
  const auto deadline = std::chrono::steady_clock::now() +
                        std::chrono::milliseconds(timeout_ms);
  while (std::chrono::steady_clock::now() < deadline) {
    const std::string response =
        request(port, "GET", "/api/health", token, std::string(), true);
    if (response.find("200 OK") != std::string::npos) {
      try {
        const Json health = Json::parse(body_of(response));
        const long long generation = health["listener_generation"].as_number();
        if (generation > previous) return generation;
      } catch (...) {
        // A partial response is expected across the close/rebind boundary.
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  assert(false);
  return previous;
}
#endif

}  // namespace

int main() {
  const int port = free_port();
  const int discovery_port = free_udp_port();
  const std::string token = "0123456789abcdef";
#if defined(_WIN32)
  const std::string network_gate =
      "ps5h-server-test-network-gate-" + std::to_string(::getpid());
  ::unlink(network_gate.c_str());
  std::thread server_thread([&]() {
    child_server(port, discovery_port, token, network_gate);
  });
#else
  const std::string network_gate =
      "/tmp/ps5h-server-test-network-gate-" + std::to_string(::getpid());
  ::unlink(network_gate.c_str());
  const pid_t child = ::fork();
  assert(child >= 0);
  if (child == 0) {
    _exit(child_server(port, discovery_port, token, network_gate));
  }
#endif
  assert(wait_for_server(port) == 0);

  const std::string page = request(port, "GET", "/", "");
  assert(page.find("200 OK") != std::string::npos);
  const std::string page_body = body_of(page);
  assert(page_body.find("PS5 Harness") != std::string::npos);
  assert(page_body.find("font-family:\"PS5 UI\"") != std::string::npos);
  assert(page_body.find("data:font/woff2;base64,") != std::string::npos);
  assert(page.find("font-src 'self' data:") != std::string::npos);
  // The workspace carries a keyboard/controller/touchpad/dictation input layer.
  assert(page_body.find("id=\"osk\"") != std::string::npos);
  assert(page_body.find("id=\"mic-button\"") != std::string::npos);
  assert(page_body.find("id=\"input-pill\"") != std::string::npos);
  // The composer has quick model and effort menus; the question-mark button
  // moved to the input pill so the composer keeps one actions row.
  assert(page_body.find("id=\"input-help-button\"") == std::string::npos);
  assert(page_body.find("id=\"model-menu-button\"") != std::string::npos);
  assert(page_body.find("id=\"effort-menu-button\"") != std::string::npos);
  assert(page_body.find("Reply budget") != std::string::npos);
  assert(page_body.find("id=\"approval\"") != std::string::npos);
  assert(page_body.find("id=\"approval-approve\"") != std::string::npos);
  assert(page_body.find("id=\"approval-deny\"") != std::string::npos);
  assert(page_body.find("/api/approval") != std::string::npos);
  assert(page_body.find("id=\"virtual-pointer\"") != std::string::npos);
  assert(page_body.find("navigator.getGamepads") != std::string::npos);
  assert(page_body.find("pad.touches") != std::string::npos);
  assert(page_body.find("SpeechRecognition") != std::string::npos);
  assert(page_body.find("Peer sessions") != std::string::npos);
  assert(page_body.find("/api/peers/probe") != std::string::npos);
  assert(page_body.find("id=\"show-peers\"") != std::string::npos);
  assert(page_body.find("Auto (LAN pool)") != std::string::npos);
  assert(page_body.find("start the node with --local-model") != std::string::npos);
  assert(page_body.find("id=\"panel-home\"") != std::string::npos);
  assert(page_body.find("id=\"panel-model\"") != std::string::npos);
  assert(page_body.find("Model &amp; provider") != std::string::npos);
  assert(page_body.find("id=\"model-reasoning\"") != std::string::npos);
  assert(page_body.find("/api/model") != std::string::npos);
  assert(page_body.find("id=\"access\"") != std::string::npos);
  assert(page_body.find("/api/access") != std::string::npos);
  assert(page_body.find("Home screen app") != std::string::npos);
  assert(page_body.find("/tile-icon.png") != std::string::npos);
  assert(page_body.find("id=\"reconnect\"") != std::string::npos);
  assert(page_body.find("Console connection lost") != std::string::npos);
  assert(page_body.find("id=\"reconnect-url\"") != std::string::npos);
  assert(page_body.find("If the console went to rest mode") != std::string::npos);
  assert(page_body.find("If the console was restarted") == std::string::npos);

  const std::string icon = request(port, "GET", "/tile-icon.png", "");
  assert(icon.find("200 OK") != std::string::npos);
  assert(icon.find("Content-Type: image/png") != std::string::npos);
  const std::string icon_body = body_of(icon);
  assert(icon_body.size() > 1000);
  assert(static_cast<unsigned char>(icon_body[0]) == 0x89);
  assert(icon_body.compare(1, 3, "PNG") == 0);

  const std::string unauth = request(port, "GET", "/api/state", "");
  assert(unauth.find("401 Unauthorized") != std::string::npos);

  const std::string discovery = request(port, "GET", "/.well-known/ps5h", "");
  assert(discovery.find("200 OK") != std::string::npos);
  const std::string discovery_body = body_of(discovery);
  assert(discovery_body.find(token) == std::string::npos);
  const Json discovery_json = Json::parse(discovery_body);
  assert(discovery_json["service"].as_string() == "ps5-harness");
  assert(discovery_json["protocol"].as_number() == 1);
  assert(discovery_json["http_port"].as_number() == port);
  assert(discovery_json["title_id"].as_string() == "HARN00001");
  assert(discovery_json["addresses"].is_array());
  assert(discovery_json["urls"].is_array());
  assert(discovery_json["node"].as_string() == "test-node");
  assert(discovery_json["platform"].as_string() == "test");
  assert(discovery_json["peers"].as_number() == 1);
  assert(discovery_json["peer_turns"].as_bool());

  const Json udp_json = Json::parse(udp_discover(discovery_port));
  assert(udp_json["service"].as_string() == "ps5-harness");
  assert(udp_json["http_port"].as_number() == port);
  assert(udp_json["build"].as_string() == "test");
  assert(udp_json["node"].as_string() == "test-node");

  const std::string node_reply = request(port, "GET", "/api/node", token);
  assert(node_reply.find("200 OK") != std::string::npos);
  const Json node_json = Json::parse(body_of(node_reply));
  assert(node_json["ok"].as_bool());
  assert(node_json["node"].as_string() == "test-node");
  assert(node_json["platform"].as_string() == "test");
  assert(node_json["protocol"].as_number() == 2);
  assert(node_json["peers"].as_number() == 1);
  assert(node_json["peer_turns"].as_bool());
  assert(node_json["compute"].as_bool());
  assert(node_json["compute_model"].as_string() == "stub");
  assert(node_json["urls"].is_array());

  const Json compute = Json::parse(body_of(request(port, "GET", "/api/compute", token)));
  assert(compute["ok"].as_bool());
  assert(compute["enabled"].as_bool());
  assert(compute["available"].as_bool());
  assert(compute["model"].as_string() == "stub");
  assert(compute["route"].as_string().empty());
  const std::string compute_unauth = request(
      port, "POST", "/api/compute/v1/chat/completions", "",
      "{\"messages\":[]}");
  assert(compute_unauth.find("401 Unauthorized") != std::string::npos);
  const std::string compute_reply = request(
      port, "POST", "/api/compute/v1/chat/completions", token,
      "{\"model\":\"stub\",\"messages\":[{\"role\":\"user\","
      "\"content\":\"raw compute\"}]}");
  assert(compute_reply.find("200 OK") != std::string::npos);
  const Json compute_reply_json = Json::parse(body_of(compute_reply));
  assert(compute_reply_json["choices"][0]["message"]["content"].as_string() ==
         "hello from stub");
  const std::string compute_stream = request(
      port, "POST", "/api/compute/v1/chat/completions", token,
      "{\"stream\":true,\"messages\":[]}");
  assert(compute_stream.find("400 Bad Request") != std::string::npos);

  const std::string peers_unauth = request(port, "GET", "/api/peers", "");
  assert(peers_unauth.find("401 Unauthorized") != std::string::npos);
  const std::string peers_reply = request(port, "GET", "/api/peers", token);
  assert(peers_reply.find("200 OK") != std::string::npos);
  const std::string peers_body = body_of(peers_reply);
  const Json peers_json = Json::parse(peers_body);
  assert(peers_json["ok"].as_bool());
  assert(peers_json["count"].as_number() == 1);
  assert(peers_json["self"]["name"].as_string() == "test-node");
  assert(peers_json["peers"][0]["name"].as_string() == "offline");
  assert(peers_body.find(token) == std::string::npos);
  assert(peers_body.find("peer-token-0123456789") == std::string::npos);

  const std::string probe_reply =
      request(port, "POST", "/api/peers/probe", token, "{}");
  assert(probe_reply.find("200 OK") != std::string::npos);
  const Json probe_json = Json::parse(body_of(probe_reply));
  assert(probe_json["peers"][0]["reachable"].as_bool(true) == false);
  assert(probe_json["peers"][0]["error"].as_string().find("connection refused") !=
         std::string::npos);

  // POST /api/peers/ask validates input, keeps peer tokens private, relays a
  // full turn to a named peer, clamps huge timeouts, and reports peer failure.
  assert(request(port, "POST", "/api/peers/ask", "", "{}")
             .find("401 Unauthorized") != std::string::npos);
  assert(request(port, "GET", "/api/peers/ask", token)
             .find("405 Method Not Allowed") != std::string::npos);
  assert(request(port, "POST", "/api/peers/ask", token, "{")
             .find("400 Bad Request") != std::string::npos);
  for (const char* bad : {
           "{}",
           "{\"peer\":\"auto\",\"task\":\"hi\"}",
           "{\"peer\":\"bad name\",\"task\":\"hi\"}",
           "{\"peer\":\"echo-peer\",\"task\":\"\"}",
       }) {
    const std::string reply =
        request(port, "POST", "/api/peers/ask", token, bad);
    assert(reply.find("400 Bad Request") != std::string::npos);
  }
  const std::string oversized_task(16001, 'a');
  assert(request(port, "POST", "/api/peers/ask", token,
                 "{\"peer\":\"echo-peer\",\"task\":\"" + oversized_task +
                     "\"}")
             .find("400 Bad Request") != std::string::npos);
  assert(request(port, "POST", "/api/peers/ask", token,
                 "{\"peer\":\"ghost\",\"task\":\"hi\"}")
             .find("404 Not Found") != std::string::npos);
  const std::string add_echo =
      request(port, "POST", "/api/peers", token,
              "{\"name\":\"echo-peer\",\"url\":\"http://127.0.0.1:83\","
              "\"token\":\"echo-token-0123456789\"}");
  assert(add_echo.find("200 OK") != std::string::npos);
  const std::string probe_echo =
      request(port, "POST", "/api/peers/probe", token, "{}");
  assert(probe_echo.find("200 OK") != std::string::npos);
  const Json probe_echo_json = Json::parse(body_of(probe_echo));
  bool echo_probed = false;
  for (const Json& peer : probe_echo_json["peers"].items()) {
    if (peer["name"].as_string() != "echo-peer") continue;
    echo_probed = peer["reachable"].as_bool(false) &&
                  !peer["compute"].as_bool(true);
  }
  assert(echo_probed);
  const std::string ask_ok = request(
      port, "POST", "/api/peers/ask", token,
      "{\"peer\":\"echo-peer\",\"task\":\"peer round trip\","
      "\"timeout_seconds\":30}");
  assert(ask_ok.find("200 OK") != std::string::npos);
  const std::string ask_ok_body = body_of(ask_ok);
  assert(ask_ok_body.find("echo-token-0123456789") == std::string::npos);
  const Json ask_ok_json = Json::parse(ask_ok_body);
  assert(ask_ok_json["ok"].as_bool(false));
  assert(ask_ok_json["peer"].as_string() == "echo-peer");
  assert(ask_ok_json["answer"].as_string() ==
         "echo:peer round trip:timeout=30");
  assert(ask_ok_json["usage"]["total_tokens"].as_number() == 7);
  assert(ask_ok_json["steps"].as_number() == 1);
  assert(ask_ok_json["elapsed_ms"].is_number());
  const std::string ask_clamped = request(
      port, "POST", "/api/peers/ask", token,
      "{\"peer\":\"echo-peer\",\"task\":\"clamp\","
      "\"timeout_seconds\":1e300}");
  assert(ask_clamped.find("200 OK") != std::string::npos);
  assert(Json::parse(body_of(ask_clamped))["answer"].as_string() ==
         "echo:clamp:timeout=2147483647");
  const std::string ask_failed = request(
      port, "POST", "/api/peers/ask", token,
      "{\"peer\":\"echo-peer\",\"task\":\"fail\","
      "\"timeout_seconds\":15}");
  assert(ask_failed.find("502 Bad Gateway") != std::string::npos);
  assert(body_of(ask_failed).find("echo-token-0123456789") ==
         std::string::npos);
  assert(Json::parse(body_of(ask_failed))["ok"].as_bool(true) == false);
  assert(request(port, "DELETE", "/api/peers?name=echo-peer", token)
             .find("200 OK") != std::string::npos);

  const std::string state = request(port, "GET", "/api/state", token);
  assert(state.find("200 OK") != std::string::npos);
  const Json state_json = Json::parse(body_of(state));
  assert(state_json["mode"].as_string() == "full");
  assert(state_json["tools"].is_array());
  assert(state_json["context"]["limit"].as_number() == 8000);
  assert(state_json["home_tile"].is_object());
  assert(state_json["sandbox"]["mode"].as_string() == "workspace-write");
  assert(state_json["sandbox"]["approval_policy"].as_string() == "never");
  assert(state_json["sandbox"]["network"].as_bool(true) == false);
  assert(!state_json["sandbox"]["backend"].as_string().empty());
  const Json approval_state = Json::parse(
      body_of(request(port, "GET", "/api/approval", token)));
  assert(approval_state["ok"].as_bool(false));
  assert(approval_state["pending"].is_null());

  // Runtime access switch. The page and the native windows change this same
  // policy, so a read-only choice takes effect on the next tool call.
  const std::string access_get = request(port, "GET", "/api/access", token);
  assert(access_get.find("200 OK") != std::string::npos);
  const Json access_get_json = Json::parse(body_of(access_get));
  assert(access_get_json["ok"].as_bool(false));
  assert(access_get_json["modes"].size() == 3);
  assert(access_get_json["approvals"].size() == 3);
  assert(access_get_json["status"]["mode"].as_string() == "workspace-write");
  const std::string access_no_confirm = request(
      port, "POST", "/api/access", token, "{\"sandbox\":\"full-access\"}");
  assert(access_no_confirm.find("400 Bad Request") != std::string::npos);
  assert(body_of(access_no_confirm).find("confirm=true") != std::string::npos);
  const std::string access_bad = request(
      port, "POST", "/api/access", token, "{\"sandbox\":\"root\"}");
  assert(access_bad.find("400 Bad Request") != std::string::npos);
  assert(body_of(access_bad).find("read-only") != std::string::npos);
  const std::string access_read_only = request(
      port, "POST", "/api/access", token,
      "{\"sandbox\":\"read-only\",\"approvals\":\"manual\"}");
  assert(access_read_only.find("200 OK") != std::string::npos);
  const Json access_read_only_json = Json::parse(body_of(access_read_only));
  assert(access_read_only_json["status"]["mode"].as_string() == "read-only");
  assert(access_read_only_json["status"]["approval_policy"].as_string() ==
         "manual");
  const Json state_access = Json::parse(
      body_of(request(port, "GET", "/api/state", token)));
  assert(state_access["sandbox"]["mode"].as_string() == "read-only");
  assert(state_access["sandbox"]["approval_policy"].as_string() == "manual");
  const std::string access_full = request(
      port, "POST", "/api/access", token,
      "{\"sandbox\":\"full-access\",\"confirm\":true}");
  assert(access_full.find("200 OK") != std::string::npos);
  assert(Json::parse(body_of(access_full))["status"]["mode"].as_string() ==
         "full-access");
  const std::string access_restore = request(
      port, "POST", "/api/access", token,
      "{\"sandbox\":\"workspace-write\",\"approvals\":\"never\"}");
  assert(access_restore.find("200 OK") != std::string::npos);
  assert(Json::parse(body_of(access_restore))["status"]["mode"].as_string() ==
         "workspace-write");
  assert(state_json["home_tile"]["title_id"].as_string() == "HARN00001");
  assert(state_json["home_tile"]["state"].as_string() == "pending");
  assert(state_json["home_tile"]["deeplink"].as_string() ==
         "http://127.0.0.1:" + std::to_string(port) + "/");

  const std::string health = request(port, "GET", "/api/health", token);
  assert(health.find("200 OK") != std::string::npos);
  const Json health_json = Json::parse(body_of(health));
  assert(health_json["ok"].as_bool());
  assert(health_json["home_tile"]["title_id"].as_string() == "HARN00001");
  const long long generation_before_resume =
      health_json["listener_generation"].as_number();
  assert(generation_before_resume == 1);

  const std::string model_get = request(port, "GET", "/api/model", token);
  assert(model_get.find("200 OK") != std::string::npos);
  const Json model_get_json = Json::parse(body_of(model_get));
  assert(model_get_json["ok"].as_bool());
  assert(model_get_json["local_runtime"].as_bool());
  assert(model_get_json["current"]["model"].as_string() == "stub");
  assert(model_get_json["presets"].is_array());
  assert(model_get_json["presets"].size() >= 5);
  assert(model_get_json["presets"][0]["base_url"].is_string());
  assert(model_get_json["presets"][0]["local"].as_bool(false));
  bool hermes_preset = false;
  for (const Json& preset : model_get_json["presets"].items()) {
    if (preset["id"].as_string() != "nous") continue;
    hermes_preset = true;
    assert(preset["model"].as_string() == "Hermes-4.3-36B");
    assert(preset["base_url"].as_string() ==
           "https://inference-api.nousresearch.com/v1");
    assert(preset["api_key_env"].as_string() == "NOUS_API_KEY");
  }
  assert(hermes_preset);
  assert(model_get_json["current"]["local"].as_bool(false));
  assert(model_get_json["current"]["reasoning_effort"].as_string().empty());
  assert(model_get_json["current"].dump().find("\"api_key\":") ==
         std::string::npos);

  const std::string model_bad = request(
      port, "POST", "/api/model", token,
      "{\"local\":false,\"base_url\":\"file:///tmp\",\"model\":\"bad\"}");
  assert(model_bad.find("400 Bad Request") != std::string::npos);
  assert(body_of(model_bad).find("URL policy") != std::string::npos);

  const std::string model_set = request(
      port, "POST", "/api/model", token,
      "{\"base_url\":\"http://127.0.0.1:9/v1\",\"model\":\"switched\","
      "\"temperature\":0.4,\"max_tokens\":64,"
      "\"reasoning_effort\":\"high\"}");
  assert(model_set.find("200 OK") != std::string::npos);
  const Json model_set_json = Json::parse(body_of(model_set));
  assert(model_set_json["ok"].as_bool());
  assert(model_set_json["current"]["model"].as_string() == "switched");
  assert(model_set_json["current"]["max_tokens"].as_number() == 64);
  assert(model_set_json["current"]["reasoning_effort"].as_string() == "high");

  const std::string model_reasoning_bad = request(
      port, "POST", "/api/model", token,
      "{\"reasoning_effort\":\"maximum\"}");
  assert(model_reasoning_bad.find("400 Bad Request") != std::string::npos);
  assert(body_of(model_reasoning_bad).find("none, minimal, low") !=
         std::string::npos);

  const std::string state_after_model = request(port, "GET", "/api/state", token);
  const Json state_after_model_json = Json::parse(body_of(state_after_model));
  assert(state_after_model_json["model"].as_string() == "switched");
  assert(state_after_model_json["provider"]["base_url"].as_string() ==
         "http://127.0.0.1:9/v1");
  assert(state_after_model_json["provider"]["reasoning_effort"].as_string() ==
         "high");

  // A model that publishes a large context, a large reply ceiling, a long
  // request timeout and the highest reasoning effort keeps every value. A
  // fixed clamp would cut one of them and this would fail by name.
  const std::string model_large = request(
      port, "POST", "/api/model", token,
      "{\"max_tokens\":131072,\"max_output_tokens\":131072,"
      "\"context_window\":1048576,\"request_timeout_seconds\":7200,"
      "\"reasoning_effort\":\"xhigh\"}");
  assert(model_large.find("200 OK") != std::string::npos);
  const Json model_large_json = Json::parse(body_of(model_large));
  assert(model_large_json["ok"].as_bool(false));
  assert(model_large_json["current"]["max_tokens"].as_number() == 131072);
  assert(model_large_json["current"]["max_output_tokens"].as_number() ==
         131072);
  assert(model_large_json["current"]["context_window"].as_number() ==
         1048576);
  assert(model_large_json["current"]["request_timeout_seconds"].as_number() ==
         7200);
  assert(model_large_json["current"]["reasoning_effort"].as_string() ==
         "xhigh");

  // Above the wire ceiling is refused with the field name, never reduced.
  const std::string model_too_large = request(
      port, "POST", "/api/model", token, "{\"max_tokens\":2147483648}");
  assert(model_too_large.find("400 Bad Request") != std::string::npos);
  assert(body_of(model_too_large).find("max_tokens") != std::string::npos);

  const std::string model_restore = request(
      port, "POST", "/api/model", token,
      "{\"max_tokens\":64,\"max_output_tokens\":0,\"context_window\":0,"
      "\"request_timeout_seconds\":0,\"reasoning_effort\":\"high\"}");
  assert(model_restore.find("200 OK") != std::string::npos);

  const std::string local_bad = request(
      port, "POST", "/api/model", token,
      "{\"local\":true,\"base_url\":\"http://192.168.4.100:8081/v1\","
      "\"local_model_path\":\"/data/homebrew/model.gguf\","
      "\"model\":\"bad-local\"}");
  assert(local_bad.find("400 Bad Request") != std::string::npos);
  assert(body_of(local_bad).find("local model endpoint") != std::string::npos);

  const std::string local_set = request(
      port, "POST", "/api/model", token,
      "{\"local\":true,\"base_url\":\"http://127.0.0.1:8081/v1\","
      "\"local_model_path\":\"/data/homebrew/model.gguf\","
      "\"model\":\"qwen3.5-0.8b\",\"api_key_env\":\"\"}");
  assert(local_set.find("200 OK") != std::string::npos);
  const Json local_set_json = Json::parse(body_of(local_set));
  assert(local_set_json["ok"].as_bool());
  assert(local_set_json["current"]["local"].as_bool(false));
  assert(local_set_json["current"]["base_url"].as_string() ==
         "http://127.0.0.1:8081/v1");

  const std::string local_restore = request(
      port, "POST", "/api/model", token,
      "{\"local\":false,\"base_url\":\"http://127.0.0.1:9/v1\","
      "\"model\":\"switched\",\"temperature\":0.4,\"max_tokens\":64}");
  assert(local_restore.find("200 OK") != std::string::npos);

  // The page's focus and the agent's surface are one state. A reported control
  // moves the surface's panel and focus; an unknown id is refused; and a
  // person's focus is not the agent driving.
  const std::string ui_initial = request(port, "GET", "/api/ui", token);
  assert(ui_initial.find("200 OK") != std::string::npos);
  assert(Json::parse(body_of(ui_initial))["panel"].as_string() == "activity");
  const std::string ui_focus =
      request(port, "POST", "/api/ui/focus", token, "{\"focus\":\"model:id\"}");
  assert(ui_focus.find("200 OK") != std::string::npos);
  const Json ui_focus_json = Json::parse(body_of(ui_focus));
  assert(ui_focus_json["ok"].as_bool(false));
  assert(ui_focus_json["panel"].as_string() == "model");
  assert(ui_focus_json["focus"].as_string() == "model:id");
  const std::string ui_unknown =
      request(port, "POST", "/api/ui/focus", token, "{\"focus\":\"nope\"}");
  assert(ui_unknown.find("400 Bad Request") != std::string::npos);
  const std::string ui_after = request(port, "GET", "/api/ui", token);
  const Json ui_after_json = Json::parse(body_of(ui_after));
  assert(ui_after_json["panel"].as_string() == "model");
  assert(ui_after_json["focus"].as_string() == "model:id");
  assert(ui_after_json["driving"].as_bool(true) == false);

  const Json compute_off = Json::parse(body_of(
      request(port, "GET", "/api/compute", token)));
  assert(compute_off["enabled"].as_bool(false) == false);

  const std::string chat = request(
      port, "POST", "/api/chat", token,
      "{\"message\":\"server round trip\"}");
  assert(chat.find("200 OK") != std::string::npos);
  const Json chat_json = Json::parse(body_of(chat));
  assert(chat_json["ok"].as_bool(false));
  assert(chat_json["answer"].as_string() == "hello from switched");
  assert(chat_json["usage"]["total_tokens"].as_number() == 5);

    const std::string history =
      request(port, "GET", "/api/history", token);
  assert(history.find("200 OK") != std::string::npos);
  const Json history_json = Json::parse(body_of(history));

  const std::string stream_turn =
      request(port, "POST", "/api/chat/stream", token,
              "{\"message\":\"stream round trip\"}");
  assert(stream_turn.find("200 OK") != std::string::npos);
  assert(stream_turn.find("Content-Type: text/event-stream") !=
         std::string::npos);
  assert(stream_turn.find("event: delta") != std::string::npos);
  assert(stream_turn.find("event: done") != std::string::npos);
  assert(stream_turn.find("hello from switched") != std::string::npos);
  const std::string cancel_reply =
      request(port, "POST", "/api/chat/cancel", token, "{}");
  assert(cancel_reply.find("200 OK") != std::string::npos);
  assert(Json::parse(body_of(cancel_reply))["cancelled"].as_bool(false));

  const std::string checkpoint_create =
      request(port, "POST", "/api/checkpoints", token, "{}");
  assert(checkpoint_create.find("200 OK") != std::string::npos);
  const Json checkpoint_json = Json::parse(body_of(checkpoint_create));
  const std::string checkpoint_id = checkpoint_json["id"].as_string();
  assert(!checkpoint_id.empty());
  const std::string checkpoint_list =
      request(port, "GET", "/api/checkpoints", token);
  assert(checkpoint_list.find("200 OK") != std::string::npos);
  assert(Json::parse(body_of(checkpoint_list))["checkpoints"].size() == 1);
  const std::string checkpoint_diff = request(
      port, "GET", "/api/checkpoints/diff?id=" + checkpoint_id, token);
  assert(checkpoint_diff.find("200 OK") != std::string::npos);
  assert(Json::parse(body_of(checkpoint_diff))["ok"].as_bool(false));
  const std::string checkpoint_rewind =
      request(port, "POST", "/api/checkpoints/rewind", token,
              "{\"id\":\"" + checkpoint_id + "\"}");
  assert(checkpoint_rewind.find("200 OK") != std::string::npos);

  const std::string fork_reply =
      request(port, "POST", "/api/session/fork", token, "{}");
  assert(fork_reply.find("200 OK") != std::string::npos);
  const Json fork_json = Json::parse(body_of(fork_reply));
  assert(!fork_json["id"].as_string().empty());
  assert(fork_json["messages"].as_number() > 0);
  const std::string session_search =
      request(port, "GET", "/api/session/search?q=server", token);
  assert(session_search.find("200 OK") != std::string::npos);
  const Json search_json = Json::parse(body_of(session_search));
  assert(search_json["matches"].size() > 0);
  assert(history_json["messages"].size() == 3);  // system, user, assistant

  // The sidebar lists saved conversations, and one can be reopened with its
  // stored turns. The list row carries the directory, user-turn count and
  // update time; the open reply carries the restored transcript.
  const std::string sessions_reply = request(port, "GET", "/api/sessions", token);
  assert(sessions_reply.find("200 OK") != std::string::npos);
  const Json sessions_json = Json::parse(body_of(sessions_reply));
  bool found_archive = false;
  std::string archived_cwd;
  for (const Json& row : sessions_json["sessions"].items()) {
    if (row["id"].as_string() != "sess-server-archive") continue;
    found_archive = true;
    archived_cwd = row["cwd"].as_string();
    assert(row["turns"].as_number() == 1);
    assert(row["updated"].as_number() > 0);
    assert(row["title"].as_string() == "archived probe");
    assert(!row["active"].as_bool(true));
  }
  assert(found_archive);
  assert(!archived_cwd.empty());
  const std::string open_reply =
      request(port, "POST", "/api/sessions/open", token,
              "{\"id\":\"sess-server-archive\"}");
  assert(open_reply.find("200 OK") != std::string::npos);
  const Json open_json = Json::parse(body_of(open_reply));
  assert(open_json["ok"].as_bool(false));
  assert(open_json["id"].as_string() == "sess-server-archive");
  assert(open_json["cwd"].as_string() == archived_cwd);
  assert(open_json["messages"].size() == 2);
  assert(open_json["messages"].items()[0]["content"].as_string() ==
         "archived probe");
  assert(open_json["messages"].items()[1]["content"].as_string() ==
         "archived answer");
  const std::string missing_open =
      request(port, "POST", "/api/sessions/open", token,
              "{\"id\":\"sess-not-there\"}");
  assert(missing_open.find("400") != std::string::npos);
  assert(missing_open.find("no saved session") != std::string::npos);

  // A turn after reopening is saved under the same id and increases its user
  // turn count. This is the write-back the native history rows rely on.
  // The native windows stream their turns, so use the same route here.
  const std::string reopened_turn =
      request(port, "POST", "/api/chat/stream", token,
              "{\"message\":\"after reopening\"}");
  assert(reopened_turn.find("200 OK") != std::string::npos);
  assert(reopened_turn.find("event: done") != std::string::npos);
  const Json sessions_after = Json::parse(
      body_of(request(port, "GET", "/api/sessions", token)));
  bool appended = false;
  for (const Json& row : sessions_after["sessions"].items()) {
    if (row["id"].as_string() != "sess-server-archive") continue;
    appended = row["turns"].as_number() == 2 && row["active"].as_bool(false);
  }
  assert(appended);

  // A peer session runs a full turn through the same agent and session as a
  // browser turn. The reply must name this node and carry the answer.
  const std::string peer_turn = request(
      port, "POST", "/api/peer/ask", token, "{\"task\":\"peer round trip\"}");
  assert(peer_turn.find("200 OK") != std::string::npos);
  const Json peer_turn_json = Json::parse(body_of(peer_turn));
  assert(peer_turn_json["ok"].as_bool(false));
  assert(peer_turn_json["answer"].as_string() == "hello from switched");
  assert(peer_turn_json["node"].as_string() == "test-node");
  assert(peer_turn_json["usage"]["total_tokens"].as_number() == 5);

  // Automatic LAN compute pool. Two reachable peers advertise shared compute;
  // the agent tries compute-a first, gets 409 because it is busy, and completes
  // on compute-b with compute-b's model. The route and stream endpoints both
  // work because a compute turn does not ask the proxy for SSE.
  const std::string add_a = request(
      port, "POST", "/api/peers", token,
      "{\"name\":\"compute-a\",\"url\":\"http://127.0.0.1:81\","
      "\"token\":\"compute-token-aaaaaaaa\"}");
  assert(add_a.find("200 OK") != std::string::npos);
  const std::string add_b = request(
      port, "POST", "/api/peers", token,
      "{\"name\":\"compute-b\",\"url\":\"http://127.0.0.1:82\","
      "\"token\":\"compute-token-bbbbbbbb\"}");
  assert(add_b.find("200 OK") != std::string::npos);
  const std::string auto_use =
      request(port, "POST", "/api/compute/use", token, "{\"peer\":\"auto\"}");
  assert(auto_use.find("200 OK") != std::string::npos);
  assert(auto_use.find("compute-token-") == std::string::npos);
  const Json auto_use_json = Json::parse(body_of(auto_use));
  assert(auto_use_json["ok"].as_bool(false));
  assert(auto_use_json["current"]["compute_peer"].as_string() == "auto");
  assert(auto_use_json["current"]["model"].as_string() == "pool-a");
  assert(auto_use_json["peers"].is_array());
  assert(auto_use_json["peers"].size() == 2);
  assert(auto_use_json["peers"].items()[0].as_string() == "compute-a");
  assert(auto_use_json["peers"].items()[1].as_string() == "compute-b");
  const Json auto_state = Json::parse(
      body_of(request(port, "GET", "/api/state", token)));
  assert(auto_state["provider"]["compute_peer"].as_string() == "auto");
  assert(auto_state["compute"]["route"].as_string() == "auto");

  const std::string auto_chat = request(
      port, "POST", "/api/chat", token, "{\"message\":\"pool fallback\"}");
  assert(auto_chat.find("200 OK") != std::string::npos);
  const Json auto_chat_json = Json::parse(body_of(auto_chat));
  assert(auto_chat_json["ok"].as_bool(false));
  assert(auto_chat_json["answer"].as_string() == "hello from pool-b");
  assert(auto_chat_json["usage"]["total_tokens"].as_number() == 5);

  const std::string auto_stream = request(
      port, "POST", "/api/chat/stream", token, "{\"message\":\"pool stream\"}");
  assert(auto_stream.find("200 OK") != std::string::npos);
  assert(auto_stream.find("event: delta") != std::string::npos);
  assert(auto_stream.find("event: done") != std::string::npos);
  assert(auto_stream.find("hello from pool-b") != std::string::npos);

  const std::string auto_off =
      request(port, "POST", "/api/compute/off", token, "{}");
  assert(auto_off.find("200 OK") != std::string::npos);
  const Json auto_off_json = Json::parse(body_of(auto_off));
  assert(auto_off_json["ok"].as_bool(false));
  assert(auto_off_json["current"]["compute_peer"].as_string().empty());
  assert(auto_off_json["current"]["model"].as_string() == "switched");

  // A single named peer route still uses that peer's token and model.
  const std::string single_use = request(
      port, "POST", "/api/compute/use", token, "{\"peer\":\"compute-b\"}");
  assert(single_use.find("200 OK") != std::string::npos);
  const Json single_use_json = Json::parse(body_of(single_use));
  assert(single_use_json["current"]["compute_peer"].as_string() == "compute-b");
  assert(single_use_json["current"]["model"].as_string() == "pool-b");
  const std::string single_chat = request(
      port, "POST", "/api/chat", token, "{\"message\":\"single peer\"}");
  assert(single_chat.find("200 OK") != std::string::npos);
  assert(Json::parse(body_of(single_chat))["answer"].as_string() ==
         "hello from pool-b");
  const std::string single_off =
      request(port, "POST", "/api/compute/off", token, "{}");
  assert(single_off.find("200 OK") != std::string::npos);
  assert(request(port, "DELETE", "/api/peers?name=compute-a", token)
             .find("200 OK") != std::string::npos);
  assert(request(port, "DELETE", "/api/peers?name=compute-b", token)
             .find("200 OK") != std::string::npos);

  const std::string unauth_shutdown =
      request(port, "POST", "/api/shutdown", "");
  assert(unauth_shutdown.find("401 Unauthorized") != std::string::npos);

  // Rest mode is a freeze, not a clean close. SIGCONT is one resume signal a
  // PS5 payload may receive; the server also watches the wall clock and the
  // non-loopback IPv4 address set. Hold the simulated network down across the
  // resume:
  // the old listeners must keep serving while the supervisor waits, the
  // generation must not advance until the network is back, and the bind must
  // then succeed. The gate is a test-only server.cpp hook. Windows has no
  // SIGCONT and no rest-mode freeze, so this leg runs on POSIX only.
#if !defined(_WIN32)
  set_network_gate(network_gate, true);
  assert(::kill(child, SIGCONT) == 0);
  std::this_thread::sleep_for(std::chrono::milliseconds(500));
  for (int i = 0; i < 8; ++i) {
    const std::string during =
        request(port, "GET", "/api/health", token, std::string(), true);
    assert(during.find("200 OK") != std::string::npos);
    const Json during_json = Json::parse(body_of(during));
    assert(during_json["listener_generation"].as_number() ==
           generation_before_resume);
    assert(Json::parse(udp_discover(discovery_port))["http_port"].as_number() ==
           port);
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
  }

  set_network_gate(network_gate, false);
  const long long generation_after_first =
      wait_for_generation(port, token, generation_before_resume);
  const std::string resumed = request(port, "GET", "/api/health", token);
  assert(resumed.find("200 OK") != std::string::npos);
  assert(Json::parse(body_of(resumed))["listener_generation"].as_number() ==
         generation_after_first);
  assert(Json::parse(udp_discover(discovery_port))["http_port"].as_number() == port);
  const std::string resumed_history = request(port, "GET", "/api/history", token);
  assert(resumed_history.find("200 OK") != std::string::npos);
  assert(Json::parse(body_of(resumed_history))["messages"].size() >= 5);

  // A second wake must not stay pinned behind the first attempt's retry. Keep
  // the network down while the signal arrives, then restore it and require a
  // second successful generation.
  set_network_gate(network_gate, true);
  assert(::kill(child, SIGCONT) == 0);
  std::this_thread::sleep_for(std::chrono::milliseconds(500));
  const std::string second_wake =
      request(port, "GET", "/api/health", token, std::string(), true);
  assert(second_wake.find("200 OK") != std::string::npos);
  assert(Json::parse(body_of(second_wake))["listener_generation"].as_number() ==
         generation_after_first);
  set_network_gate(network_gate, false);
  const long long generation_after_second =
      wait_for_generation(port, token, generation_after_first);
  assert(generation_after_second > generation_after_first);
#endif

  const std::string shutdown = request(port, "POST", "/api/shutdown", token);
  assert(shutdown.find("200 OK") != std::string::npos);
#if defined(_WIN32)
  server_thread.join();
#else
  int status = 0;
  bool exited = false;
  for (int i = 0; i < 50; ++i) {
    const pid_t result = ::waitpid(child, &status, WNOHANG);
    if (result == child) {
      exited = true;
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  assert(exited);
#endif

  // A desktop backend uses --desktop. It must keep the JSON API but refuse the
  // browser page and its assets, even on loopback.
  const int native_port = free_port();
  const int native_discovery_port = free_udp_port();
  const std::string native_token = "native-desktop-token-0123456789";
#if defined(_WIN32)
  std::thread native_thread([&]() {
    child_server(native_port, native_discovery_port, native_token, network_gate,
                 true);
  });
#else
  const pid_t native_child = ::fork();
  assert(native_child >= 0);
  if (native_child == 0) {
    _exit(child_server(native_port, native_discovery_port, native_token,
                       network_gate, true));
  }
#endif
  assert(wait_for_server(native_port) == 0);
  const std::string native_page = request(native_port, "GET", "/", "");
  assert(native_page.find("404 Not Found") != std::string::npos);
  assert(body_of(native_page).find("native desktop backend") != std::string::npos);
  assert(native_page.find("<!doctype html>") == std::string::npos);
  assert(request(native_port, "GET", "/tile-icon.png", "").find("404 Not Found") !=
         std::string::npos);
  assert(request(native_port, "GET", "/api/health", native_token)
             .find("200 OK") != std::string::npos);
  assert(request(native_port, "POST", "/api/shutdown", native_token)
             .find("200 OK") != std::string::npos);
#if defined(_WIN32)
  native_thread.join();
#else
  bool native_exited = false;
  for (int i = 0; i < 50; ++i) {
    const pid_t result = ::waitpid(native_child, &status, WNOHANG);
    if (result == native_child) {
      native_exited = true;
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  assert(native_exited);
#endif

  // A remote-only node has no local model runtime. It can still select any
  // approved remote endpoint and run a turn there. A runtime switch to the
  // on-console model is refused with a clear instruction instead of accepting
  // a loopback URL that nothing serves.
  const int remote_port = free_port();
  const int remote_discovery_port = free_udp_port();
  const std::string remote_token = "remote-only-token-0123456789";
#if defined(_WIN32)
  std::thread remote_thread([&]() {
    child_server(remote_port, remote_discovery_port, remote_token, network_gate,
                 false, false);
  });
#else
  const pid_t remote_child = ::fork();
  assert(remote_child >= 0);
  if (remote_child == 0) {
    _exit(child_server(remote_port, remote_discovery_port, remote_token,
                       network_gate, false, false));
  }
#endif
  assert(wait_for_server(remote_port) == 0);
  const Json remote_model = Json::parse(
      body_of(request(remote_port, "GET", "/api/model", remote_token)));
  assert(remote_model["ok"].as_bool(false));
  assert(!remote_model["local_runtime"].as_bool(true));
  assert(!remote_model["current"]["local"].as_bool(true));
  const std::string remote_local_switch = request(
      remote_port, "POST", "/api/model", remote_token,
      "{\"local\":true,\"base_url\":\"http://127.0.0.1:8081/v1\","
      "\"local_model_path\":\"/tmp/model.gguf\",\"model\":\"local\"}");
  assert(remote_local_switch.find("409 Conflict") != std::string::npos);
  assert(body_of(remote_local_switch).find("--local-model") != std::string::npos);
  const std::string remote_switch = request(
      remote_port, "POST", "/api/model", remote_token,
      "{\"local\":false,\"base_url\":\"http://127.0.0.1:9/v1\","
      "\"model\":\"remote-ok\"}");
  assert(remote_switch.find("200 OK") != std::string::npos);
  const Json remote_switched = Json::parse(body_of(remote_switch));
  assert(remote_switched["current"]["model"].as_string() == "remote-ok");
  assert(!remote_switched["current"]["local"].as_bool(true));
  const std::string remote_chat = request(
      remote_port, "POST", "/api/chat", remote_token,
      "{\"message\":\"remote endpoint turn\"}");
  assert(remote_chat.find("200 OK") != std::string::npos);
  assert(Json::parse(body_of(remote_chat))["answer"].as_string() ==
         "hello from remote-ok");
  assert(request(remote_port, "POST", "/api/shutdown", remote_token)
             .find("200 OK") != std::string::npos);
#if defined(_WIN32)
  remote_thread.join();
#else
  bool remote_exited = false;
  for (int i = 0; i < 50; ++i) {
    const pid_t result = ::waitpid(remote_child, &status, WNOHANG);
    if (result == remote_child) {
      remote_exited = true;
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  assert(remote_exited);
#endif
  std::printf("server_test: ok (port %d, native=%d, remote=%d)\n", port,
              native_port, remote_port);
  return 0;
}
