// Cross-session memory: bounded archive writes through the permission layer,
// literal recall across sessions, no archive in read-only mode.
#include "ps5h/core.h"
#include "ps5h/json.h"
#include "ps5h/permissions.h"
#include "ps5h/recall.h"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>

using namespace ps5h;

namespace {

std::string temp_dir() {
  const std::string path =
      (std::filesystem::temp_directory_path() /
       ("ps5h-recall-" +
        std::to_string(static_cast<long long>(
            std::chrono::steady_clock::now().time_since_epoch().count()))))
          .string();
  std::filesystem::create_directories(path);
  return path;
}

PermissionSettings settings_for(const std::string& workspace, SandboxMode mode) {
  PermissionSettings settings;
  settings.workspace = workspace;
  settings.mode = mode;
  settings.approvals = ApprovalPolicy::Never;
  settings.interactive = false;
  return settings;
}

Json conversation(const std::string& text) {
  Json messages = Json::array();
  Json user = Json::object();
  user["role"] = "user";
  user["content"] = text;
  messages.push_back(user);
  Json assistant = Json::object();
  assistant["role"] = "assistant";
  assistant["content"] = "ack " + text;
  messages.push_back(assistant);
  return messages;
}

}  // namespace

int main() {
  const std::string workspace = temp_dir();
  const std::string directory = workspace + "/.ps5h/sessions";
  auto permissions = std::make_shared<PermissionManager>(
      settings_for(workspace, SandboxMode::WorkspaceWrite));
  SessionArchive archive(directory, permissions, 4, 4096, 16384);

  std::string error;
  assert(archive.save("sess-alpha", conversation("alpha deploy decision"), &error));
  assert(error.empty());
  assert(archive.save("sess-beta", conversation("beta crash note"), &error));

  const Tool recall = make_memory_recall_tool(
      std::make_shared<SessionArchive>(directory, permissions, 4, 4096, 16384));
  Json arguments = Json::object();
  arguments["query"] = "ALPHA";
  arguments["limit"] = 3;
  const Json found = recall.handler(arguments);
  assert(found["ok"].as_bool(false));
  assert(found["count"].as_number() == 2);
  assert(found["matches"][0]["session"].as_string() == "sess-alpha");
  assert(found["matches"][0]["snippet"].as_string().find("alpha") !=
         std::string::npos);

  // A saved session reloads with the same bounded messages, and a missing or
  // malformed id leaves the output empty instead of trusting a path.
  SessionRecord loaded;
  assert(archive.load("sess-alpha", &loaded, &error));
  assert(loaded.id == "sess-alpha");
  assert(loaded.messages.size() == 2);
  assert(loaded.messages[0]["role"].as_string() == "user");
  assert(loaded.messages[1]["content"].as_string() == "ack alpha deploy decision");
  assert(!archive.load("sess-missing", &loaded, &error));
  assert(loaded.messages.size() == 0);
  assert(error.find("no saved session") != std::string::npos);
  assert(!archive.load("../escape", &loaded, &error));
  assert(error.find("invalid session id") != std::string::npos);

  const std::string prompt = archive.recent_prompt();
  assert(prompt.find("sess-alpha") != std::string::npos);
  assert(prompt.find("alpha deploy decision") != std::string::npos);

  // Replacing an existing session record must work on every host.
  assert(archive.save("sess-alpha", conversation("alpha replaced"), &error));
  Json replaced_args = Json::object();
  replaced_args["query"] = "replaced";
  assert(recall.handler(replaced_args)["count"].as_number() == 2);

  // Read-only mode refuses the archive write at the same gate as fs_write.
  const std::string readonly_dir = workspace + "/readonly";
  auto readonly = std::make_shared<PermissionManager>(
      settings_for(workspace, SandboxMode::ReadOnly));
  SessionArchive denied(readonly_dir, readonly);
  assert(!denied.save("sess-denied", conversation("must not land"), &error));
  assert(!std::filesystem::exists(readonly_dir + "/sess-denied.json"));
  assert(!readonly->authorize_tool("session_archive", Json::object()).allowed);

  // The archive is bounded: a record whose only turn exceeds the file cap is
  // refused, not written as an empty session. Old sessions are pruned to the
  // configured count.
  std::string huge(9000, 'x');
  assert(!archive.save("sess-huge", conversation(huge), &error));
  assert(error.find("at least one turn") != std::string::npos);
  assert(!std::filesystem::exists(directory + "/sess-huge.json"));
  for (int i = 0; i < 8; ++i) {
    assert(archive.save("sess-" + std::to_string(i),
                        conversation("small " + std::to_string(i)), &error));
  }
  int files = 0;
  for (const auto& item : std::filesystem::directory_iterator(directory)) {
    if (item.path().extension() == ".json") ++files;
  }
  assert(files <= 4);

  return 0;
}
