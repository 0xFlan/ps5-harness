// Host tests for persistent memory: both files stay inside one directory,
// writes are capped, a symbolic link is refused and empty memory adds no prompt
// text.

#include <sys/stat.h>
#include <unistd.h>

#include <cassert>
#include <cstdio>
#include <string>

#include "ps5h/json.h"
#include "ps5h/memory.h"

using namespace ps5h;

namespace {

std::string make_temp_dir() {
  char pattern[] = "/tmp/ps5h-memory-XXXXXX";
  char* made = ::mkdtemp(pattern);
  assert(made != nullptr);
  return std::string(made);
}

Json call(const Tool& tool, const std::string& action,
          const std::string& target, const std::string& content) {
  Json arguments = Json::object();
  arguments["action"] = action;
  if (!target.empty()) arguments["target"] = target;
  if (!content.empty()) arguments["content"] = content;
  return tool.handler(arguments);
}

Json search(const Tool& tool, const std::string& query) {
  Json arguments = Json::object();
  arguments["action"] = "search";
  arguments["query"] = query;
  return tool.handler(arguments);
}

void test_directory() {
  assert(memory_directory("/tmp/memory", {"/data/homebrew"}) == "/tmp/memory");
  assert(memory_directory("", {"/data/homebrew"}) ==
         "/data/homebrew/.ps5h/memory");
  assert(memory_directory("", {"/data/homebrew/"}) ==
         "/data/homebrew/.ps5h/memory");
  assert(memory_directory("", {}).empty());
}

void test_read_append_replace() {
  const std::string root = make_temp_dir();
  const std::string dir = root + "/.ps5h/memory";
  const Tool tool = make_memory_tool(dir, 128);

  Json result = call(tool, "read", "memory", "");
  assert(result["ok"].as_bool(false));
  assert(result["content"].as_string().empty());

  result = call(tool, "append", "memory", "first note");
  assert(result["ok"].as_bool(false));
  assert(result["bytes"].as_number() == 11);

  result = call(tool, "read", "memory", "");
  assert(result["content"].as_string() == "first note\n");

  result = call(tool, "append", "memory", "second note");
  assert(result["ok"].as_bool(false));
  result = call(tool, "read", "memory", "");
  assert(result["content"].as_string() == "first note\nsecond note\n");

  result = call(tool, "append", "user", "prefers short answers");
  assert(result["ok"].as_bool(false));
  result = call(tool, "read", "user", "");
  assert(result["content"].as_string() == "prefers short answers\n");
  result = call(tool, "read", "memory", "");
  assert(result["content"].as_string() == "first note\nsecond note\n");

  result = call(tool, "replace", "memory", "replaced");
  assert(result["ok"].as_bool(false));
  result = call(tool, "read", "memory", "");
  assert(result["content"].as_string() == "replaced\n");

  result = call(tool, "replace", "memory", "");
  assert(result["ok"].as_bool(false));
  result = call(tool, "read", "memory", "");
  assert(result["content"].as_string().empty());

  assert(!call(tool, "delete", "memory", "")["ok"].as_bool(true));
  assert(!call(tool, "append", "other", "x")["ok"].as_bool(true));

  result = call(tool, "append", "memory", "Alpha note");
  assert(result["ok"].as_bool(false));
  Json found = search(tool, "ALPHA");
  assert(found["ok"].as_bool(false));
  assert(found["count"].as_number() == 1);
  assert(found["matches"][0]["target"].as_string() == "memory");
  assert(found["matches"][0]["line"].as_number() == 1);
  assert(found["matches"][0]["text"].as_string() == "Alpha note");

  found = search(tool, "prefers");
  assert(found["ok"].as_bool(false));
  assert(found["count"].as_number() == 1);
  assert(found["matches"][0]["target"].as_string() == "user");

  found = search(tool, "not there");
  assert(found["ok"].as_bool(false));
  assert(found["count"].as_number() == 0);
  assert(!search(tool, "")["ok"].as_bool(true));

  std::string memory;
  std::string user;
  std::string error;
  assert(load_memory(dir, &memory, &user, &error));
  assert(memory == "Alpha note\n");
  assert(user == "prefers short answers\n");
}

void test_caps() {
  const std::string root = make_temp_dir();
  const std::string dir = root + "/memory";
  const Tool tool = make_memory_tool(dir, 64);

  std::string sixty(60, 'a');
  Json result = call(tool, "append", "memory", sixty);
  assert(result["ok"].as_bool(false));
  assert(!call(tool, "append", "memory", "0123456789")["ok"].as_bool(true));

  const Tool large = make_memory_tool(dir + "-large");
  std::string too_big(5000, 'b');
  assert(!call(large, "append", "memory", too_big)["ok"].as_bool(true));
  result = call(large, "replace", "memory", too_big);
  assert(result["ok"].as_bool(false));
}

void test_symlink() {
  const std::string root = make_temp_dir();
  const std::string dir = root + "/memory";
  assert(::mkdir(dir.c_str(), 0700) == 0);
  const std::string outside = root + "/outside.txt";
  FILE* file = std::fopen(outside.c_str(), "wb");
  assert(file != nullptr);
  std::fputs("keep\n", file);
  std::fclose(file);
  if (::symlink(outside.c_str(), (dir + "/MEMORY.md").c_str()) != 0) {
    return;  // Windows may deny symlink creation without a privilege.
  }
  const Tool tool = make_memory_tool(dir, 128);
  const Json read = call(tool, "read", "memory", "");
  assert(!read["ok"].as_bool(true));
  const Json append = call(tool, "append", "memory", "added");
  assert(!append["ok"].as_bool(true));

  std::string text;
  FILE* check = std::fopen(outside.c_str(), "rb");
  assert(check != nullptr);
  char buffer[32] = {};
  const std::size_t got = std::fread(buffer, 1, sizeof buffer - 1, check);
  std::fclose(check);
  text.assign(buffer, got);
  assert(text == "keep\n");
}

void test_prompt() {
  assert(memory_prompt("", "").empty());
  const std::string prompt = memory_prompt("note", "profile");
  assert(prompt.find("Persistent memory") != std::string::npos);
  assert(prompt.find("MEMORY.md:\nnote") != std::string::npos);
  assert(prompt.find("USER.md:\nprofile") != std::string::npos);
}

}  // namespace

int main() {
  test_directory();
  test_read_append_replace();
  test_caps();
  test_symlink();
  test_prompt();
  std::printf("memory_test: ok\n");
  return 0;
}
