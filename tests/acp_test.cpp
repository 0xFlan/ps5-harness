// ACP v1 transport tests: initialize, session creation, a real agent prompt
// with streamed updates, and a tool call that is denied by the same read-only
// permission layer as the shell/browser routes.
#include "ps5h/acp.h"
#include "ps5h/agent.h"
#include "ps5h/core.h"
#include "ps5h/json.h"
#include "ps5h/memory.h"
#include "ps5h/permissions.h"
#include "ps5h/policy.h"
#include "ps5h/secrets.h"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace ps5h;

namespace {

std::string temp_dir() {
  const std::string path =
      (std::filesystem::temp_directory_path() /
       ("ps5h-acp-" +
        std::to_string(static_cast<long long>(
            std::chrono::steady_clock::now().time_since_epoch().count()))))
          .string();
  std::filesystem::create_directories(path);
  return path;
}

PermissionSettings settings_for(const std::string& workspace, SandboxMode mode) {
  PermissionSettings settings;
  settings.workspace = workspace;
  settings.mode = mode;
  settings.approvals = ApprovalPolicy::Never;
  settings.interactive = false;
  return settings;
}

HttpResponse final_reply(const std::string& text) {
  HttpResponse response;
  response.status = 200;
  response.body =
      "{\"choices\":[{\"message\":{\"role\":\"assistant\",\"content\":\"" +
      text + "\"}}]}";
  return response;
}

HttpResponse tool_reply() {
  HttpResponse response;
  response.status = 200;
  response.body =
      "{\"choices\":[{\"message\":{\"role\":\"assistant\",\"content\":\"\","
      "\"tool_calls\":[{\"id\":\"acp-call\",\"type\":\"function\","
      "\"function\":{\"name\":\"memory\",\"arguments\":"
      "\"{\\\"action\\\":\\\"append\\\",\\\"content\\\":\\\"from acp\\\"}\"}}]}}]}";
  return response;
}

Json request(const std::string& method, Json params, int id) {
  Json message = Json::object();
  message["jsonrpc"] = "2.0";
  message["id"] = id;
  message["method"] = method;
  message["params"] = std::move(params);
  return message;
}

}  // namespace

