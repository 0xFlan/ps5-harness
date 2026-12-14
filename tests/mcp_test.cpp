// Host tests for the MCP stdio client. They use a local fixture process, so no
// network and no credentials are needed. The fixture path is argv[1] (the
// Makefile passes build/mcp_fixture with the platform suffix).

#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "ps5h/json.h"
#include "ps5h/mcp.h"

using namespace ps5h;

namespace {

std::string make_temp_dir() {
  char pattern[] = "/tmp/ps5h-mcp-gate-XXXXXX";
  char* made = ::mkdtemp(pattern);
  assert(made != nullptr);
  return std::string(made);
}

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
  std::printf("mcp_test: ok\n");
  return 0;
}
