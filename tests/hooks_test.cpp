// Lifecycle hooks are shell commands. These tests prove that every hook takes
// the same approval, sandbox and plan-mode path as the shell tool, and that the
// agent emits the lifecycle events with a real tool round trip.
#include "ps5h/agent.h"
#include "ps5h/core.h"
#include "ps5h/hooks.h"
#include "ps5h/permissions.h"
#include "ps5h/policy.h"
#include "ps5h/secrets.h"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

using namespace ps5h;

namespace {

std::string temp_dir() {
  const std::string path =
      (std::filesystem::temp_directory_path() /
       ("ps5h-hooks-" +
        std::to_string(static_cast<long long>(
            std::chrono::steady_clock::now().time_since_epoch().count()))))
          .string();
  std::filesystem::create_directories(path);
  return path;
}

bool exists(const std::string& path) {
  return std::filesystem::exists(path);
}

std::string hook_command(const std::string& name) {
#if defined(_WIN32)
  return "echo " + name + "> hook-" + name + ".txt";
#else
  return "printf " + name + " > hook-" + name + ".txt";
#endif
}

PermissionSettings settings_for(const std::string& workspace, SandboxMode mode,
                                ApprovalPolicy approvals) {
  PermissionSettings settings;
  settings.workspace = workspace;
  settings.mode = mode;
  settings.approvals = approvals;
  settings.network = false;
  settings.interactive = false;
  // Windows has no OS sandbox. Its guarded shell path is full-access plus the
  // explicit permissions-only opt-in; keep the policy under test otherwise.
#if defined(_WIN32)
  if (mode != SandboxMode::ReadOnly) settings.mode = SandboxMode::FullAccess;
#endif
  settings.allow_unsandboxed_shell = true;
  settings.approval_timeout_ms = 200;
  return settings;
}

HttpResponse reply(const std::string& body) {
  HttpResponse response;
  response.status = 200;
  response.body = body;
  return response;
}

std::string tool_reply() {
  return "{\"choices\":[{\"message\":{\"role\":\"assistant\",\"content\":\"\","
         "\"tool_calls\":[{\"id\":\"call-1\",\"type\":\"function\","
         "\"function\":{\"name\":\"probe\",\"arguments\":\"{}\"}}]}}]}";
}

std::string final_reply() {
  return "{\"choices\":[{\"message\":{\"role\":\"assistant\","
         "\"content\":\"finished\"}}]}";
}

void test_permission_gates() {
  const std::string workspace = temp_dir();
  auto permissions = std::make_shared<PermissionManager>(
      settings_for(workspace, SandboxMode::WorkspaceWrite,
                   ApprovalPolicy::Never));
  std::vector<HookConfig> hooks;
  HookConfig hook;
  hook.event = "pre_tool";
  hook.command = hook_command("pre_tool");
  hooks.push_back(hook);
  HookRunner runner(permissions, workspace, hooks);
  const Json allowed = runner.run("pre_tool", Json::object());
  assert(allowed["ok"].as_bool(false));
  assert(exists(workspace + "/hook-pre_tool.txt"));

  // Plan mode refuses before starting a shell, even if a hook is configured.
  HookRunner plan(permissions, workspace, hooks, true);
  const Json denied = plan.run("pre_tool", Json::object());
  assert(!denied["ok"].as_bool(true));
  assert(denied["error"].as_string().find("plan mode") != std::string::npos);

  // Manual approvals without an interactive prompt fail closed.
  auto manual = std::make_shared<PermissionManager>(
      settings_for(workspace, SandboxMode::WorkspaceWrite,
                   ApprovalPolicy::Manual));
  HookRunner approval(manual, workspace, hooks);
  const Json waiting = approval.run("pre_tool", Json::object());
  assert(!waiting["ok"].as_bool(true));

  // A network command is refused before the shell runs when network is off.
  HookConfig network_hook;
  network_hook.event = "pre_tool";
  network_hook.command = "curl http://example.com/";
  HookRunner network(permissions, workspace, {network_hook});
  const Json network_denied = network.run("pre_tool", Json::object());
  assert(!network_denied["ok"].as_bool(true));
}

void test_agent_lifecycle() {
  const std::string workspace = temp_dir();
  std::vector<HookConfig> hooks;
  for (const char* event : {"session_start", "user_prompt", "pre_tool",
                            "post_tool", "stop"}) {
    HookConfig hook;
    hook.event = event;
    hook.command = hook_command(event);
    hooks.push_back(hook);
  }
  auto permissions = std::make_shared<PermissionManager>(
      settings_for(workspace, SandboxMode::WorkspaceWrite,
                   ApprovalPolicy::Never));
  auto runner = std::make_shared<HookRunner>(permissions, workspace, hooks);

  ToolRegistry registry;
  Tool probe;
  probe.name = "probe";
  probe.description = "test probe";
  probe.parameters["type"] = "object";
  int calls = 0;
  probe.handler = [&calls](const Json&) -> Json {
    ++calls;
    return "probe ok";
  };
  registry.add(std::move(probe));

  int step = 0;
  HttpFn http = [&step](const HttpRequest&) {
    ++step;
    return reply(step == 1 ? tool_reply() : final_reply());
  };
  EnvFn env = [](const std::string&) { return std::string(); };
  LogFn log = [](const std::string&) {};
  Agent agent(ModelConfig{}, http, registry, env, log, log, UrlPolicy{},
              SecretSet{});
  agent.set_permissions(permissions.get());
  AgentOptions options;
  options.max_steps = 3;
  options.system_prompt = "test";
  options.on_hook = [runner](const std::string& event, const Json& payload) {
    return runner->run(event, payload);
  };
  std::string answer;
  Json messages = Json::array();
  messages.push_back(Json::object());
  messages[0]["role"] = "system";
  messages[0]["content"] = "test";
  assert(agent.run("run a probe", options));
  assert(calls == 1);
  for (const char* event : {"session_start", "user_prompt", "pre_tool",
                            "post_tool", "stop"}) {
    assert(exists(workspace + "/hook-" + event + ".txt"));
  }
}

}  // namespace

int main() {
  test_permission_gates();
  test_agent_lifecycle();
  return 0;
}
