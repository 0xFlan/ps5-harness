#include "ps5h/hooks.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace ps5h {
namespace {

constexpr std::size_t kMaxHooks = 16;
constexpr std::size_t kMaxCommand = 4096;

Json hook_result(const std::string& event, bool ok, const std::string& error = std::string()) {
  Json out = Json::object();
  out["ok"] = ok;
  out["event"] = event;
  if (!error.empty()) out["error"] = error;
  return out;
}

}  // namespace

bool valid_hook_event(const std::string& event) {
  return event == "session_start" || event == "user_prompt" ||
         event == "pre_tool" || event == "post_tool" || event == "stop" ||
         event == "subagent_stop";
}

bool parse_hooks(const Json& value, std::vector<HookConfig>* out,
                 std::string* error) {
  out->clear();
  if (error != nullptr) error->clear();
  if (value.is_null()) return true;
  if (!value.is_array()) {
    if (error != nullptr) *error = "hooks must be an array";
    return false;
  }
  if (value.size() > kMaxHooks) {
    if (error != nullptr) *error = "hooks has more than 16 entries";
    return false;
  }
  for (const Json& item : value.items()) {
    if (!item.is_object()) {
      if (error != nullptr) *error = "each hook must be an object";
      return false;
    }
    HookConfig hook;
    hook.event = item["event"].as_string();
    hook.command = item["command"].as_string();
    if (!valid_hook_event(hook.event)) {
      if (error != nullptr) {
        *error = "hook event must be session_start, user_prompt, pre_tool, "
                 "post_tool, stop or subagent_stop";
      }
      return false;
    }
    if (hook.command.empty() || hook.command.size() > kMaxCommand ||
        hook.command.find('\0') != std::string::npos) {
      if (error != nullptr) *error = "hook command must be 1..4096 bytes";
      return false;
    }
    if (item["timeout_ms"].is_number()) {
      const double raw = item["timeout_ms"].as_number(10000);
      hook.timeout_ms = static_cast<int>(std::max(1.0, std::min(600000.0, raw)));
    }
    out->push_back(std::move(hook));
  }
  return true;
}

HookRunner::HookRunner(std::shared_ptr<PermissionManager> permissions,
                       std::string workspace, std::vector<HookConfig> hooks,
                       bool plan_mode, LogFn log)
    : permissions_(std::move(permissions)),
      workspace_(std::move(workspace)),
      hooks_(std::move(hooks)),
      plan_mode_(plan_mode),
      log_(std::move(log)) {}

Json HookRunner::run(const std::string& event, const Json& payload) {
  (void)payload;
  if (hooks_.empty()) return hook_result(event, true);
  if (plan_mode_) {
    return hook_result(event, false, "plan mode blocks lifecycle hooks");
  }
  if (!permissions_) {
    return hook_result(event, false, "permission layer is unavailable");
  }
  std::size_t ran = 0;
  for (const HookConfig& hook : hooks_) {
    if (hook.event != event) continue;
    ++ran;
    Json arguments = Json::object();
    arguments["command"] = hook.command;
    const ApprovalDecision decision = permissions_->authorize_tool("shell", arguments);
    if (!decision.allowed) {
      if (log_) log_("hook " + event + " denied: " + decision.reason);
      return hook_result(event, false, decision.reason);
    }
    const Json shell = permissions_->run_shell(
        hook.command, workspace_, std::max(1, hook.timeout_ms / 1000));
    if (!shell["ok"].as_bool(false)) {
      std::string error = shell["error"].as_string("hook command failed");
      if (error.empty()) error = shell["output"].as_string("hook command failed");
      if (log_) log_("hook " + event + " failed: " + error);
      return hook_result(event, false, error);
    }
    if (log_) log_("hook " + event + " ran (#" + std::to_string(ran) + ")");
  }
  return hook_result(event, true);
}

}  // namespace ps5h
