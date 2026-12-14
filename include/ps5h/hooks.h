#pragma once

#include <memory>
#include <string>
#include <vector>

#include "ps5h/core.h"
#include "ps5h/permissions.h"

namespace ps5h {

// One user-configured lifecycle command. Hooks are shell commands, so every
// run goes through the same PermissionManager as the shell tool: approvals,
// sandbox mode, cwd guard and network policy all apply.
struct HookConfig {
  std::string event;
  std::string command;
  int timeout_ms = 10000;
};

bool valid_hook_event(const std::string& event);

// Parses a bounded "hooks" array:
// [{"event":"pre_tool","command":"...","timeout_ms":10000}]
bool parse_hooks(const Json& value, std::vector<HookConfig>* out,
                 std::string* error);

class HookRunner {
 public:
  HookRunner(std::shared_ptr<PermissionManager> permissions,
             std::string workspace, std::vector<HookConfig> hooks,
             bool plan_mode = false, LogFn log = LogFn());

  bool empty() const { return hooks_.empty(); }

  // Runs every matching hook in order. A failed hook returns ok=false and the
  // caller treats a pre_tool failure as a denied tool. Plan mode refuses every
  // hook before a shell is started.
  Json run(const std::string& event, const Json& payload);

 private:
  std::shared_ptr<PermissionManager> permissions_;
  std::string workspace_;
  std::vector<HookConfig> hooks_;
  bool plan_mode_ = false;
  LogFn log_;
};

}  // namespace ps5h
