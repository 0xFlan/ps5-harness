// Child resume: a delegated child is persisted under a bounded id, and the next
// delegate call with that id continues the same transcript. The store is
// permission-gated: read-only permits the child run but refuses persistence and
// a later resume, which is the documented working fallback.
#include "ps5h/agent.h"
#include "ps5h/core.h"
#include "ps5h/delegation.h"
#include "ps5h/permissions.h"
#include "ps5h/policy.h"
#include "ps5h/secrets.h"
#include "ps5h/subagents.h"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

using namespace ps5h;

namespace {

std::string temp_dir() {
  const std::string path =
      (std::filesystem::temp_directory_path() /
       ("ps5h-subagent-" +
        std::to_string(static_cast<long long>(
            std::chrono::steady_clock::now().time_since_epoch().count()))))
          .string();
  std::filesystem::create_directories(path);
  return path;
}

void write_text(const std::string& path, const std::string& text) {
  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  file << text;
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
      text +
      "\"}}],\"usage\":{\"prompt_tokens\":1,\"completion_tokens\":1,"
      "\"total_tokens\":2}}";
  return response;
}

DelegationConfig config_for(const std::string& root,
                            PermissionManager* permissions,
                            const std::shared_ptr<SubagentStore>& store,
                            std::vector<std::string>* bodies) {
  DelegationConfig config;
  config.agents_dir = root + "/agents";
  config.parent_system_prompt = "parent";
  config.parent_max_steps = 6;
  config.permissions = permissions;
  config.subagents = store;
  config.http = [bodies](const HttpRequest& request) {
    bodies->push_back(request.body);
    return final_reply("answer " + std::to_string(bodies->size()));
  };
  config.env = [](const std::string&) { return std::string(); };
  config.log = [](const std::string&) {};
  return config;
}

}  // namespace

int main() {
  const std::string root = temp_dir();
  std::filesystem::create_directories(root + "/agents");
  write_text(root + "/agents/helper.json",
             R"({"description":"helper","system_prompt":"CHILD PROMPT","max_steps":4})");

  auto permissions = std::make_shared<PermissionManager>(
      settings_for(root, SandboxMode::WorkspaceWrite));
  auto store = std::make_shared<SubagentStore>(root + "/children", permissions);
  std::vector<std::string> bodies;
  DelegationConfig config = config_for(root, permissions.get(), store, &bodies);
  auto delegator = std::make_shared<Delegator>(std::move(config));
  ToolRegistry registry;

  const Json first =
      delegator->run("helper", "first task", 0, "parent", registry);
  assert(first["ok"].as_bool(false));
  const std::string child_id = first["child_id"].as_string();
  assert(!child_id.empty());
  assert(first["resumed"].as_bool(true) == false);
  assert(std::filesystem::exists(root + "/children/" + child_id + ".json"));

  const Json second = delegator->run("helper", "second task", 0, "parent",
                                     registry, DelegationLimits(), child_id);
  assert(second["ok"].as_bool(false));
  assert(second["resumed"].as_bool(false));
  assert(second["child_id"].as_string() == child_id);
  assert(bodies.size() == 2);
  assert(bodies[1].find("first task") != std::string::npos);
  assert(bodies[1].find("answer 1") != std::string::npos);
  // The resumed turn must replace the stored transcript on every host.
  std::string saved_profile;
  Json saved_messages;
  assert(store->load(child_id, &saved_profile, &saved_messages, nullptr));
  assert(saved_messages.dump().find("second task") != std::string::npos);
  assert(saved_profile == "helper");

  // A child id cannot be reused under a different profile.
  write_text(root + "/agents/other.json", R"({"system_prompt":"OTHER"})");
  const Json wrong = delegator->run("other", "hijack", 0, "parent", registry,
                                    DelegationLimits(), child_id);
  assert(!wrong["ok"].as_bool(true));

  // Read-only: the child runs, but persistence and later resume are refused by
  // the same permission layer as fs_write. This is the host-capability fallback.
  auto readonly = std::make_shared<PermissionManager>(
      settings_for(root, SandboxMode::ReadOnly));
  auto readonly_store =
      std::make_shared<SubagentStore>(root + "/readonly-children", readonly);
  std::vector<std::string> readonly_bodies;
  DelegationConfig readonly_config =
      config_for(root, readonly.get(), readonly_store, &readonly_bodies);
  auto readonly_delegator = std::make_shared<Delegator>(std::move(readonly_config));
  const Json worked =
      readonly_delegator->run("helper", "read only task", 0, "parent", registry);
  assert(worked["ok"].as_bool(false));
  const std::string readonly_id = worked["child_id"].as_string();
  assert(!std::filesystem::exists(root + "/readonly-children/" + readonly_id +
                                  ".json"));
  const Json refused = readonly_delegator->run(
      "helper", "continue", 0, "parent", registry, DelegationLimits(),
      readonly_id);
  assert(!refused["ok"].as_bool(true));
  assert(refused["error"].as_string().find("cannot resume child") !=
         std::string::npos);

  return 0;
}