int main() {
  const std::string workspace = temp_dir();
  auto permissions = std::make_shared<PermissionManager>(
      settings_for(workspace, SandboxMode::ReadOnly));
  ToolRegistry registry;
  registry.add(make_memory_tool(workspace + "/memory", 4096));
  int step = 0;
  HttpFn http = [&step](const HttpRequest&) {
    ++step;
    return step == 1 ? tool_reply() : final_reply("acp done");
  };
  EnvFn env = [](const std::string&) { return std::string(); };
  LogFn log = [](const std::string&) {};
  Agent agent(ModelConfig{}, http, registry, env, log, log, UrlPolicy{},
              SecretSet{});
  agent.set_permissions(permissions.get());
  AgentOptions options;
  options.max_steps = 3;
  options.system_prompt = "ACP test";

  std::vector<Json> messages;
  AcpServer server(agent, options, permissions, nullptr,
                   [&messages](const Json& message) {
                     messages.push_back(message);
                   },
                   log);

  const Json initialized =
      server.handle(request("initialize", Json::object(), 1));
  assert(initialized["result"]["protocolVersion"].as_number() == 1);
  assert(initialized["result"]["agentCapabilities"]["loadSession"].as_bool(false));

  Json new_params = Json::object();
  new_params["cwd"] = workspace;
  const Json created = server.handle(request("session/new", new_params, 2));
  const std::string session_id = created["result"]["sessionId"].as_string();
  assert(!session_id.empty());

  Json prompt_params = Json::object();
  prompt_params["sessionId"] = session_id;
  prompt_params["prompt"] = Json::array();
  Json block = Json::object();
  block["type"] = "text";
  block["text"] = "remember this";
  prompt_params["prompt"].push_back(block);
  const Json prompted = server.handle(request("session/prompt", prompt_params, 3));
  assert(prompted["result"]["stopReason"].as_string() == "end_turn");
  assert(step == 2);
  bool saw_chunk = false;
  for (const Json& message : messages) {
    if (message["method"].as_string() == "session/update" &&
        message["params"]["update"]["sessionUpdate"].as_string() ==
            "agent_message_chunk") {
      saw_chunk = true;
    }
  }
  assert(saw_chunk);

  // The memory tool was denied in read-only mode before its handler wrote.
  assert(!std::filesystem::exists(workspace + "/memory/MEMORY.md"));

  Json outside = Json::object();
  outside["cwd"] = workspace + "/../outside";
  const Json rejected = server.handle(request("session/new", outside, 4));
  assert(rejected.contains("error"));
  assert(server.handle(request("session/load", Json::object(), 5)).contains(
      "error"));

  // A manual approval travels to the ACP client as session/request_permission
  // and the selected option is what lets the same memory tool write.
  const std::string approval_workspace = temp_dir();
  auto manual = std::make_shared<PermissionManager>(
      settings_for(approval_workspace, SandboxMode::WorkspaceWrite));
  PermissionSettings manual_settings = manual->settings();
  manual_settings.approvals = ApprovalPolicy::Manual;
  manual = std::make_shared<PermissionManager>(manual_settings);
  ToolRegistry approval_registry;
  Tool approval_tool;
  approval_tool.name = "memory";
  approval_tool.description = "approval probe";
  approval_tool.parameters["type"] = "object";
  approval_tool.handler = [approval_workspace](const Json&) -> Json {
    FILE* file = std::fopen((approval_workspace + "/approved.txt").c_str(), "wb");
    assert(file != nullptr);
    std::fputs("approved", file);
    std::fclose(file);
    return "approved write";
  };
  approval_registry.add(std::move(approval_tool));
  int approval_step = 0;
  HttpFn approval_http = [&approval_step](const HttpRequest&) {
    ++approval_step;
    return approval_step == 1 ? tool_reply() : final_reply("approved");
  };
  std::string approval_log;
  LogFn approval_log_fn = [&approval_log](const std::string& text) {
    approval_log += text + "\n";
  };
  Agent approval_agent(ModelConfig{}, approval_http, approval_registry, env,
                       approval_log_fn, approval_log_fn, UrlPolicy{},
                       SecretSet{});
  approval_agent.set_permissions(manual.get());
  AgentOptions approval_options;
  approval_options.max_steps = 3;
  approval_options.system_prompt = "ACP approval test";
  std::mutex captured_mutex;
  std::vector<Json> captured;
  AcpServer approval_server(
      approval_agent, approval_options, manual, nullptr,
      [&captured, &captured_mutex](const Json& message) {
        std::lock_guard<std::mutex> lock(captured_mutex);
        captured.push_back(message);
      },
      approval_log_fn);
  Json approval_new = Json::object();
  approval_new["cwd"] = approval_workspace;
  const Json approval_session =
      approval_server.handle(request("session/new", approval_new, 10));
  const std::string approval_id =
      approval_session["result"]["sessionId"].as_string();
  assert(!approval_id.empty());
  Json approval_prompt = Json::object();
  approval_prompt["sessionId"] = approval_id;
  approval_prompt["prompt"] = Json::array();
  Json approval_block = Json::object();
  approval_block["type"] = "text";
  approval_block["text"] = "ask for approval";
  approval_prompt["prompt"].push_back(approval_block);
  Json approval_result;
  std::thread turn([&]() {
    approval_result = approval_server.handle(
        request("session/prompt", approval_prompt, 11));
  });
  std::string permission_request_id;
  for (int i = 0; i < 300 && permission_request_id.empty(); ++i) {
    {
      std::lock_guard<std::mutex> lock(captured_mutex);
      for (const Json& message : captured) {
        if (message["method"].as_string() == "session/request_permission") {
          permission_request_id = message["id"].as_string();
        }
      }
    }
    if (permission_request_id.empty()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  }
  assert(!permission_request_id.empty());
  Json response = Json::object();
  response["jsonrpc"] = "2.0";
  response["id"] = permission_request_id;
  response["result"]["outcome"]["outcome"] = "selected";
  response["result"]["outcome"]["optionId"] = "allow";
  assert(approval_server.handle(response).is_null());
  turn.join();
  assert(approval_result["result"]["stopReason"].as_string() == "end_turn");
  assert(std::filesystem::exists(approval_workspace + "/approved.txt"));
  return 0;
}
