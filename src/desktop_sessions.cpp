#include "ps5h/desktop_sessions.h"

#include <ctime>
#include <utility>

namespace ps5h {

namespace {

std::string one_line(std::string text) {
  std::string out;
  out.reserve(text.size());
  for (char c : text) {
    if (c == '\r' || c == '\n' || c == '\t') c = ' ';
    if (c == ' ' && !out.empty() && out.back() == ' ') continue;
    out.push_back(c);
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out;
}

std::string utc_time(long long seconds) {
  if (seconds <= 0) return "unknown";
  const std::time_t value = static_cast<std::time_t>(seconds);
  std::tm tm{};
#if defined(_WIN32)
  if (gmtime_s(&tm, &value) != 0) return "unknown";
#else
  if (gmtime_r(&value, &tm) == nullptr) return "unknown";
#endif
  char buffer[32] = {};
  if (std::strftime(buffer, sizeof buffer, "%Y-%m-%d %H:%MZ", &tm) == 0) {
    return "unknown";
  }
  return buffer;
}

}  // namespace

std::vector<DesktopSessionRow> desktop_session_rows(const Json& reply) {
  std::vector<DesktopSessionRow> rows;
  const Json& list = reply["sessions"];
  if (!list.is_array()) return rows;
  for (const Json& item : list.items()) {
    DesktopSessionRow row;
    row.id = item["id"].as_string();
    if (row.id.empty()) continue;
    row.title = one_line(item["title"].as_string());
    if (row.title.empty()) row.title = row.id;
    row.cwd = item["cwd"].as_string();
    const double turns = item["turns"].as_number();
    if (turns > 0) row.turns = static_cast<std::size_t>(turns);
    row.updated = static_cast<long long>(item["updated"].as_number());
    row.active = item["active"].as_bool(false);
    rows.push_back(std::move(row));
  }
  return rows;
}

std::string desktop_session_meta(const DesktopSessionRow& row) {
  return std::to_string(row.turns) +
         (row.turns == 1 ? " turn · " : " turns · ") + utc_time(row.updated);
}

std::string desktop_session_directory(const DesktopSessionRow& row) {
  return row.cwd.empty() ? "no directory" : row.cwd;
}

std::vector<DesktopMessage> desktop_session_messages(const Json& reply) {
  std::vector<DesktopMessage> messages;
  const Json& list = reply["messages"];
  if (!list.is_array()) return messages;
  for (const Json& item : list.items()) {
    DesktopMessage message;
    message.role = item["role"].as_string();
    if (message.role != "user" && message.role != "assistant") continue;
    message.content = item["content"].as_string();
    if (message.content.empty()) continue;
    messages.push_back(std::move(message));
  }
  return messages;
}

Json desktop_open_session_body(const std::string& id) {
  Json body = Json::object();
  body["id"] = id;
  return body;
}

std::vector<std::string> desktop_workspace_args(
    const std::vector<std::string>& args, const std::string& workspace) {
  std::vector<std::string> out;
  out.reserve(args.size() + 2);
  for (std::size_t i = 0; i < args.size(); ++i) {
    const std::string& arg = args[i];
    if (arg == "--workspace") {
      if (i + 1 < args.size()) ++i;
      continue;
    }
    if (arg.rfind("--workspace=", 0) == 0) continue;
    out.push_back(arg);
  }
  out.push_back("--workspace");
  out.push_back(workspace);
  return out;
}

}  // namespace ps5h
