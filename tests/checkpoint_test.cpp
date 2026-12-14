#include "ps5h/platform.h"

#include <sys/stat.h>
#include <unistd.h>

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "ps5h/checkpoint.h"
#include "ps5h/json.h"
#include "ps5h/paths.h"
#include "ps5h/session.h"

using namespace ps5h;

namespace {

std::string temp_dir() {
  char pattern[] = "/tmp/ps5h-checkpoint-XXXXXX";
  char* made = ::mkdtemp(pattern);
  assert(made != nullptr);
  return std::string(made);
}

void write_text(const std::string& path, const std::string& text) {
  FILE* file = std::fopen(path.c_str(), "wb");
  assert(file != nullptr);
  assert(std::fwrite(text.data(), 1, text.size(), file) == text.size());
  assert(std::fclose(file) == 0);
}

std::string read_text(const std::string& path) {
  FILE* file = std::fopen(path.c_str(), "rb");
  if (file == nullptr) return std::string();
  std::string out;
  char buffer[256];
  std::size_t got = 0;
  while ((got = std::fread(buffer, 1, sizeof buffer, file)) > 0) {
    out.append(buffer, got);
  }
  std::fclose(file);
  return out;
}

bool exists(const std::string& path) {
  struct stat info {};
  return ::stat(path.c_str(), &info) == 0;
}

PathGuard guard_for(const std::string& root) {
  std::string error;
  PathGuard guard = PathGuard::from_roots({root}, &error);
  assert(error.empty());
  assert(!guard.empty());
  return guard;
}

Json message(const std::string& role, const std::string& text) {
  Json value = Json::object();
  value["role"] = role;
  value["content"] = text;
  return value;
}

void test_checkpoint_cycle(const std::string& root) {
  const std::string workspace = root + "/workspace";
  assert(::mkdir(workspace.c_str(), 0700) == 0);
  assert(::mkdir((workspace + "/sub").c_str(), 0700) == 0);
  write_text(workspace + "/a.txt", "alpha");
  write_text(workspace + "/sub/b.txt", "bravo");

  CheckpointManager manager(workspace, guard_for(workspace));
  assert(manager.valid());
  std::string error;
  std::string id;
  assert(manager.create(&id, &error));
  assert(error.empty());
  assert(CheckpointManager::valid_id(id));

  std::vector<CheckpointInfo> list;
  assert(manager.list(&list, &error));
  assert(list.size() == 1);
  assert(list[0].id == id);
  assert(list[0].files == 2);

  write_text(workspace + "/a.txt", "ALPHA changed");
  write_text(workspace + "/c.txt", "added");
  assert(std::remove((workspace + "/sub/b.txt").c_str()) == 0);

  CheckpointDiff diff;
  assert(manager.diff(id, &diff, &error));
  assert(diff.added.size() == 1);
  assert(diff.added[0].path == "c.txt");
  assert(diff.changed.size() == 1);
  assert(diff.changed[0].path == "a.txt");
  assert(diff.deleted.size() == 1);
  assert(diff.deleted[0].path == "sub/b.txt");

  assert(manager.rewind(id, &error));
  assert(error.empty());
  assert(read_text(workspace + "/a.txt") == "alpha");
  assert(read_text(workspace + "/sub/b.txt") == "bravo");
  assert(!exists(workspace + "/c.txt"));

  CheckpointDiff clean;
  assert(manager.diff(id, &clean, &error));
  assert(clean.added.empty());
  assert(clean.changed.empty());
  assert(clean.deleted.empty());

  // A checkpoint store is not itself part of the snapshot.
  assert(!exists(workspace + "/.ps5h/checkpoints/" + id + "/files/.ps5h"));

  assert(!manager.rewind("../outside", &error));
  assert(!error.empty());
}

void test_limits(const std::string& root) {
  const std::string workspace = root + "/limited";
  assert(::mkdir(workspace.c_str(), 0700) == 0);
  write_text(workspace + "/one.txt", "1");
  write_text(workspace + "/two.txt", "2");
  CheckpointLimits limits;
  limits.max_files = 1;
  CheckpointManager manager(workspace, guard_for(workspace), limits);
  std::string error;
  std::string id;
  assert(!manager.create(&id, &error));
  assert(!error.empty());
  assert(id.empty());

  // The failed snapshot must not leave a partial checkpoint behind.
  std::vector<CheckpointInfo> list;
  assert(manager.list(&list, &error));
  assert(list.empty());
}

void test_fork_and_search(const std::string& root) {
  ChatSession source;
  source.reset("fork test prompt");
  source.context_chars = 4096;
  source.compactions = 3;
  source.messages.push_back(message("user", "first question about apples"));
  source.messages.push_back(message("assistant", "first answer"));
  source.messages.push_back(message("user", "second question about a needle"));
  source.messages.push_back(message("assistant", "second answer"));
  source.last_stats.total_tokens = 42;

  ChatSession child;
  std::string error;
  assert(source.fork(&child, &error));
  assert(error.empty());
  assert(child.id != source.id);
  assert(child.messages.size() == source.messages.size());
  assert(child.context_chars == source.context_chars);
  assert(child.compactions == source.compactions);
  assert(child.last_stats.total_tokens == 42);
  child.messages[2]["content"] = "changed only in the fork";
  assert(source.messages[2]["content"].as_string().find("first answer") !=
         std::string::npos);

  std::vector<SessionSearchMatch> matches = source.search("needle");
  assert(matches.size() == 1);
  assert(matches[0].role == "user");
  assert(matches[0].snippet.find("needle") != std::string::npos);

  const std::string path = root + "/fork.json";
  assert(child.save(path, &error));
  ChatSession loaded;
  assert(loaded.load(path, "default", &error));
  assert(loaded.id == child.id);
  assert(loaded.messages.size() == child.messages.size());
  assert(loaded.messages[2]["content"].as_string() == "changed only in the fork");

  // Query caps are enforced.
  source.messages.push_back(message("user", "another needle"));
  assert(source.search("needle", 1).size() == 1);
  assert(source.search("", 50).empty());
}

}  // namespace

int main() {
  const std::string root = temp_dir();
  test_checkpoint_cycle(root);
  test_limits(root);
  test_fork_and_search(root);
  std::printf("checkpoint_test: ok\n");
  return 0;
}
