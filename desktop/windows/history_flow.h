#pragma once

#if defined(_WIN32)

#include <string>
#include <vector>

#include "ps5h/desktop_client.h"
#include "ps5h/desktop_sessions.h"

namespace ps5h {
namespace win32 {

// The transcript and rows produced by reopening one saved conversation. The
// client call is the same /api/sessions/open route the CLI, ACP and browser
// use; the server restores through the shared archive loader.
struct OpenResult {
  bool ok = false;
  std::string error;
  std::string transcript;
  std::vector<DesktopSessionRow> rows;
};

OpenResult open_saved_session(DesktopClient& client, const std::string& id);

// Rows only, for the start/turn/Fork/New-session refresh points.
OpenResult refresh_session_rows(DesktopClient& client);

}  // namespace win32
}  // namespace ps5h

#endif  // _WIN32
