// Host tests for the MCP stdio client. They use a local fixture process, so no
// network and no credentials are needed. The fixture path is argv[1] (the
// Makefile passes build/mcp_fixture with the platform suffix).

#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <cctype>
#include <chrono>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "ps5h/core.h"
#include "ps5h/json.h"
#include "ps5h/mcp.h"
#include "ps5h/net.h"
#include "ps5h/policy.h"

using namespace ps5h;

namespace {

std::string make_temp_dir() {
  char pattern[] = "/tmp/ps5h-mcp-gate-XXXXXX";
  char* made = ::mkdtemp(pattern);
  assert(made != nullptr);
  return std::string(made);
}

// A small HTTP/1.1 MCP fixture. It runs in the test process so the HTTP
// transport is exercised over a real socket and the Authorization header is
// observable without a second executable or a network dependency.
class HttpMcpFixture {
 public:
  HttpMcpFixture() {
    net::ensure();
    listener_ = ::socket(AF_INET, SOCK_STREAM, 0);
    assert(net::valid(listener_));
    net::set_reuseaddr(listener_);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    assert(::bind(listener_, reinterpret_cast<sockaddr*>(&address),
                  sizeof address) == 0);
    assert(::listen(listener_, 8) == 0);
    socklen_t length = sizeof address;
    assert(::getsockname(listener_, reinterpret_cast<sockaddr*>(&address),
                         &length) == 0);
    port_ = ntohs(address.sin_port);
    thread_ = std::thread([this] { serve(); });
  }

  ~HttpMcpFixture() {
    stopping_ = true;
    net::shutdown_socket(listener_);
    net::close_socket(listener_);
    if (thread_.joinable()) thread_.join();
  }

  int port() const { return port_; }

  std::string last_authorization() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return last_authorization_;
  }

  std::string last_session() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return last_session_;
  }

 private:
  void serve() {
    while (!stopping_) {
      sockaddr_in peer{};
      socklen_t peer_length = sizeof peer;
      const net::Socket fd =
          ::accept(listener_, reinterpret_cast<sockaddr*>(&peer), &peer_length);
      if (!net::valid(fd)) break;
      std::string request;
      char buffer[4096];
      std::size_t header_end = std::string::npos;
      while (header_end == std::string::npos) {
        const int got = ::recv(fd, buffer, sizeof buffer, 0);
        if (got <= 0) break;
        request.append(buffer, static_cast<std::size_t>(got));
        header_end = request.find("\r\n\r\n");
      }
      std::size_t content_length = 0;
      if (header_end != std::string::npos) {
        const std::string headers = request.substr(0, header_end);
        const std::string auth = header_value(headers, "authorization");
        const std::string session = header_value(headers, "mcp-session-id");
        {
          std::lock_guard<std::mutex> lock(mutex_);
          last_authorization_ = auth;
          last_session_ = session;
        }
        const std::string length = header_value(headers, "content-length");
        if (!length.empty()) content_length = std::strtoul(length.c_str(), nullptr, 10);
        while (request.size() < header_end + 4 + content_length) {
          const int got = ::recv(fd, buffer, sizeof buffer, 0);
          if (got <= 0) break;
          request.append(buffer, static_cast<std::size_t>(got));
        }
      }
      const std::string body = header_end == std::string::npos
                                   ? std::string()
                                   : request.substr(header_end + 4, content_length);
      respond(fd, body);
      net::close_socket(fd);
    }
  }

  static std::string header_value(const std::string& headers,
                                  const std::string& wanted) {
    std::size_t start = 0;
    while (start < headers.size()) {
      const std::size_t end = headers.find("\r\n", start);
      const std::string line = headers.substr(
          start, end == std::string::npos ? std::string::npos : end - start);
      const std::size_t colon = line.find(':');
      if (colon != std::string::npos) {
        std::string name = line.substr(0, colon);
        for (char& c : name) {
          c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        if (name == wanted) {
          std::string value = line.substr(colon + 1);
          while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) {
            value.erase(value.begin());
          }
          return value;
        }
      }
      if (end == std::string::npos) break;
      start = end + 2;
    }
    return std::string();
  }

  void respond(net::Socket fd, const std::string& body) {
    Json request;
    try {
      request = Json::parse(body);
    } catch (const JsonError&) {
      write_response(fd, 400, "application/json", "{}");
      return;
    }
    const std::string method = request["method"].as_string();
    if (method.empty()) {
      write_response(fd, 202, "application/json", "");
      return;
    }
    Json reply = Json::object();
    reply["jsonrpc"] = "2.0";
    reply["id"] = request["id"];
    if (method == "initialize") {
      reply["result"]["protocolVersion"] = "2024-11-05";
      reply["result"]["capabilities"]["tools"] = Json::object();
      reply["result"]["serverInfo"]["name"] = "http-fixture";
    } else if (method == "tools/list") {
      Json tool = Json::object();
      tool["name"] = "echo";
      tool["description"] = "Echo over HTTP.";
      tool["inputSchema"] = Json::parse(
          "{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\"}}}");
      reply["result"]["tools"].push_back(tool);
    } else if (method == "tools/call") {
      Json item = Json::object();
      item["type"] = "text";
      item["text"] = "http echo: " + request["params"]["arguments"]["text"].as_string();
      reply["result"]["content"].push_back(item);
      std::string sse = "event: message\ndata: " + reply.dump() + "\n\n";
      write_response(fd, 200, "text/event-stream", sse);
      return;
    } else {
      reply["error"]["code"] = -32601;
      reply["error"]["message"] = "method not found";
    }
    write_response(fd, 200, "application/json", reply.dump(),
                   method == "initialize" ? "Mcp-Session-Id: fixture-session\r\n"
                                          : std::string());
  }

  static void write_response(net::Socket fd, int status,
                             const std::string& type, const std::string& body,
                             const std::string& extra_headers = std::string()) {
    const std::string header =
        "HTTP/1.1 " + std::to_string(status) + " OK\r\n" +
        "Content-Type: " + type + "\r\nContent-Length: " +
        std::to_string(body.size()) + "\r\n" + extra_headers +
        "Connection: close\r\n\r\n";
    const std::string full = header + body;
    std::size_t sent = 0;
    while (sent < full.size()) {
      const int wrote = static_cast<int>(
          ::send(fd, full.data() + sent, static_cast<int>(full.size() - sent), 0));
      if (wrote <= 0) break;
      sent += static_cast<std::size_t>(wrote);
    }
  }

  net::Socket listener_ = net::kInvalid;
  int port_ = 0;
  std::atomic<bool> stopping_{false};
  std::thread thread_;
  mutable std::mutex mutex_;
  std::string last_authorization_;
  std::string last_session_;
};

