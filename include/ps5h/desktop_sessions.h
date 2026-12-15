#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "ps5h/json.h"

namespace ps5h {

// One row in the native desktop history column. The server fills the same
// fields as the browser sidebar, so both windows stay in step.
struct DesktopSessionRow {
  std::string id;
  std::string title;
  std::string cwd;
  std::size_t turns = 0;
  long long updated = 0;
  bool active = false;
};

// Parses GET /api/sessions. Rows without an id are skipped and the server's
// newest-first order is kept.
std::vector<DesktopSessionRow> desktop_session_rows(const Json& reply);

// "2 turns · 2026-12-14 17:32Z" for the row's metadata line.
std::string desktop_session_meta(const DesktopSessionRow& row);

// The directory line, or a short fallback when the record has no cwd.
std::string desktop_session_directory(const DesktopSessionRow& row);

// User and assistant messages from POST /api/sessions/open or GET /api/history.
// System and tool messages are left out of the chat transcript.
struct DesktopMessage {
  std::string role;
  std::string content;
};
std::vector<DesktopMessage> desktop_session_messages(const Json& reply);

// Request body for POST /api/sessions/open.
Json desktop_open_session_body(const std::string& id);

// Returns a copy of the launch arguments with every --workspace form removed
// and one --workspace <path> at the end. The macOS Open Folder control uses
// this to restart its backend on the chosen project without losing other
// flags such as --config or --sandbox.
std::vector<std::string> desktop_workspace_args(
    const std::vector<std::string>& args, const std::string& workspace);

}  // namespace ps5h
