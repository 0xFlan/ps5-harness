#pragma once

#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "ps5h/core.h"
#include "ps5h/json.h"

namespace ps5h {

enum class SandboxMode {
  ReadOnly,
  WorkspaceWrite,
  FullAccess,
};

enum class ApprovalPolicy {
  Manual,
  Smart,
  Never,
};

std::string sandbox_mode_name(SandboxMode mode);
std::string approval_policy_name(ApprovalPolicy policy);
bool parse_sandbox_mode(const std::string& text, SandboxMode* mode);
bool parse_approval_policy(const std::string& text, ApprovalPolicy* policy);

// What this build can enforce. "sandboxed" means the shell runner has a real
// operating-system confinement backend on this host.
std::string sandbox_backend_name();
bool sandbox_backend_available();
bool platform_has_sandbox();
bool is_destructive_tool_name(const std::string& name);
bool shell_command_is_risky(const std::string& command);
bool shell_command_uses_network(const std::string& command);
std::vector<std::string> shell_command_domains(const std::string& command);

struct ApprovalRequest {
  std::string id;
  std::string tool;
  std::string command;
  std::string summary;
  bool risky = true;
};

struct ApprovalDecision {
  bool allowed = false;
  bool prompted = false;
  bool timed_out = false;
  std::string reason;
};

struct PermissionSettings {
  SandboxMode mode = SandboxMode::WorkspaceWrite;
  ApprovalPolicy approvals = ApprovalPolicy::Never;
  std::string workspace;
  bool network = false;
  std::vector<std::string> network_allow;
  std::vector<std::string> network_deny;
  bool allow_unsandboxed_shell = false;
  // A server can ask its browser UI. A terminal run can use the terminal prompt.
  // A run with neither is non-interactive and fails closed when approval is
  // required.
  bool interactive = false;
  int approval_timeout_ms = 120000;
  std::function<std::string(const std::string&)> redact;
};

// One policy object is shared by the agent, the shell tool, the server and the
// console surface. It owns the approval broker so a decision made by the browser
// cannot be bypassed by another tool path.
class PermissionManager {
 public:
  explicit PermissionManager(PermissionSettings settings, LogFn log = LogFn());

  const PermissionSettings& settings() const { return settings_; }
  SandboxMode mode() const { return settings_.mode; }
  ApprovalPolicy approvals() const { return settings_.approvals; }
  std::string workspace() const { return settings_.workspace; }
  bool network_enabled() const { return settings_.network; }
  bool unsandboxed() const { return !platform_has_sandbox(); }

  // Called by the agent before every tool handler. Mutating tools are refused in
  // read-only mode. Destructive tools and shell commands go through the approval
  // policy. The returned reason is safe to show to the model.
  ApprovalDecision authorize_tool(const std::string& name, const Json& arguments);

  // The shell tool's only execution path.
  Json run_shell(const std::string& command, const std::string& cwd,
                 int timeout_seconds);

  // Pending browser approval, or null when none is waiting.
  Json pending_approval() const;
  bool resolve_approval(const std::string& id, bool approved,
                        const std::string& reason);

  // A terminal prompt is used by a direct interactive CLI run. Servers leave
  // this empty and use pending_approval()/resolve_approval() from the UI.
  using PromptFn = std::function<ApprovalDecision(const ApprovalRequest&, int)>;
  void set_prompt(PromptFn prompt);
  void set_terminal_prompt();  // POSIX TTY only; no-op on Windows

  // Change the mode or approval policy while no turn is running. The server
  // holds its chat lock during the call, so no tool reads the old value.
  void set_mode(SandboxMode mode);
  void set_approvals(ApprovalPolicy policy);

  // Mode, policy, network and backend fields for /api/state and the screen.
  Json status() const;

 private:
  ApprovalDecision request_approval(const ApprovalRequest& request);
  ApprovalDecision authorize_shell(const Json& arguments);
  std::string backend() const;
  bool sandbox_confines() const;
  bool shell_supported() const;
  std::string network_refusal(const std::string& command) const;
  std::string clean(const std::string& text) const;

  PermissionSettings settings_;
  LogFn log_;
  mutable std::mutex settings_mutex_;  // guards status() against a live change
  mutable std::mutex mutex_;
  std::condition_variable changed_;
  Json pending_;
  ApprovalDecision decision_;
  bool resolved_ = false;
  bool prompt_set_ = false;
  PromptFn prompt_;
  unsigned long long next_id_ = 1;
};

// The runtime shell tool. It is registered on every platform; a platform with
// no backend returns a clear refusal instead of silently falling back.
Tool make_shell_tool(const std::shared_ptr<PermissionManager>& permissions);

}  // namespace ps5h