bool file_exists(const std::string& path) {
  FILE* file = std::fopen(path.c_str(), "rb");
  if (file == nullptr) return false;
  std::fclose(file);
  return true;
}

const McpTool* find_tool(const std::vector<McpTool>& tools,
                         const std::string& name) {
  for (const McpTool& tool : tools) {
    if (tool.name == name) return &tool;
  }
  return nullptr;
}

void test_config() {
  std::vector<McpServerConfig> servers;
  std::string error;
  Json list = Json::parse(
      "[{\"name\":\"fixture\",\"command\":\"python3\","
      "\"args\":[\"-u\",\"server.py\"],\"env\":{\"MCP_TEST\":\"1\"},"
      "\"startup_timeout_ms\":2000,\"call_timeout_ms\":4000}]");
  assert(mcp_configs_from_json(list, &servers, &error));
  assert(servers.size() == 1);
  assert(servers[0].name == "fixture");
  assert(servers[0].args.size() == 2);
  assert(servers[0].env.at("MCP_TEST") == "1");
  assert(servers[0].startup_timeout_ms == 2000);
  assert(servers[0].call_timeout_ms == 4000);
  assert(servers[0].allowed_tools.empty());
  assert(servers[0].denied_tools.empty());

  Json filtered = Json::parse(
      "[{\"name\":\"filtered\",\"command\":\"x\","
      "\"allowed_tools\":[\"echo\",\"add\"],\"denied_tools\":[\"add\"]}]");
  assert(mcp_configs_from_json(filtered, &servers, &error));
  assert(servers[0].allowed_tools.size() == 2);
  assert(servers[0].denied_tools.size() == 1);

  assert(!mcp_configs_from_json(
      Json::parse("[{\"name\":\"x\",\"command\":\"c\","
                  "\"denied_tools\":[\"\"]}]"),
      &servers, &error));

  assert(mcp_configs_from_json(Json::array(), &servers, &error));
  assert(servers.empty());

  assert(!mcp_configs_from_json(Json::parse("[{\"name\":\"bad name\","
                                            "\"command\":\"x\"}]"),
                                &servers, &error));
  assert(!error.empty());
  assert(!mcp_configs_from_json(Json::parse("[{\"name\":\"x\","
                                            "\"command\":\"\"}]"),
                                &servers, &error));
  assert(!mcp_configs_from_json(Json::parse("[{\"name\":\"x\","
                                            "\"command\":\"c\","
                                            "\"call_timeout_ms\":10}]"),
                                &servers, &error));
  assert(!mcp_configs_from_json(Json::parse("{}"), &servers, &error));

  Json http = Json::parse(
      "[{\"name\":\"remote\",\"url\":\"https://example.com/mcp\","
      "\"auth_token_env\":\"MCP_TOKEN\",\"headers\":{\"X-Client\":\"ps5h\"}}]");
  assert(mcp_configs_from_json(http, &servers, &error));
  assert(servers[0].url == "https://example.com/mcp");
  assert(servers[0].command.empty());
  assert(servers[0].auth_token_env == "MCP_TOKEN");
  assert(servers[0].headers.size() == 1);
  assert(!mcp_configs_from_json(
      Json::parse("[{\"name\":\"x\",\"url\":\"ftp://example.com/mcp\"}]"),
      &servers, &error));
}

