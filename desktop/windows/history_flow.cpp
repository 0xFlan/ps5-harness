#include "history_flow.h"

#if defined(_WIN32)

#include <utility>

namespace ps5h {
namespace win32 {

OpenResult open_saved_session(DesktopClient& client, const std::string& id) {
  OpenResult result;
  const Json reply = client.open_session(id, &result.error);
  result.ok = result.error.empty() && reply["ok"].as_bool(false);
  if (!result.ok) {
    if (result.error.empty()) {
      result.error = reply["error"].as_string("open failed");
    }
    return result;
  }
  for (const DesktopMessage& message : desktop_session_messages(reply)) {
    result.transcript += message.role == "user" ? "You\n" : "Harness\n";
    result.transcript += message.content;
    result.transcript += "\n\n";
  }
  if (result.transcript.empty()) {
    result.transcript = "The saved session has no visible messages.\n";
  }
  result.rows = desktop_session_rows(client.sessions(&result.error));
  return result;
}

OpenResult refresh_session_rows(DesktopClient& client) {
  OpenResult result;
  result.rows = desktop_session_rows(client.sessions(&result.error));
  result.ok = result.error.empty();
  return result;
}

}  // namespace win32
}  // namespace ps5h

#endif  // _WIN32
