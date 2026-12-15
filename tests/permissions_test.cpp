// Enforcement tests for the sandbox and approval layer. These exercise the real
// shell runner and the agent's tool gate. They are not config-parser tests.
#include "ps5h/agent.h"
#include "ps5h/core.h"
#include "ps5h/permissions.h"
#include "ps5h/policy.h"
#include "ps5h/secrets.h"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <thread>

#if !defined(_WIN32)
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

using namespace ps5h;

namespace {

std::string temp_dir() {
#if defined(_WIN32)
  const char* base = std::getenv("TEMP");
  std::string path = std::string(base == nullptr ? "." : base) + "/ps5h-perm-" +
                     std::to_string(static_cast<long long>(
                         std::chrono::steady_clock::now().time_since_epoch().count()));
  std::filesystem::create_directories(path);
  return path;
#else
  char pattern[] = "/tmp/ps5h-permissions-XXXXXX";
  char* made = ::mkdtemp(pattern);
  assert(made != nullptr);
  return std::string(made);
#endif
}

bool file_exists(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  return file.good();
}

bool file_contains(const std::string& path, const std::string& text) {
  std::ifstream file(path, std::ios::binary);
  if (!file.good()) return false;
  std::string body((std::istreambuf_iterator<char>(file)),
                   std::istreambuf_iterator<char>());
  return body.find(text) != std::string::npos;
}

std::string quote(const std::string& value) {
  std::string out = "'";
  for (char c : value) {
    if (c == '\'') out += "'\\''";
    else out.push_back(c);
  }
  out.push_back('\'');
  return out;
}

PermissionSettings settings_for(const std::string& workspace, SandboxMode mode,
                                bool network = false) {
  PermissionSettings settings;
  settings.workspace = workspace;
  settings.mode = mode;
  settings.approvals = ApprovalPolicy::Never;
  settings.network = network;
  settings.interactive = false;
  settings.approval_timeout_ms = 250;
  return settings;
}

bool wait_for_pending(PermissionManager& permissions, int millis = 2000) {
  const auto deadline = std::chrono::steady_clock::now() +
                        std::chrono::milliseconds(millis);
  while (std::chrono::steady_clock::now() < deadline) {
    if (permissions.pending_approval().is_object()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return false;
}

void test_sandbox_modes() {
  const std::string root = temp_dir();
  const std::string workspace = root + "/ws";
  std::filesystem::create_directories(workspace);
  const std::string inside = workspace + "/inside.txt";
  const std::string outside = root + "/outside.txt";
  const std::string secret = root + "/secret.txt";
  {
    std::ofstream file(secret);
    file << "outside-secret";
  }

  if (!platform_has_sandbox()) {
    // The refusal must be explicit on a platform with no backend. This is the
    // honest degradation path, not a silent success.
    PermissionManager read_only(settings_for(workspace, SandboxMode::ReadOnly));
    const Json result = read_only.run_shell("echo x", workspace, 5);
    assert(!result["ok"].as_bool(true));
    assert(result["blocked"].as_bool(false));
    assert(result["error"].as_string().find("sandbox") != std::string::npos);
  } else {
    PermissionManager read_only(settings_for(workspace, SandboxMode::ReadOnly));
    Json result = read_only.run_shell("printf x > " + quote(inside), workspace, 5);
    assert(!result["ok"].as_bool(true));
    assert(!file_exists(inside));
    assert(result["exit_code"].as_number(0) != 0);

    result = read_only.run_shell("cat " + quote(secret), workspace, 5);
    assert(!result["ok"].as_bool(true));
    assert(result["output"].as_string().find("outside-secret") == std::string::npos);

    PermissionManager workspace_write(
        settings_for(workspace, SandboxMode::WorkspaceWrite));
    result = workspace_write.run_shell("printf inside > " + quote(inside),
                                       workspace, 5);
    assert(result["ok"].as_bool(false));
    assert(file_contains(inside, "inside"));
    result = workspace_write.run_shell("printf outside > " + quote(outside),
                                       workspace, 5);
    assert(!result["ok"].as_bool(true));
    assert(!file_exists(outside));

    result = workspace_write.run_shell(
        "curl -sS --max-time 1 https://example.com", workspace, 5);
    assert(!result["ok"].as_bool(true));
    assert(result["blocked"].as_bool(false));
    assert(result["error"].as_string().find("network is disabled") !=
           std::string::npos);

    // Full access is explicit and must permit writes outside the workspace.
    PermissionManager full(settings_for(workspace, SandboxMode::FullAccess));
    result = full.run_shell("printf outside > " + quote(outside), workspace, 5);
    assert(result["ok"].as_bool(false));
    assert(file_contains(outside, "outside"));
  }

  std::filesystem::remove_all(root);
}

void test_smart_approval_classifies() {
  assert(!shell_command_is_risky("ls"));
  assert(shell_command_is_risky("rm -rf build"));
  if (!platform_has_sandbox()) return;
  PermissionSettings settings = settings_for(".", SandboxMode::WorkspaceWrite);
  settings.approvals = ApprovalPolicy::Smart;
  PermissionManager permissions(settings);
  ApprovalDecision safe = permissions.authorize_tool(
      "shell", Json::parse("{\"command\":\"ls\"}"));
  assert(safe.allowed);
  ApprovalDecision risky = permissions.authorize_tool(
      "shell", Json::parse("{\"command\":\"rm -rf build\"}"));
  assert(!risky.allowed);
  assert(risky.reason.find("non-interactive") != std::string::npos);
}

void test_read_only_denies_mutating_tool() {
  PermissionSettings settings = settings_for(".", SandboxMode::ReadOnly);
  PermissionManager permissions(settings);
  const ApprovalDecision decision = permissions.authorize_tool(
      "fs_write", Json::parse("{\"path\":\"./x\",\"content\":\"x\"}"));
  assert(!decision.allowed);
  assert(decision.reason.find("read-only") != std::string::npos);
  assert(is_mutating_tool("skill_save"));
  assert(is_plan_mode_denied("skill_save"));
  for (const char* name : {"skill_save", "image_generate", "speech_generate",
                           "session_archive", "subagent_resume"}) {
    const ApprovalDecision gate = permissions.authorize_tool(name, Json::object());
    assert(!gate.allowed);
    assert(gate.reason.find("read-only") != std::string::npos);
  }
}

void test_live_mode_switch() {
  const std::string root = temp_dir();
  PermissionSettings settings = settings_for(root, SandboxMode::WorkspaceWrite);
  PermissionManager permissions(settings);
  const Json write = Json::parse("{\"path\":\"x\",\"content\":\"x\"}");
  assert(permissions.authorize_tool("fs_write", write).allowed);
  permissions.set_mode(SandboxMode::ReadOnly);
  assert(permissions.mode() == SandboxMode::ReadOnly);
  assert(!permissions.authorize_tool("fs_write", write).allowed);
  permissions.set_approvals(ApprovalPolicy::Manual);
  assert(permissions.approvals() == ApprovalPolicy::Manual);
  assert(permissions.status()["mode"].as_string() == "read-only");
  assert(permissions.status()["approval_policy"].as_string() == "manual");
  permissions.set_approvals(ApprovalPolicy::Never);
  permissions.set_mode(SandboxMode::FullAccess);
  assert(permissions.authorize_tool("fs_write", write).allowed);
  std::filesystem::remove_all(root);
}

void test_network_tools_follow_policy() {
  PermissionSettings settings = settings_for(".", SandboxMode::WorkspaceWrite, false);
  PermissionManager offline(settings);
  const ApprovalDecision blocked = offline.authorize_tool(
      "http_get", Json::parse("{\"url\":\"https://example.com\"}"));
  assert(!blocked.allowed);
  assert(blocked.reason.find("network is disabled") != std::string::npos);
  for (const char* name : {"web_search", "browser_open", "browser_find",
                           "browser_links", "media_transcribe", "media_vision",
                           "image_generate", "speech_generate"}) {
    const ApprovalDecision gate = offline.authorize_tool(name, Json::object());
    assert(!gate.allowed);
    assert(gate.reason.find("network is disabled") != std::string::npos);
  }

  settings.network = true;
  settings.mode = SandboxMode::ReadOnly;
  PermissionManager online(settings);
  assert(online.authorize_tool(
             "http_get", Json::parse("{\"url\":\"https://example.com\"}"))
             .allowed);
  assert(!online.authorize_tool(
              "download", Json::parse("{\"url\":\"https://example.com\"}"))
              .allowed);
  assert(!online.authorize_tool("checkpoint_create", Json::object()).allowed);
  assert(!online.authorize_tool("checkpoint_rewind", Json::object()).allowed);
  assert(!online.authorize_tool("session_fork", Json::object()).allowed);
}

void test_denied_and_timed_out_approvals() {
  PermissionSettings settings = settings_for(".", SandboxMode::WorkspaceWrite);
  settings.approvals = ApprovalPolicy::Manual;
  settings.interactive = true;
  settings.approval_timeout_ms = 120;

  PermissionManager denied(settings);
  ApprovalDecision denied_decision;
  std::thread denied_worker([&denied, &denied_decision] {
    denied_decision = denied.authorize_tool(
        "fs_write", Json::parse("{\"path\":\"./denied\",\"content\":\"x\"}"));
  });
  assert(wait_for_pending(denied));
  const Json pending = denied.pending_approval();
  assert(denied.resolve_approval(pending["id"].as_string(), false, "no"));
  denied_worker.join();
  assert(!denied_decision.allowed);
  assert(denied_decision.prompted);

  PermissionManager timed(settings);
  // This test must not read a real terminal. Use a prompt that returns a
  // timeout immediately, which is the same fail-closed result.
  timed.set_prompt([](const ApprovalRequest&, int) {
    ApprovalDecision out;
    out.prompted = true;
    out.timed_out = true;
    out.reason = "approval timed out";
    return out;
  });
  const ApprovalDecision timeout_decision = timed.authorize_tool(
      "fs_write", Json::parse("{\"path\":\"./timeout\",\"content\":\"x\"}"));
  assert(!timeout_decision.allowed);
  assert(timeout_decision.timed_out);
}

Json model_message(const std::string& content) {
  Json message = Json::object();
  message["role"] = "assistant";
  message["content"] = content;
  return message;
}

Json tool_call_reply(const std::string& name, const std::string& arguments) {
  Json message = model_message("");
  Json call = Json::object();
  call["id"] = "call_test";
  call["type"] = "function";
  Json function = Json::object();
  function["name"] = name;
  function["arguments"] = arguments;
  call["function"] = function;
  message["tool_calls"] = Json::array();
  message["tool_calls"].push_back(call);
  Json choice = Json::object();
  choice["message"] = message;
  Json root = Json::object();
  root["choices"] = Json::array();
  root["choices"].push_back(choice);
  return root;
}

Json text_reply(const std::string& content) {
  Json message = model_message(content);
  Json choice = Json::object();
  choice["message"] = message;
  Json root = Json::object();
  root["choices"] = Json::array();
  root["choices"].push_back(choice);
  return root;
}

void run_agent_with_gate(PermissionManager* permissions, int* executions,
                         std::string* tool_result) {
  ToolRegistry registry;
  Tool tool;
  tool.name = "fs_write";
  tool.description = "test write";
  tool.parameters = Json::object();
  tool.parameters["type"] = "object";
  tool.handler = [executions](const Json&) -> Json {
    ++(*executions);
    return Json("wrote");
  };
  registry.add(std::move(tool));

  int calls = 0;
  HttpFn http = [&calls](const HttpRequest&) -> HttpResponse {
    ++calls;
    HttpResponse response;
    response.status = 200;
    if (calls == 1) {
      response.body = tool_call_reply(
                              "fs_write",
                              "{\"path\":\"./x\",\"content\":\"x\"}")
                              .dump();
    } else {
      response.body = text_reply("done").dump();
    }
    return response;
  };
  ModelConfig config;
  config.base_url = "http://127.0.0.1:9/v1";
  config.model = "stub";
  UrlPolicy policy;
  policy.https_only = false;
  policy.deny_private_ranges = false;
  SecretSet secrets;
  RuntimeBudget budget;
  budget.workers = 1;
  Agent agent(config, http, registry,
              [](const std::string&) { return std::string(); },
              [](const std::string&) {}, [](const std::string&) {}, policy,
              secrets, budget);
  agent.set_permissions(permissions);
  Json messages = Json::array();
  Json system = Json::object();
  system["role"] = "system";
  system["content"] = "test";
  messages.push_back(system);
  Json user = Json::object();
  user["role"] = "user";
  user["content"] = "write";
  messages.push_back(user);
  AgentOptions options;
  options.max_steps = 4;
  options.system_prompt = "test";
  std::string error;
  assert(agent.run_messages(&messages, options, nullptr, nullptr));
  for (const Json& message : messages.items()) {
    if (message["role"].as_string() == "tool") {
      *tool_result = message["content"].as_string();
    }
  }
}

void test_agent_denies_noninteractive_tool_before_execution() {
  const std::string root = temp_dir();
  PermissionSettings settings = settings_for(root, SandboxMode::WorkspaceWrite);
  settings.approvals = ApprovalPolicy::Manual;
  settings.interactive = false;
  PermissionManager permissions(settings);
  int executions = 0;
  std::string result;
  run_agent_with_gate(&permissions, &executions, &result);
  assert(executions == 0);
  assert(result.find("tool error") != std::string::npos);
  assert(result.find("non-interactive") != std::string::npos);
  std::filesystem::remove_all(root);
}

void test_agent_denied_approval_does_not_execute() {
  const std::string root = temp_dir();
  PermissionSettings settings = settings_for(root, SandboxMode::WorkspaceWrite);
  settings.approvals = ApprovalPolicy::Manual;
  settings.interactive = true;
  settings.approval_timeout_ms = 3000;
  PermissionManager permissions(settings);
  int executions = 0;
  std::string result;
  std::thread worker([&] {
    run_agent_with_gate(&permissions, &executions, &result);
  });
  assert(wait_for_pending(permissions));
  const Json pending = permissions.pending_approval();
  assert(permissions.resolve_approval(pending["id"].as_string(), false, "no"));
  worker.join();
  assert(executions == 0);
  assert(result.find("tool error") != std::string::npos);
  assert(result.find("no") != std::string::npos);
  std::filesystem::remove_all(root);
}

void test_agent_timed_out_approval_does_not_execute() {
  const std::string root = temp_dir();
  PermissionSettings settings = settings_for(root, SandboxMode::WorkspaceWrite);
  settings.approvals = ApprovalPolicy::Manual;
  settings.interactive = true;
  settings.approval_timeout_ms = 80;
  PermissionManager permissions(settings);
  int executions = 0;
  std::string result;
  run_agent_with_gate(&permissions, &executions, &result);
  assert(executions == 0);
  assert(result.find("tool error") != std::string::npos);
  assert(result.find("timed out") != std::string::npos);
  std::filesystem::remove_all(root);
}

#if !defined(_WIN32)
struct LocalServer {
  int fd = -1;
  int port = 0;
  std::thread worker;
};
#endif

void test_full_access_network() {
#if defined(_WIN32)
  return;
#else
  if (!platform_has_sandbox()) return;  // no sandbox does not mean no network
  // A loopback HTTP server makes the full-access network check deterministic.
  LocalServer server;
  server.fd = ::socket(AF_INET, SOCK_STREAM, 0);
  assert(server.fd >= 0);
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port = 0;
  assert(::bind(server.fd, reinterpret_cast<sockaddr*>(&address), sizeof address) == 0);
  socklen_t length = sizeof address;
  assert(::getsockname(server.fd, reinterpret_cast<sockaddr*>(&address), &length) == 0);
  server.port = ntohs(address.sin_port);
  assert(::listen(server.fd, 1) == 0);
  server.worker = std::thread([&server] {
    const int client = ::accept(server.fd, nullptr, nullptr);
    if (client < 0) return;
    char buffer[1024];
    (void)::read(client, buffer, sizeof buffer);
    const char reply[] = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok";
    (void)::send(client, reply, sizeof reply - 1, 0);
    ::close(client);
  });

  const std::string root = temp_dir();
  const std::string workspace = root + "/ws";
  std::filesystem::create_directories(workspace);
  PermissionManager full(settings_for(workspace, SandboxMode::FullAccess, true));
  const std::string url =
      "curl -sS --max-time 5 http://127.0.0.1:" + std::to_string(server.port) + "/";
  const Json result = full.run_shell(url, workspace, 10);
  const bool ok = result["ok"].as_bool(false);
  ::shutdown(server.fd, SHUT_RDWR);
  ::close(server.fd);
  if (server.worker.joinable()) server.worker.join();
  std::filesystem::remove_all(root);
  assert(ok);
#endif
}

#if defined(_WIN32)
void test_windows_permissions_only_shell() {
  const std::string root = temp_dir();
  const std::string workspace = root + "/ws";
  std::filesystem::create_directories(workspace);
  PermissionSettings settings =
      settings_for(workspace, SandboxMode::WorkspaceWrite, false);
  settings.allow_unsandboxed_shell = true;
  PermissionManager permissions(settings);
  const Json result = permissions.run_shell("echo fallback", workspace, 10);
  assert(result["ok"].as_bool(false));
  assert(result["sandbox"].as_string() == "permissions-only");
  assert(result["unsandboxed"].as_bool(false));
  assert(result["output"].as_string().find("fallback") != std::string::npos);
  std::filesystem::remove_all(root);
}
#endif

}  // namespace

int main() {
  test_sandbox_modes();
  test_smart_approval_classifies();
  test_read_only_denies_mutating_tool();
  test_live_mode_switch();
  test_network_tools_follow_policy();
  test_denied_and_timed_out_approvals();
  test_agent_denies_noninteractive_tool_before_execution();
  test_agent_denied_approval_does_not_execute();
  test_agent_timed_out_approval_does_not_execute();
  test_full_access_network();
#if defined(_WIN32)
  test_windows_permissions_only_shell();
#endif
  std::printf("permissions_test: ok\n");
  return 0;
}