void test_discovery_and_calls(const std::string& fixture) {
  McpServerConfig config;
  config.name = "fixture";
  config.command = fixture;
  config.startup_timeout_ms = 5000;
  config.call_timeout_ms = 5000;

  auto client = std::make_shared<McpClient>(config);
  std::string error;
  assert(client->start(&error));
  assert(error.empty());
  assert(client->tools().size() == 3);

  const McpTool* echo = find_tool(client->tools(), "echo");
  assert(echo != nullptr);
  assert(echo->description == "Echo text back.");
  assert(echo->input_schema["type"].as_string() == "object");
  assert(echo->input_schema["properties"]["text"]["type"].as_string() ==
         "string");
  assert(echo->input_schema["required"][0].as_string() == "text");

  ToolRegistry registry;
  LogFn log = [](const std::string&) {};
  const std::size_t registered =
      register_mcp_tools(registry, {client}, log);
  assert(registered == 3);
  const Tool* tool = registry.find("mcp_fixture_echo");
  assert(tool != nullptr);
  assert(tool->parameters["properties"]["text"]["type"].as_string() ==
         "string");
  assert(tool->description.find("[mcp:fixture]") == 0);

  Json arguments = Json::object();
  arguments["text"] = "hello";
  Json result = tool->handler(arguments);
  assert(result["ok"].as_bool(false));
  assert(result["content"].as_string() == "echo: hello");

  const Tool* failing = registry.find("mcp_fixture_fail");
  assert(failing != nullptr);
  const Json failure = failing->handler(Json::object());
  assert(!failure["ok"].as_bool(true));
  assert(failure["error"].as_string() == "fixture tool error");
  assert(failure["server"].as_string() == "fixture");

  client->stop();

  // A filter applies to the server's own tool names. Deny wins over allow.
  McpServerConfig filtered = config;
  filtered.name = "filtered";
  filtered.allowed_tools = {"echo", "add"};
  filtered.denied_tools = {"add"};
  auto filtered_client = std::make_shared<McpClient>(filtered);
  assert(filtered_client->start(&error));
  assert(filtered_client->tools().size() == 1);
  assert(filtered_client->tools()[0].name == "echo");
  ToolRegistry filtered_registry;
  assert(register_mcp_tools(filtered_registry, {filtered_client}, log) == 1);
  assert(filtered_registry.find("mcp_filtered_echo") != nullptr);
  assert(filtered_registry.find("mcp_filtered_add") == nullptr);
  filtered_client->stop();
}

