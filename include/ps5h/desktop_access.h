#pragma once

#include <string>
#include <vector>

#include "ps5h/json.h"

namespace ps5h {

// Shared Access switch logic for the native desktop windows. The Windows
// Access window uses these helpers for its labels, warning state and
// /api/access payload. Tests drive the same helpers, so a change here changes
// both the window and the headless coverage.
struct DesktopAccessOption {
  std::string id;
  std::string label;
  std::string detail;
};

const std::vector<DesktopAccessOption>& desktop_access_modes();
const std::vector<DesktopAccessOption>& desktop_access_approvals();

struct DesktopAccessState {
  std::string sandbox = "workspace-write";
  std::string approvals = "never";
  bool full_confirm_pending = false;
  std::string apply_label = "Apply access";
  bool show_warning = false;
};

// The initial state when the Access window opens on the current live policy.
DesktopAccessState desktop_access_state(const std::string& current_sandbox,
                                        const std::string& current_approvals);

// A different sandbox choice cancels a pending full-access warning.
DesktopAccessState desktop_access_select_sandbox(DesktopAccessState state,
                                                 const std::string& sandbox);
DesktopAccessState desktop_access_select_approvals(DesktopAccessState state,
                                                   const std::string& approvals);

struct DesktopAccessApply {
  DesktopAccessState state;
  bool send = false;     // true when the window must POST to /api/access
  bool warning = false;  // true when this Apply only showed the warning
  Json payload;          // /api/access body when send is true
};

// One Apply click. The first click on a change to full-access only shows the
// warning; the next click emits the payload with confirm=true. Other changes
// send immediately. The server still refuses a change while a turn runs.
DesktopAccessApply desktop_access_apply(const DesktopAccessState& state,
                                        const std::string& current_sandbox);

}  // namespace ps5h
