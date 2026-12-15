#include "ps5h/skills.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <utility>

#include "ps5h/builtin_skills.h"
#include "ps5h/json.h"
#include "ps5h/paths.h"
#include "ps5h/platform.h"

namespace ps5h {
namespace {

constexpr std::size_t kMaxSkillBytes = 256 * 1024;
constexpr std::size_t kMaxResources = 64;
constexpr int kMaxResourceDepth = 2;

std::string trim(const std::string& value) {
  std::size_t begin = 0;
  std::size_t end = value.size();
  while (begin < end &&
         std::isspace(static_cast<unsigned char>(value[begin])) != 0) {
    ++begin;
  }
  while (end > begin &&
         std::isspace(static_cast<unsigned char>(value[end - 1])) != 0) {
    --end;
  }
  return value.substr(begin, end - begin);
}

std::string unquote(const std::string& value) {
  if (value.size() >= 2 && ((value.front() == '"' && value.back() == '"') ||
                            (value.front() == '\'' && value.back() == '\''))) {
    return value.substr(1, value.size() - 2);
  }
  return value;
}

std::string resolve_directory(const std::string& directory) {
  if (directory.empty()) {
    return std::string();
  }
  // Try the path as given first: it may be absolute in a platform form that
  // does not start with '/', such as C:/... on Windows.
  const std::string direct = canonical_path(directory);
  if (!direct.empty()) {
    return direct;
  }
  char buffer[4096];
  if (getcwd(buffer, sizeof buffer) == nullptr) {
    return std::string();
  }
  return canonical_path(std::string(buffer) + "/" + directory);
}

bool inside(const std::string& root, const std::string& path) {
  if (root == "/") {
    return !path.empty() && path.front() == '/';
  }
  if (path.size() <= root.size()) {
    return false;
  }
  return path.compare(0, root.size(), root) == 0 && path[root.size()] == '/';
}

bool read_text(const std::string& path, std::size_t limit, std::string* out,
               std::string* error) {
  FILE* file = std::fopen(path.c_str(), "rb");
  if (file == nullptr) {
    *error = "cannot read " + path;
    return false;
  }
  char buffer[4096];
  std::size_t read = 0;
  while ((read = std::fread(buffer, 1, sizeof buffer, file)) > 0) {
    if (out->size() + read > limit) {
      std::fclose(file);
      *error = "file is too large: " + path;
      return false;
    }
    out->append(buffer, read);
  }
  const bool failed = std::ferror(file) != 0;
  std::fclose(file);
  if (failed) {
    *error = "cannot read " + path;
    return false;
  }
  return true;
}

// Splits optional leading frontmatter from the instruction body. Unknown
// frontmatter keys are ignored so a skill can carry licence or metadata fields
// without a new parser version. `name` must match the directory when present.
bool parse_skill(const std::string& text, const std::string& fallback_name,
                 std::string* description, std::string* body,
                 std::string* error) {
  std::string remaining = text;
  if (remaining.size() >= 3 &&
      remaining.compare(0, 3, "\xEF\xBB\xBF") == 0) {
    remaining.erase(0, 3);
  }

  std::string declared_name;
  std::string declared_description;

  if (remaining.rfind("---", 0) == 0) {
    const std::size_t first_end = remaining.find('\n');
    if (first_end != std::string::npos &&
        trim(remaining.substr(0, first_end)) == "---") {
      std::size_t position = first_end + 1;
      bool closed = false;
      while (position <= remaining.size()) {
        const std::size_t line_end = remaining.find('\n', position);
        const std::string line =
            remaining.substr(position, line_end == std::string::npos
                                          ? std::string::npos
                                          : line_end - position);
        if (trim(line) == "---") {
          remaining = line_end == std::string::npos
                          ? std::string()
                          : remaining.substr(line_end + 1);
          closed = true;
          break;
        }
        const std::size_t colon = line.find(':');
        if (colon != std::string::npos) {
          const std::string key = trim(line.substr(0, colon));
          const std::string value = unquote(trim(line.substr(colon + 1)));
          if (key == "name") {
            declared_name = value;
          } else if (key == "description") {
            declared_description = value;
          }
        }
        if (line_end == std::string::npos) {
          break;
        }
        position = line_end + 1;
      }
      if (!closed) {
        *error = "unterminated SKILL.md frontmatter";
        return false;
      }
    }
  }

  if (!declared_name.empty()) {
    if (!valid_skill_name(declared_name)) {
      *error = "invalid skill name in SKILL.md";
      return false;
    }
    if (declared_name != fallback_name) {
      *error = "SKILL.md name '" + declared_name +
               "' does not match its directory '" + fallback_name + "'";
      return false;
    }
  }

  std::string trimmed = trim(remaining);
  if (trimmed.empty()) {
    *error = "SKILL.md has no instructions";
    return false;
  }

  if (declared_description.empty()) {
    // A short first line makes listing useful even without frontmatter.
    std::size_t line_end = trimmed.find('\n');
    std::string first = trim(trimmed.substr(0, line_end));
    while (!first.empty() && first.front() == '#') {
      first.erase(0, 1);
      first = trim(first);
    }
    if (!first.empty()) {
      declared_description = clip(first, 200);
    }
  }

  *description = declared_description;
  *body = std::move(trimmed);
  return true;
}

std::string clean_description_text(const std::string& raw) {
  std::string out;
  out.reserve(raw.size());
  bool pending_space = false;
  for (unsigned char c : raw) {
    if (c == '\r' || c == '\n' || c == '\t') {
      pending_space = !out.empty();
      continue;
    }
    if (c < 0x20 || c == 0x7f) continue;
    if (pending_space) {
      if (!out.empty() && out.back() != ' ') out.push_back(' ');
      pending_space = false;
    }
    out.push_back(static_cast<char>(c));
  }
  return trim(out);
}

std::string derived_description(const std::string& instructions) {
  const std::size_t line_end = instructions.find('\n');
  std::string first = trim(instructions.substr(0, line_end));
  while (!first.empty() && first.front() == '#') {
    first.erase(0, 1);
    first = trim(first);
  }
  if (first.size() > 200) first.resize(200);
  return first;
}

bool ensure_directory_tree(const std::string& path, std::string* error) {
  if (path.empty()) {
    if (error != nullptr) *error = "skills directory path is empty";
    return false;
  }
  struct stat info {};
  if (stat(path.c_str(), &info) == 0) {
    if (S_ISDIR(info.st_mode)) return true;
    if (error != nullptr) *error = "path is not a directory: " + path;
    return false;
  }
  const std::size_t slash = path.find_last_of('/');
  if (slash != std::string::npos && slash > 0) {
    std::string parent = path.substr(0, slash);
#if defined(_WIN32)
    if (parent.size() == 2 && parent[1] == ':') parent += '/';
#endif
    if (!parent.empty() && parent != path &&
        !ensure_directory_tree(parent, error)) {
      return false;
    }
  }
  if (mkdir(path.c_str(), 0700) != 0 && errno != EEXIST) {
    if (error != nullptr) *error = "cannot create skills directory: " + path;
    return false;
  }
  if (stat(path.c_str(), &info) != 0 || !S_ISDIR(info.st_mode)) {
    if (error != nullptr) *error = "skills path is not a directory: " + path;
    return false;
  }
  return true;
}

int process_pid() {
#if defined(_WIN32)
  return static_cast<int>(_getpid());
#else
  return static_cast<int>(getpid());
#endif
}

bool write_skill_file(const std::string& skill_dir, const std::string& path,
                      const std::string& text, std::string* error) {
  static std::atomic<unsigned long long> sequence{0};
  const std::string temporary =
      skill_dir + "/.SKILL.md.tmp-" + std::to_string(process_pid()) + "-" +
      std::to_string(sequence.fetch_add(1));
  const int flags = O_WRONLY | O_CREAT | O_TRUNC | O_BINARY;
  const int fd = ::open(temporary.c_str(), flags, 0600);
  if (fd < 0) {
    if (error != nullptr) *error = "cannot create temporary skill file";
    return false;
  }
  const char* data = text.data();
  std::size_t remaining = text.size();
  bool wrote_all = true;
  while (remaining > 0) {
    const ssize_t wrote = ::write(fd, data, remaining);
    if (wrote <= 0) {
      wrote_all = false;
      break;
    }
    data += wrote;
    remaining -= static_cast<std::size_t>(wrote);
  }
  const bool closed = ::close(fd) == 0;
  if (!wrote_all || !closed) {
    std::remove(temporary.c_str());
    if (error != nullptr) *error = "cannot write skill file";
    return false;
  }
  if (!ps5h_replace_file(temporary.c_str(), path.c_str())) {
    std::remove(temporary.c_str());
    if (error != nullptr) *error = "cannot replace skill file";
    return false;
  }
  return true;
}

void collect_resources(const std::string& skill_root,
                       const std::string& relative, int depth,
                       std::vector<std::string>* out) {
  const std::string directory =
      relative.empty() ? skill_root : skill_root + "/" + relative;
  DIR* dir = opendir(directory.c_str());
  if (dir == nullptr) {
    return;
  }
  while (dirent* entry = readdir(dir)) {
    if (out->size() >= kMaxResources) {
      break;
    }
    const std::string name = entry->d_name;
    if (name == "." || name == "..") {
      continue;
    }
    const std::string child =
        relative.empty() ? name : relative + "/" + name;
    const std::string full = skill_root + "/" + child;
    if (looks_secret(full)) {
      continue;
    }
    struct stat info {};
    if (stat(full.c_str(), &info) != 0) {
      continue;
    }
    if (S_ISDIR(info.st_mode)) {
      if (depth < kMaxResourceDepth) {
        collect_resources(skill_root, child, depth + 1, out);
      }
    } else if (S_ISREG(info.st_mode) && child != "SKILL.md") {
      out->push_back(child);
    }
  }
  closedir(dir);
}

}  // namespace

bool valid_skill_name(const std::string& name) {
  if (name.empty() || name.size() > 64) {
    return false;
  }
  for (unsigned char c : name) {
    if ((std::isalnum(c) == 0) && c != '_' && c != '-') {
      return false;
    }
  }
  return true;
}

std::vector<SkillEntry> list_skills(const std::string& directory,
                                    std::string* error) {
  std::vector<SkillEntry> entries;
  const std::string root = resolve_directory(directory);
  if (root.empty()) {
    if (error != nullptr) {
      *error = "skills directory not found: " + directory;
    }
    return entries;
  }
  DIR* dir = opendir(root.c_str());
  if (dir == nullptr) {
    if (error != nullptr) {
      *error = "cannot open skills directory: " + root;
    }
    return entries;
  }

  std::vector<std::string> names;
  while (dirent* entry = readdir(dir)) {
    const std::string name = entry->d_name;
    if (!valid_skill_name(name)) {
      continue;
    }
    struct stat info {};
    if (stat((root + "/" + name).c_str(), &info) != 0 ||
        !S_ISDIR(info.st_mode)) {
      continue;
    }
    names.push_back(name);
  }
  closedir(dir);
  std::sort(names.begin(), names.end());

  for (const std::string& name : names) {
    const SkillLoad loaded = load_skill(root, name, kMaxSkillBytes);
    SkillEntry entry;
    entry.name = name;
    if (loaded.ok) {
      entry.description = loaded.description;
    } else {
      entry.error = loaded.error;
    }
    entries.push_back(std::move(entry));
  }
  return entries;
}

SkillLoad load_skill(const std::string& directory, const std::string& name,
                     std::size_t max_bytes) {
  SkillLoad result;
  result.name = name;
  if (!valid_skill_name(name)) {
    result.error = "invalid skill name";
    return result;
  }
  const std::string root = resolve_directory(directory);
  if (root.empty()) {
    result.error = "skills directory not found: " + directory;
    return result;
  }
  const std::string path = canonical_path(root + "/" + name + "/SKILL.md");
  if (path.empty()) {
    result.error = "no skill named " + name + " in " + root;
    return result;
  }
  if (!inside(root, path)) {
    result.error = "skill file is outside the skills directory";
    return result;
  }
  if (looks_secret(path)) {
    result.error = "skill file is denied by the secret-path rules";
    return result;
  }
  struct stat info {};
  if (stat(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode)) {
    result.error = "no skill named " + name + " in " + root;
    return result;
  }
  if (max_bytes > kMaxSkillBytes) {
    max_bytes = kMaxSkillBytes;
  }

  std::string text;
  if (!read_text(path, max_bytes, &text, &result.error)) {
    return result;
  }

  std::string description;
  std::string body;
  if (!parse_skill(text, name, &description, &body, &result.error)) {
    return result;
  }

  const std::string skill_root = root + "/" + name;
  collect_resources(skill_root, "", 0, &result.resources);
  std::sort(result.resources.begin(), result.resources.end());

  result.ok = true;
  result.description = description;
  result.instructions = std::move(body);
  return result;
}

bool read_skill_resource(const std::string& directory, const std::string& name,
                         const std::string& resource, std::size_t max_bytes,
                         std::string* out, std::string* error) {
  if (!valid_skill_name(name)) {
    *error = "invalid skill name";
    return false;
  }
  if (resource.empty() || resource.front() == '/') {
    *error = "resource must be relative to the skill directory";
    return false;
  }
  const std::string root = resolve_directory(directory);
  if (root.empty()) {
    *error = "skills directory not found: " + directory;
    return false;
  }
  const std::string skill_root = canonical_path(root + "/" + name);
  if (skill_root.empty()) {
    *error = "no skill named " + name;
    return false;
  }
  if (!inside(root, skill_root)) {
    *error = "skill directory is outside the skills directory";
    return false;
  }
  const std::string path = canonical_path(skill_root + "/" + resource);
  if (path.empty()) {
    *error = "resource not found: " + resource;
    return false;
  }
  if (!inside(skill_root, path)) {
    *error = "resource is outside the skill directory";
    return false;
  }
  if (looks_secret(path)) {
    *error = "resource is denied by the secret-path rules";
    return false;
  }
  struct stat info {};
  if (stat(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode)) {
    *error = "resource is not a regular file: " + resource;
    return false;
  }

  std::string text;
  if (!read_text(path, max_bytes, &text, error)) {
    return false;
  }
  *out = std::move(text);
  return true;
}

bool save_skill(const std::string& directory, const std::string& name,
                const std::string& description, const std::string& instructions,
                bool update, std::string* out_path, std::string* error) {
  if (error != nullptr) error->clear();
  if (out_path != nullptr) out_path->clear();
  auto fail = [error](const std::string& message) {
    if (error != nullptr) *error = message;
    return false;
  };
  if (!valid_skill_name(name)) return fail("invalid skill name");
  const std::string body = trim(instructions);
  if (body.empty()) return fail("instructions are empty");
  std::string clean_description = clean_description_text(description);
  if (clean_description.size() > 500) {
    return fail("description is too long (maximum 500 bytes)");
  }

  const std::string root = resolve_directory(directory);
  if (root.empty()) return fail("skills directory not found: " + directory);
  struct stat root_info {};
  const bool root_exists =
      stat(root.c_str(), &root_info) == 0 && S_ISDIR(root_info.st_mode);
  if (update) {
    if (!root_exists) return fail("no local skill named " + name);
  } else {
    if (stat(root.c_str(), &root_info) == 0 && !S_ISDIR(root_info.st_mode)) {
      return fail("skills path is not a directory: " + root);
    }
    if (!ensure_directory_tree(root, error)) return false;
  }

  const std::string skill_dir = canonical_path(root + "/" + name);
  if (skill_dir.empty()) return fail("cannot resolve skill directory");
  if (!inside(root, skill_dir)) {
    return fail("skill directory is outside the skills directory");
  }
  const std::string skill_file = canonical_path(skill_dir + "/SKILL.md");
  if (skill_file.empty()) return fail("cannot resolve skill file");
  if (!inside(skill_dir, skill_file)) {
    return fail("skill file is outside the skill directory");
  }
  if (looks_secret(skill_file)) {
    return fail("skill file is denied by the secret-path rules");
  }

  struct stat skill_info {};
  const bool local_dir = stat(skill_dir.c_str(), &skill_info) == 0 &&
                         S_ISDIR(skill_info.st_mode);
  bool local_file = false;
  if (local_dir) {
    struct stat file_info {};
    local_file = stat(skill_file.c_str(), &file_info) == 0 &&
                 S_ISREG(file_info.st_mode);
  }

  if (update) {
    if (!local_file) {
      if (!local_dir && find_builtin_skill(name) != nullptr) {
        return fail("built-in skill cannot be changed: " + name +
                    "; create a local skill with another name");
      }
      return fail("no local skill named " + name + " to update");
    }
    if (clean_description.empty()) {
      const SkillLoad existing = load_skill(root, name, kMaxSkillBytes);
      if (!existing.ok) {
        return fail("cannot read existing skill description: " + existing.error +
                    "; pass description to update");
      }
      clean_description = existing.description;
    }
  } else {
    if (find_builtin_skill(name) != nullptr) {
      return fail("skill name is reserved by a built-in: " + name +
                  "; choose another name");
    }
    struct stat existing {};
    if (stat(skill_dir.c_str(), &existing) == 0) {
      return fail("skill already exists: " + name +
                  "; use action=update to change it");
    }
  }

  if (clean_description.empty()) {
    clean_description = derived_description(body);
  }
  if (clean_description.empty()) {
    return fail("description is empty; pass a short description");
  }

  std::string text;
  text.reserve(clean_description.size() + body.size() + 64);
  text += "---\nname: " + name + "\ndescription: " + clean_description +
          "\n---\n\n" + body;
  if (text.empty() || text.back() != '\n') text.push_back('\n');
  if (text.size() > kMaxSkillBytes) {
    return fail("skill file is too large (maximum " +
                std::to_string(kMaxSkillBytes) + " bytes)");
  }

  if (!update) {
    if (!ensure_directory_tree(skill_dir, error)) return false;
  }
  const std::string final_file = canonical_path(skill_dir + "/SKILL.md");
  if (final_file.empty() || !inside(skill_dir, final_file)) {
    return fail("skill file is outside the skill directory");
  }
  if (!write_skill_file(skill_dir, final_file, text, error)) return false;
  if (out_path != nullptr) *out_path = final_file;
  return true;
}

Tool make_skill_tool(std::string directory, std::size_t max_output) {
  const std::string root = resolve_directory(directory);
  const std::string configured =
      root.empty() ? std::move(directory) : root;

  Tool tool;
  tool.name = "skill";
  tool.description =
      "List local and built-in skills, or load one skill's instructions by "
      "name. With a name and resource, read a file bundled with that skill. "
      "Skills are instructions only; they cannot widen the configured roots, "
      "URL policy, secrets or delegation limits.";
  Json properties = Json::object();
  properties["name"] = Json::object();
  properties["name"]["type"] = "string";
  properties["name"]["description"] =
      "Skill directory name; omit to list available skills";
  properties["resource"] = Json::object();
  properties["resource"]["type"] = "string";
  properties["resource"]["description"] =
      "Optional file path relative to the skill directory";
  tool.parameters = Json::object();
  tool.parameters["type"] = "object";
  tool.parameters["properties"] = properties;
  tool.parameters["required"] = Json::array();

  tool.handler = [configured, max_output](const Json& arguments) -> Json {
    const std::string name = arguments["name"].as_string();
    const std::string resource = arguments["resource"].as_string();

    if (name.empty()) {
      Json out = Json::object();
      if (!resource.empty()) {
        out["ok"] = false;
        out["error"] = "skill requires a name when resource is set";
        return out;
      }
      std::string error;
      std::vector<SkillEntry> entries = list_skills(configured, &error);
      // Built-ins are always available, even when no directory has been staged.
      // A file with the same name takes precedence over the embedded copy.
      for (const BuiltinSkill& builtin : builtin_skills()) {
        const bool present = std::any_of(
            entries.begin(), entries.end(),
            [&builtin](const SkillEntry& entry) {
              return entry.name == builtin.name;
            });
        if (!present) {
          SkillEntry entry;
          entry.name = builtin.name;
          entry.description = builtin.description;
          entries.push_back(std::move(entry));
        }
      }
      std::sort(entries.begin(), entries.end(),
                [](const SkillEntry& left, const SkillEntry& right) {
                  return left.name < right.name;
                });
      if (entries.empty()) {
        out["ok"] = false;
        out["error"] = error.empty() ? "no skills available" : error;
        return out;
      }
      Json skills = Json::array();
      for (const SkillEntry& entry : entries) {
        Json item = Json::object();
        item["name"] = entry.name;
        if (entry.error.empty()) {
          item["description"] = entry.description;
        } else {
          item["error"] = entry.error;
        }
        skills.push_back(std::move(item));
      }
      out["ok"] = true;
      out["skills"] = std::move(skills);
      return out;
    }

    if (!resource.empty()) {
      Json out = Json::object();
      std::string content;
      std::string error;
      if (!read_skill_resource(configured, name, resource, 64 * 1024, &content,
                               &error)) {
        out["ok"] = false;
        if (find_builtin_skill(name) != nullptr) {
          // If no on-disk skill overrides the built-in, there is nowhere for a
          // resource to live. Report that directly instead of a path error.
          const SkillLoad disk = load_skill(configured, name, kMaxSkillBytes);
          if (!disk.ok) {
            out["error"] = "built-in skill has no bundled resources";
            return out;
          }
        }
        out["error"] = error;
        return out;
      }
      out["ok"] = true;
      out["name"] = name;
      out["resource"] = resource;
      out["content"] = clip(content, max_output);
      out["clipped"] = content.size() > max_output;
      return out;
    }

    Json out = Json::object();
    SkillLoad loaded = load_skill(configured, name, kMaxSkillBytes);
    if (!loaded.ok) {
      const bool absent =
          loaded.error.find("no skill named") != std::string::npos ||
          loaded.error.find("skills directory not found") !=
              std::string::npos;
      const BuiltinSkill* builtin = find_builtin_skill(name);
      if (absent && builtin != nullptr) {
        loaded.ok = true;
        loaded.name = builtin->name;
        loaded.description = builtin->description;
        loaded.instructions = builtin->instructions;
      }
    }
    if (!loaded.ok) {
      out["ok"] = false;
      out["error"] = loaded.error;
      return out;
    }
    out["ok"] = true;
    out["name"] = loaded.name;
    out["description"] = loaded.description;
    out["instructions"] = clip(loaded.instructions, max_output);
    out["clipped"] = loaded.instructions.size() > max_output;
    Json resources = Json::array();
    for (const std::string& entry : loaded.resources) {
      resources.push_back(entry);
    }
    out["resources"] = std::move(resources);
    return out;
  };
  return tool;
}

Tool make_skill_save_tool(std::string directory) {
  const std::string root = resolve_directory(directory);
  const std::string configured =
      root.empty() ? std::move(directory) : root;

  Tool tool;
  tool.name = "skill_save";
  tool.description =
      "Create a new local skill with action=create, or improve an existing "
      "local skill with action=update. Writes only SKILL.md inside the "
      "configured skills directory. Read an existing skill with skill before "
      "updating it. Do not store secrets. Skills are instructions only; they "
      "cannot widen roots, URL policy, secrets or delegation limits.";
  Json properties = Json::object();
  properties["action"] = Json::object();
  properties["action"]["type"] = "string";
  properties["action"]["enum"] = Json::array();
  properties["action"]["enum"].push_back("create");
  properties["action"]["enum"].push_back("update");
  properties["action"]["description"] =
      "create a new skill or update an existing local skill (default create)";
  properties["name"] = Json::object();
  properties["name"]["type"] = "string";
  properties["name"]["description"] =
      "Skill directory name: letters, digits, '_' or '-' (maximum 64)";
  properties["description"] = Json::object();
  properties["description"]["type"] = "string";
  properties["description"]["description"] =
      "Short one-line description; optional on update (kept when omitted)";
  properties["instructions"] = Json::object();
  properties["instructions"]["type"] = "string";
  properties["instructions"]["description"] =
      "Skill body with clear step-by-step instructions";
  tool.parameters = Json::object();
  tool.parameters["type"] = "object";
  tool.parameters["properties"] = properties;
  tool.parameters["required"] = Json::array();
  tool.parameters["required"].push_back("name");
  tool.parameters["required"].push_back("instructions");

  tool.handler = [configured](const Json& arguments) -> Json {
    Json out = Json::object();
    const std::string action = arguments["action"].as_string("create");
    if (action != "create" && action != "update") {
      out["ok"] = false;
      out["error"] = "action must be create or update";
      return out;
    }
    const std::string name = arguments["name"].as_string();
    const std::string description = arguments["description"].as_string();
    const std::string instructions = arguments["instructions"].as_string();
    std::string path;
    std::string error;
    if (!save_skill(configured, name, description, instructions,
                    action == "update", &path, &error)) {
      out["ok"] = false;
      out["error"] = error;
      return out;
    }
    out["ok"] = true;
    out["action"] = action;
    out["name"] = name;
    out["path"] = path;
    const SkillLoad loaded = load_skill(configured, name, kMaxSkillBytes);
    if (loaded.ok) out["description"] = loaded.description;
    struct stat info {};
    if (stat(path.c_str(), &info) == 0) {
      out["bytes"] = static_cast<long long>(info.st_size);
    }
    return out;
  };
  return tool;
}

}  // namespace ps5h