void test_timeout_and_recovery(const std::string& fixture) {
  McpServerConfig config;
  config.name = "slow";
  config.command = fixture;
  config.startup_timeout_ms = 5000;
  config.call_timeout_ms = 600;
  McpClient client(config);
  std::string error;
  assert(client.start(&error));

  const Json result = client.call_tool("slow", Json::object(), &error);
  assert(result.is_null());
  assert(error.find("did not answer tools/call") != std::string::npos);

  // The fixture answers the slow request after two seconds. Wait for it so the
  // next call is not stuck behind the sleeping server.
  std::this_thread::sleep_for(std::chrono::milliseconds(2100));
  Json arguments = Json::object();
  arguments["text"] = "after";
  error.clear();
  const Json echo = client.call_tool("echo", arguments, &error);
  assert(error.empty());
  assert(echo["content"][0]["text"].as_string() == "echo: after");
}

void test_dead_and_missing(const std::string& fixture) {
  McpServerConfig dead;
  dead.name = "dead";
  dead.command = fixture;
  dead.args = {"--die"};
  dead.startup_timeout_ms = 1500;
  McpClient dead_client(dead);
  std::string error;
  assert(!dead_client.start(&error));
  assert(!error.empty());
  assert(dead_client.tools().empty());

  McpServerConfig missing;
  missing.name = "missing";
  missing.command = "/nonexistent/ps5h-mcp-fixture";
  missing.startup_timeout_ms = 1500;
  McpClient missing_client(missing);
  error.clear();
  assert(!missing_client.start(&error));
  assert(error.find("cannot start") != std::string::npos);

  McpServerConfig hang;
  hang.name = "hang";
  hang.command = fixture;
  hang.args = {"--hang"};
  hang.startup_timeout_ms = 600;
  McpClient hang_client(hang);
  error.clear();
  assert(!hang_client.start(&error));
  assert(error.find("did not answer initialize") != std::string::npos);
}

void test_killed_after_discovery(const std::string& fixture) {
  McpServerConfig config;
  config.name = "killed";
  config.command = fixture;
  config.args = {"--die-after-init"};
  config.startup_timeout_ms = 3000;
  config.call_timeout_ms = 3000;
  McpClient client(config);
  std::string error;
  assert(client.start(&error));
  assert(client.tools().size() == 3);

  // The fixture exits after tools/list, so the next call must report the closed
  // server instead of waiting for the full timeout or crashing.
  std::this_thread::sleep_for(std::chrono::milliseconds(150));
  Json arguments = Json::object();
  arguments["text"] = "gone";
  const Json result = client.call_tool("echo", arguments, &error);
  assert(result.is_null());
  assert(error.find("server closed the connection") != std::string::npos ||
         error.find("cannot write") != std::string::npos);
}

void test_plan_mode_does_not_start(const std::string& fixture) {
  const std::string root = make_temp_dir();
  const std::string marker = root + "/started";
  McpServerConfig config;
  config.name = "marker";
  config.command = fixture;
  config.args = {"--marker", marker};
  config.startup_timeout_ms = 3000;

  std::vector<std::shared_ptr<McpClient>> clients;
  const std::size_t skipped =
      start_mcp_servers({config}, true, &clients, LogFn{});
  assert(skipped == 0);
  assert(clients.empty());
  assert(!file_exists(marker));  // no child process, so no marker file

  const std::size_t started =
      start_mcp_servers({config}, false, &clients, LogFn{});
  assert(started == 1);
  assert(clients.size() == 1);
  assert(file_exists(marker));
  assert(clients[0]->tools().size() == 3);
  clients.clear();
}

void test_plan_mode_gate() {
  ToolRegistry all;
  auto add = [&all](const std::string& name) {
    Tool tool;
    tool.name = name;
    tool.description = name;
    tool.handler = [](const Json&) { return Json("ok"); };
    all.add(std::move(tool));
  };
  add("fs_read");
  add("fs_write");
  add("mcp_fixture_echo");
  add("env_info");

  // The built-in write tool and the MCP tool must take the same branch. The
  // harness has no approval prompt and no shell tool, so plan mode is the only
  // gate; this is the filter main.cpp assigns to the registry.
  assert(!is_plan_mode_denied("fs_read"));
  assert(is_plan_mode_denied("fs_write"));
  assert(is_plan_mode_denied("mcp_fixture_echo"));
  assert(!is_plan_mode_denied("env_info"));

  const ToolRegistry kept = read_only_tools(all);
  assert(kept.tools().size() == 2);
  assert(kept.has("fs_read"));
  assert(kept.has("env_info"));
  assert(!kept.has("fs_write"));
  assert(!kept.has("mcp_fixture_echo"));
}

