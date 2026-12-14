#include "ps5h/subagents.h"

#include <dirent.h>
#include <sys/stat.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace ps5h {
namespace {

std::string join_path(const std::string& directory, const std::string& name) {
  if (directory.empty()) return name;
  if (directory.back() == '/') return directory + name;
  return directory + "/" + name;
}

bool usable_id(const std::string& id) {
  if (id.empty() || id.size() > 96) return false;
  for (unsigned char c : id) {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.') {
      continue;
    }
    return false;
  }
  return id != "." && id != "..";
}

bool ensure_directory(const std::string& path) {
  if (path.empty()) return false;
  if (::mkdir(path.c_str(), 0700) == 0) return true;
  if (errno == EEXIST) {
    struct stat info {};
    return ::stat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode);
  }
  if (errno != ENOENT) return false;
  const std::size_t slash = path.find_last_of('/');
  if (slash == std::string::npos || slash == 0) return false;
  if (!ensure_directory(path.substr(0, slash))) return false;
  if (::mkdir(path.c_str(), 0700) == 0) return true;
  return errno == EEXIST;
}

bool read_limited(const std::string& path, std::size_t limit, std::string* out) {
  out->clear();
  FILE* file = std::fopen(path.c_str(), "rb");
  if (file == nullptr) return false;
  char buffer[4096];
  while (out->size() < limit) {
    const std::size_t want = std::min(sizeof buffer, limit - out->size());
    const std::size_t got = std::fread(buffer, 1, want, file);
    if (got == 0) break;
    out->append(buffer, got);
  }
  const bool failed = std::ferror(file) != 0;
  std::fclose(file);
  return !failed;
}

bool write_file(const std::string& path, const std::string& text) {
  FILE* file = std::fopen(path.c_str(), "wb");
  if (file == nullptr) return false;
  const bool ok = std::fwrite(text.data(), 1, text.size(), file) == text.size();
  const bool closed = std::fclose(file) == 0;
  return ok && closed;
}

bool replace_file(const std::string& from, const std::string& to) {
#if defined(_WIN32)
  // The Windows CRT rename does not replace an existing file.
  ::remove(to.c_str());
#endif
  return std::rename(from.c_str(), to.c_str()) == 0;
}

}  // namespace

SubagentStore::SubagentStore(std::string directory,
                             std::shared_ptr<PermissionManager> permissions,
                             std::size_t max_children,
                             std::size_t max_file_bytes,
                             std::size_t max_total_bytes)
    : directory_(std::move(directory)),
      permissions_(std::move(permissions)),
      max_children_(std::max<std::size_t>(1, max_children)),
      max_file_bytes_(std::max<std::size_t>(1024, max_file_bytes)),
      max_total_bytes_(std::max<std::size_t>(max_file_bytes_, max_total_bytes)) {
  std::string guard_error;
  guard_ = PathGuard::from_roots({directory_}, &guard_error);
}

void SubagentStore::prune() const {
  if (directory_.empty()) return;
  DIR* dir = ::opendir(directory_.c_str());
  if (dir == nullptr) return;
  struct Entry {
    std::string path;
    long long modified;
    unsigned long long bytes;
  };
  std::vector<Entry> all;
  struct dirent* item = nullptr;
  while ((item = ::readdir(dir)) != nullptr) {
    const std::string name = item->d_name;
    if (name.size() < 6 || name.compare(name.size() - 5, 5, ".json") != 0) {
      continue;
    }
    const std::string path = join_path(directory_, name);
    if (!guard_.allows(path)) continue;
    struct stat info {};
    if (::stat(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode)) continue;
    all.push_back({path, static_cast<long long>(info.st_mtime),
                   static_cast<unsigned long long>(info.st_size)});
    if (all.size() >= max_children_ * 4) break;
  }
  ::closedir(dir);
  std::sort(all.begin(), all.end(), [](const Entry& left, const Entry& right) {
    if (left.modified != right.modified) return left.modified > right.modified;
    return left.path > right.path;
  });
  unsigned long long total = 0;
  for (std::size_t i = 0; i < all.size(); ++i) {
    total += all[i].bytes;
    if (i >= max_children_ || total > max_total_bytes_) {
      ::remove(all[i].path.c_str());
    }
  }
}

bool SubagentStore::save(const std::string& child_id,
                         const std::string& profile, const Json& messages,
                         std::string* error) {
  if (error != nullptr) error->clear();
  if (!enabled() || !usable_id(child_id)) {
    if (error != nullptr) *error = "subagent store is unavailable";
    return false;
  }
  const ApprovalDecision decision =
      permissions_->authorize_tool("subagent_resume", Json::object());
  if (!decision.allowed) {
    if (error != nullptr) *error = decision.reason;
    return false;
  }
  if (!ensure_directory(directory_)) {
    if (error != nullptr) *error = "cannot create the subagent store";
    return false;
  }
  Json record = Json::object();
  record["version"] = 1;
  record["child"] = child_id;
  record["profile"] = profile;
  record["messages"] = messages;
  const std::string encoded = record.dump();
  if (encoded.size() > max_file_bytes_) {
    if (error != nullptr) *error = "subagent record exceeds the size cap";
    return false;
  }
  const std::string path = join_path(directory_, child_id + ".json");
  if (!guard_.allows(path)) {
    if (error != nullptr) *error = "subagent path is outside its root";
    return false;
  }
  const std::string temporary = path + ".tmp";
  if (!write_file(temporary, encoded) || !replace_file(temporary, path)) {
    ::remove(temporary.c_str());
    if (error != nullptr) *error = "cannot write the subagent record";
    return false;
  }
  prune();
  return true;
}

bool SubagentStore::load(const std::string& child_id, std::string* profile,
                         Json* messages, std::string* error) const {
  if (error != nullptr) error->clear();
  if (!enabled() || !usable_id(child_id)) {
    if (error != nullptr) *error = "subagent store is unavailable";
    return false;
  }
  const ApprovalDecision decision =
      permissions_->authorize_tool("subagent_resume", Json::object());
  if (!decision.allowed) {
    if (error != nullptr) *error = decision.reason;
    return false;
  }
  const std::string path = join_path(directory_, child_id + ".json");
  if (!guard_.allows(path)) {
    if (error != nullptr) *error = "subagent path is outside its root";
    return false;
  }
  std::string text;
  if (!read_limited(path, max_file_bytes_, &text)) {
    if (error != nullptr) *error = "child state is missing or unreadable";
    return false;
  }
  Json record;
  try {
    record = Json::parse(text);
  } catch (const JsonError&) {
    if (error != nullptr) *error = "child state is not valid JSON";
    return false;
  }
  if (record["child"].as_string() != child_id ||
      !record["messages"].is_array()) {
    if (error != nullptr) *error = "child state is invalid";
    return false;
  }
  if (profile != nullptr) *profile = record["profile"].as_string();
  if (messages != nullptr) *messages = record["messages"];
  return true;
}

}  // namespace ps5h
