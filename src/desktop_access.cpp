#include "ps5h/desktop_access.h"

namespace ps5h {

const std::vector<DesktopAccessOption>& desktop_access_modes() {
  static const std::vector<DesktopAccessOption> modes = {
      {"read-only", "Read-only",
       "Read the workspace. No tool may change a file."},
      {"workspace-write", "Workspace write",
       "Change files under the workspace only."},
      {"full-access", "Full access",
       "Read and change files anywhere the user can."},
  };
  return modes;
}

const std::vector<DesktopAccessOption>& desktop_access_approvals() {
  static const std::vector<DesktopAccessOption> approvals = {
      {"never", "Never ask", "Run tools without an approval prompt."},
      {"smart", "Smart - risky only",
       "Ask only for risky commands and changes."},
      {"manual", "Always ask",
       "Ask before shell commands, changes and other risky tools."},
  };
  return approvals;
}

DesktopAccessState desktop_access_state(const std::string& current_sandbox,
                                        const std::string& current_approvals) {
  DesktopAccessState state;
  state.sandbox =
      current_sandbox.empty() ? "workspace-write" : current_sandbox;
  state.approvals = current_approvals.empty() ? "never" : current_approvals;
  return state;
}

DesktopAccessState desktop_access_select_sandbox(DesktopAccessState state,
                                                 const std::string& sandbox) {
  if (sandbox.empty() || sandbox == state.sandbox) return state;
  state.sandbox = sandbox;
  state.full_confirm_pending = false;
  state.apply_label = "Apply access";
  state.show_warning = false;
  return state;
}

DesktopAccessState desktop_access_select_approvals(DesktopAccessState state,
                                                   const std::string& approvals) {
  if (approvals.empty()) return state;
  state.approvals = approvals;
  return state;
}

DesktopAccessApply desktop_access_apply(const DesktopAccessState& state,
                                        const std::string& current_sandbox) {
  DesktopAccessApply out;
  out.state = state;
  const bool needs_confirm = state.sandbox == "full-access" &&
                             current_sandbox != "full-access";
  if (needs_confirm && !state.full_confirm_pending) {
    out.state.full_confirm_pending = true;
    out.state.apply_label = "Allow full access";
    out.state.show_warning = true;
    out.warning = true;
    return out;
  }
  out.payload = Json::object();
  out.payload["sandbox"] = state.sandbox;
  out.payload["approvals"] = state.approvals;
  if (needs_confirm) out.payload["confirm"] = true;
  out.state.full_confirm_pending = false;
  out.state.apply_label = "Apply access";
  out.state.show_warning = false;
  out.send = true;
  return out;
}

}  // namespace ps5h