void test_plan_mode_name() {
  assert(is_mcp_tool_name("mcp_fixture_echo"));
  assert(!is_mcp_tool_name("fs_read"));
  assert(!is_mcp_tool_name("mcp_"));
}

void test_http_transport() {
  HttpMcpFixture fixture;
  McpServerConfig config;
  config.name = "http";
  config.url = "http://127.0.0.1:" + std::to_string(fixture.port()) + "/mcp";
  config.auth_token_env = "PS5H_MCP_HTTP_TOKEN";
  config.startup_timeout_ms = 3000;
  config.call_timeout_ms = 3000;
  config.headers.emplace_back("X-Client", "ps5h-test");
#if defined(_WIN32)
  _putenv_s("PS5H_MCP_HTTP_TOKEN", "test-token");
#else
  ::setenv("PS5H_MCP_HTTP_TOKEN", "test-token", 1);
#endif

  UrlPolicy policy;
  policy.https_only = false;
  policy.deny_private_ranges = false;
  McpClient client(config);
  client.set_runtime(make_http_client(), policy);
  std::string error;
  assert(client.start(&error));
  assert(error.empty());
  assert(client.tools().size() == 1);
  assert(fixture.last_authorization() == "Bearer test-token");
  assert(fixture.last_session() == "fixture-session");

  const Json echoed = client.call_tool("echo", Json::parse("{\"text\":\"hi\"}"), &error);
  assert(error.empty());
  assert(echoed["content"][0]["text"].as_string() == "http echo: hi");
  client.stop();

  // A strict policy refuses cleartext before a socket is opened.
  McpClient strict(config);
  strict.set_runtime(make_http_client(), UrlPolicy{});
  error.clear();
  assert(!strict.start(&error));
  assert(error.find("blocked by policy") != std::string::npos);

  // A closed endpoint must return a transport error, not a hang.
  config.url = "http://127.0.0.1:1/mcp";
  McpClient unreachable(config);
  unreachable.set_runtime(make_http_client(), policy);
  error.clear();
  assert(!unreachable.start(&error));
  assert(!error.empty());
}

void test_sampling(const std::string& fixture) {
  const std::string root = make_temp_dir();
  const std::string marker = root + "/sampling-answer.json";
  McpServerConfig config;
  config.name = "sampling";
  config.command = fixture;
  config.args = {"--sampling", "--sampling-marker", marker};
  config.startup_timeout_ms = 5000;
  config.call_timeout_ms = 5000;
  std::atomic<bool> called{false};
  McpClient client(config);
  client.set_sampler([&called](const Json& params) -> Json {
    called = true;
    assert(params["messages"].is_array());
    Json result = Json::object();
    result["role"] = "assistant";
    result["content"]["type"] = "text";
    result["content"]["text"] = "sampled answer";
    return result;
  });
  std::string error;
  assert(client.start(&error));
  // The fixture creates the marker before it writes it. Wait for the content,
  // not just the file, so a slow runner cannot read an empty marker.
  auto marker_text = [&marker]() {
    FILE* file = std::fopen(marker.c_str(), "rb");
    if (file == nullptr) return std::string();
    char buffer[4096];
    const std::size_t got = std::fread(buffer, 1, sizeof buffer - 1, file);
    std::fclose(file);
    return std::string(buffer, got);
  };
  for (int attempt = 0; attempt < 100; ++attempt) {
    if (marker_text().find("9001") != std::string::npos) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  assert(called.load());
  const std::string answer = marker_text();
  assert(answer.find("9001") != std::string::npos);
  assert(answer.find("sampled answer") != std::string::npos);
  client.stop();
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: mcp_test <fixture-executable>\n");
    return 2;
  }
  test_config();
  test_discovery_and_calls(argv[1]);
  test_timeout_and_recovery(argv[1]);
  test_dead_and_missing(argv[1]);
  test_killed_after_discovery(argv[1]);
  test_plan_mode_does_not_start(argv[1]);
  test_plan_mode_gate();
  test_plan_mode_name();
  test_http_transport();
  test_sampling(argv[1]);
  std::printf("mcp_test: ok\n");
  return 0;
}
