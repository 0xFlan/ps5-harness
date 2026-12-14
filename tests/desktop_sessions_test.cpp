#include "ps5h/desktop_client.h"
#include "ps5h/desktop_sessions.h"

#include <cassert>
#include <chrono>
#include <ctime>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

using namespace ps5h;

namespace {

void write_text(const std::filesystem::path& path, const std::string& text) {
  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  assert(file.good());
  file.write(text.data(), static_cast<std::streamsize>(text.size()));
  assert(file.good());
}

std::string canonical_text(const std::filesystem::path& path) {
  std::error_code ignored;
  const std::filesystem::path full = std::filesystem::weakly_canonical(path, ignored);
  return ignored ? path.string() : full.string();
}

Json record_with(const std::string& id, const std::filesystem::path& cwd,
                 const std::string& marker) {
  Json record = Json::object();
  record["version"] = 2;
  record["session"] = id;
  record["cwd"] = canonical_text(cwd);
  record["updated"] = static_cast<long long>(std::time(nullptr));
  Json messages = Json::array();
  Json system = Json::object();
  system["role"] = "system";
  system["content"] = "desktop test";
  messages.push_back(system);
  Json user = Json::object();
  user["role"] = "user";
  user["content"] = marker;
  messages.push_back(user);
  Json answer = Json::object();
  answer["role"] = "assistant";
  answer["content"] = "answer for " + marker;
  messages.push_back(answer);
  record["messages"] = messages;
  return record;
}

void set_env(const std::string& name, const std::string& value) {
#if defined(_WIN32)
  assert(_putenv_s(name.c_str(), value.c_str()) == 0);
#else
  assert(::setenv(name.c_str(), value.c_str(), 1) == 0);
#endif
}

}  // namespace

int main() {
  // Row parsing keeps the server order and every displayed field. A row with
  // no id is skipped, so one bad record cannot shift the highlight.
  const Json reply = Json::parse(R"({
    "ok": true,
    "sessions": [
      {"id":"sess-a","title":"first\nline","cwd":"/work/a","turns":2,
       "updated":1765733520,"active":true},
      {"id":"","title":"skip","cwd":"/work/x","turns":1,"updated":1},
      {"id":"sess-b","title":"","cwd":"","turns":1,"updated":0,"active":false}
    ]
  })");
  const std::vector<DesktopSessionRow> rows = desktop_session_rows(reply);
  assert(rows.size() == 2);
  assert(rows[0].id == "sess-a");
  assert(rows[0].title == "first line");
  assert(rows[0].cwd == "/work/a");
  assert(rows[0].turns == 2);
  assert(rows[0].active);
  assert(rows[1].id == "sess-b");
  assert(rows[1].title == "sess-b");
  assert(desktop_session_directory(rows[1]) == "no directory");
  const std::string meta = desktop_session_meta(rows[0]);
  assert(meta.find("2 turns") != std::string::npos);
  assert(meta.find('Z') != std::string::npos);
  assert(desktop_session_meta(rows[1]).find("1 turn ·") != std::string::npos);
  assert(desktop_open_session_body("sess-a")["id"].as_string() == "sess-a");

  const Json history = Json::parse(R"({"ok":true,"messages":[
    {"role":"system","content":"prompt"},
    {"role":"user","content":"hello"},
    {"role":"assistant","content":"world"},
    {"role":"tool","content":"ignored"}
  ]})");
  const std::vector<DesktopMessage> messages = desktop_session_messages(history);
  assert(messages.size() == 2);
  assert(messages[0].role == "user" && messages[0].content == "hello");
  assert(messages[1].role == "assistant" && messages[1].content == "world");

  // The same DesktopClient calls the native windows use: list the seeded
  // conversations and reopen one against a real local backend.
  const std::string unique =
      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
  const std::filesystem::path root =
      std::filesystem::temp_directory_path() / ("ps5h-desktop-sessions-" + unique);
  const std::filesystem::path workspace = root / "ws";
  const std::filesystem::path archive = workspace / ".ps5h" / "sessions";
  std::error_code ignored;
  std::filesystem::create_directories(archive, ignored);
  std::filesystem::create_directories(root / "home", ignored);
  assert(!ignored);

  write_text(archive / "sess-older.json",
             record_with("sess-older", workspace, "older prompt").dump());
  std::this_thread::sleep_for(std::chrono::milliseconds(1100));
  write_text(archive / "sess-newer.json",
             record_with("sess-newer", workspace, "newer prompt").dump());

#if defined(_WIN32)
  const std::filesystem::path backend =
      std::filesystem::current_path() / "build" / "harness.exe";
#else
  const std::filesystem::path backend =
      std::filesystem::current_path() / "build" / "harness";
#endif
  assert(std::filesystem::is_regular_file(backend));
  set_env("PS5H_DESKTOP_BACKEND", backend.string());
  set_env("PS5H_HOME", (root / "home").string());

  DesktopClient client;
  std::string error;
  if (!client.launch({"--workspace", workspace.string(), "--sandbox",
                      "workspace-write"},
                     &error)) {
    std::fprintf(stderr, "desktop sessions: launch failed: %s\n", error.c_str());
    return 1;
  }

  const std::vector<DesktopSessionRow> saved =
      desktop_session_rows(client.sessions(&error));
  assert(error.empty());
  assert(saved.size() == 2);
  assert(saved[0].id == "sess-newer");
  assert(saved[1].id == "sess-older");
  assert(saved[0].cwd == canonical_text(workspace));
  assert(saved[0].turns == 1);
  assert(!saved[0].active);

  const Json opened = client.open_session("sess-newer", &error);
  assert(error.empty());
  assert(opened["ok"].as_bool(false));
  const std::vector<DesktopMessage> reopened = desktop_session_messages(opened);
  assert(reopened.size() == 2);
  assert(reopened[0].content == "newer prompt");
  assert(reopened[1].content == "answer for newer prompt");

  const std::vector<DesktopSessionRow> after = desktop_session_rows(
      client.sessions(&error));
  assert(error.empty());
  bool highlighted = false;
  for (const DesktopSessionRow& row : after) {
    if (row.id == "sess-newer" && row.active) highlighted = true;
  }
  assert(highlighted);

  client.open_session("sess-not-there", &error);
  assert(!error.empty());
  assert(error.find("no saved session") != std::string::npos);

  client.shutdown();
  std::filesystem::remove_all(root, ignored);
  std::printf("desktop sessions: ok rows=%zu reopened=%zu\n", saved.size(),
              reopened.size());
  return 0;
}
