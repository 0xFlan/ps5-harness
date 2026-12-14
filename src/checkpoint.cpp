#include "ps5h/checkpoint.h"

#include "ps5h/platform.h"
#include "ps5h/sha256.h"

#if defined(_WIN32)
#include <direct.h>
#include <io.h>
#include <sys/stat.h>
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#if defined(_WIN32)
// The checkpoint code uses the POSIX directory API. These small wrappers give
// the same shape on Windows without pulling a filesystem library into the PS5
// build, which shares this source file.
struct dirent {
  std::string d_name;
};

struct DIR {
  HANDLE handle = INVALID_HANDLE_VALUE;
  WIN32_FIND_DATAA data{};
  dirent entry;
  bool first = true;
};

inline DIR* opendir(const char* path) {
  std::string pattern = path == nullptr ? std::string() : std::string(path);
  if (!pattern.empty() && pattern.back() != '/' && pattern.back() != '\\') {
    pattern.push_back('/');
  }
  pattern.push_back('*');
  auto* dir = new DIR();
  dir->handle = ::FindFirstFileA(pattern.c_str(), &dir->data);
  if (dir->handle == INVALID_HANDLE_VALUE) {
    delete dir;
    return nullptr;
  }
  return dir;
}

inline dirent* readdir(DIR* dir) {
  if (dir == nullptr) return nullptr;
  if (dir->first) {
    dir->first = false;
  } else if (!::FindNextFileA(dir->handle, &dir->data)) {
    return nullptr;
  }
  dir->entry.d_name = dir->data.cFileName;
  return &dir->entry;
}

inline int closedir(DIR* dir) {
  if (dir == nullptr) return -1;
  ::FindClose(dir->handle);
  delete dir;
  return 0;
}

#undef lstat
inline int lstat(const char* path, struct stat* info) {
  const int result = ::_stat64i32(path, reinterpret_cast<struct _stat64i32*>(info));
  if (result == 0) {
    const DWORD attributes = ::GetFileAttributesA(path);
    if (attributes != INVALID_FILE_ATTRIBUTES &&
        (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
      info->st_mode = static_cast<int>(0xA000);  // symlink or junction
    }
  }
  return result;
}

inline int rmdir(const char* path) { return ::_rmdir(path); }
inline int unlink(const char* path) { return ::_unlink(path); }

#ifndef S_ISDIR
#define S_ISDIR(mode) (((mode) & 0xF000) == 0x4000)
#endif
#ifndef S_ISREG
#define S_ISREG(mode) (((mode) & 0xF000) == 0x8000)
#endif
#ifndef S_ISLNK
#define S_ISLNK(mode) (((mode) & 0xF000) == 0xA000)
#endif
#endif  // _WIN32

namespace ps5h {
namespace {

constexpr std::size_t kMaxPath = 4096;
constexpr std::size_t kMaxDepth = 64;
constexpr std::size_t kMaxDiffEntries = 1000;
constexpr std::size_t kMaxManifestBytes = 2u * 1024u * 1024u;
constexpr std::size_t kMaxListedCheckpoints = 500;

struct FileInfo {
  std::string path;
  std::size_t size = 0;
  std::string hash;
};

bool safe_relative(const std::string& path) {
  if (path.empty() || path.size() > kMaxPath || path.front() == '/') return false;
  if (path.find('\\') != std::string::npos) return false;
  std::size_t begin = 0;
  while (begin <= path.size()) {
    const std::size_t end = path.find('/', begin);
    const std::string piece =
        path.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
    if (piece.empty() || piece == "." || piece == "..") return false;
    if (end == std::string::npos) break;
    begin = end + 1;
  }
  return true;
}

bool skipped_dir(const std::string& name) {
  return name == ".git" || name == ".deps" || name == ".ps5h" ||
         name == "build" || name == "node_modules" || name == "dist";
}

std::string join_path(const std::string& parent, const std::string& child) {
  if (parent.empty()) return child;
  if (parent.back() == '/') return parent + child;
  return parent + "/" + child;
}

bool read_file(const std::string& path, std::string* out, std::size_t cap,
               std::string* error) {
  FILE* file = std::fopen(path.c_str(), "rb");
  if (file == nullptr) {
    if (error != nullptr) *error = "cannot read " + path;
    return false;
  }
  out->clear();
  char buffer[8192];
  std::size_t got = 0;
  while ((got = std::fread(buffer, 1, sizeof buffer, file)) > 0) {
    if (out->size() + got > cap) {
      std::fclose(file);
      if (error != nullptr) *error = "checkpoint manifest exceeds its cap";
      return false;
    }
    out->append(buffer, got);
  }
  const bool failed = std::ferror(file) != 0;
  std::fclose(file);
  if (failed) {
    if (error != nullptr) *error = "cannot read " + path;
    return false;
  }
  return true;
}

bool write_file(const std::string& path, const std::string& data,
                std::string* error) {
  FILE* file = std::fopen(path.c_str(), "wb");
  if (file == nullptr) {
    if (error != nullptr) *error = "cannot write " + path;
    return false;
  }
  const std::size_t wrote = std::fwrite(data.data(), 1, data.size(), file);
  const bool flushed = std::fflush(file) == 0;
  const bool closed = std::fclose(file) == 0;
  if (wrote != data.size() || !flushed || !closed) {
    if (error != nullptr) *error = "short write on " + path;
    return false;
  }
  return true;
}

bool copy_file(const std::string& source, const std::string& destination,
               std::string* error) {
  std::string bytes;
  if (!read_file(source, &bytes, 64u * 1024u * 1024u, error)) return false;
  return write_file(destination, bytes, error);
}

bool make_dir(const std::string& path, std::string* error) {
  if (::mkdir(path.c_str(), 0700) == 0) return true;
  if (errno == EEXIST) return true;
  if (error != nullptr) *error = "cannot create checkpoint directory: " + path;
  return false;
}

bool make_dirs(const std::string& path, std::string* error) {
  std::string current;
  std::size_t index = 0;
  if (!path.empty() && path.front() == '/') {
    current = "/";
    index = 1;
  } else if (path.size() >= 2 && path[1] == ':') {
    current = path.substr(0, 2);
    index = 2;
    if (index < path.size() && (path[index] == '/' || path[index] == '\\')) {
      ++index;
    }
  }
  while (index <= path.size()) {
    const std::size_t slash = path.find('/', index);
    const std::string part =
        path.substr(index, slash == std::string::npos ? std::string::npos : slash - index);
    if (!part.empty()) {
      if (!current.empty() && current.back() != '/') current.push_back('/');
      current += part;
      if (!make_dir(current, error)) return false;
    }
    if (slash == std::string::npos) break;
    index = slash + 1;
  }
  return true;
}

bool remove_tree(const std::string& path) {
  struct stat info {};
  if (::lstat(path.c_str(), &info) != 0) return errno == ENOENT;
  if (!S_ISDIR(info.st_mode)) return std::remove(path.c_str()) == 0;
  DIR* dir = ::opendir(path.c_str());
  if (dir == nullptr) return false;
  bool ok = true;
  while (dirent* item = ::readdir(dir)) {
    const std::string name = item->d_name;
    if (name == "." || name == "..") continue;
    ok = remove_tree(join_path(path, name)) && ok;
  }
  ::closedir(dir);
  return ::rmdir(path.c_str()) == 0 && ok;
}

bool walk_files(const std::string& root, const std::string& relative,
                std::vector<FileInfo>* files, const CheckpointLimits& limits,
                std::size_t depth, std::string* error) {
  if (depth > kMaxDepth) {
    if (error != nullptr) *error = "checkpoint tree is too deep";
    return false;
  }
  const std::string directory = relative.empty() ? root : join_path(root, relative);
  DIR* dir = ::opendir(directory.c_str());
  if (dir == nullptr) {
    if (error != nullptr) *error = "cannot list " + directory;
    return false;
  }
  bool ok = true;
  while (dirent* item = ::readdir(dir)) {
    const std::string name = item->d_name;
    if (name == "." || name == "..") continue;
    const std::string child_relative =
        relative.empty() ? name : relative + "/" + name;
    if (child_relative.size() > kMaxPath) {
      if (error != nullptr) *error = "checkpoint path is too long";
      ok = false;
      break;
    }
    const std::string child = join_path(root, child_relative);
    struct stat info {};
    if (::lstat(child.c_str(), &info) != 0) {
      if (error != nullptr) *error = "cannot stat " + child;
      ok = false;
      break;
    }
    if (S_ISLNK(info.st_mode)) continue;  // never follow a link outside the root
    if (S_ISDIR(info.st_mode)) {
      if (skipped_dir(name)) continue;
      if (!walk_files(root, child_relative, files, limits, depth + 1, error)) {
        ok = false;
        break;
      }
      continue;
    }
    if (!S_ISREG(info.st_mode)) continue;
    if (looks_secret(child)) continue;
    const std::size_t size = static_cast<std::size_t>(info.st_size);
    if (size > limits.max_file_bytes) {
      if (error != nullptr) {
        *error = "checkpoint file exceeds the per-file cap: " + child_relative;
      }
      ok = false;
      break;
    }
    if (files->size() >= limits.max_files) {
      if (error != nullptr) *error = "checkpoint exceeds the file-count cap";
      ok = false;
      break;
    }
    const std::string hash = sha256_file_hex(child);
    if (hash.empty() && size != 0) {
      if (error != nullptr) *error = "cannot hash checkpoint file: " + child_relative;
      ok = false;
      break;
    }
    files->push_back(FileInfo{child_relative, size, hash});
  }
  ::closedir(dir);
  if (ok) {
    std::sort(files->begin(), files->end(),
              [](const FileInfo& left, const FileInfo& right) {
                return left.path < right.path;
              });
  }
  return ok;
}

std::string now_utc() {
  const std::time_t now = std::time(nullptr);
  std::tm value{};
#if defined(_WIN32)
  gmtime_s(&value, &now);
#else
  gmtime_r(&now, &value);
#endif
  char text[32];
  const std::size_t written = std::strftime(text, sizeof text, "%Y-%m-%dT%H:%M:%SZ", &value);
  return std::string(text, written);
}

std::string new_id() {
  static std::atomic<unsigned long long> sequence{0};
  const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::system_clock::now().time_since_epoch())
                          .count();
  return "cp-" + std::to_string(static_cast<long long>(millis)) + "-" +
         std::to_string(++sequence);
}

bool read_manifest(const std::string& path, Json* manifest, std::string* error) {
  std::string text;
  if (!read_file(path, &text, kMaxManifestBytes, error)) return false;
  try {
    *manifest = Json::parse(text);
  } catch (const JsonError& failure) {
    if (error != nullptr) *error = std::string("invalid checkpoint manifest: ") + failure.what();
    return false;
  }
  if (!manifest->is_object() || !(*manifest)["files"].is_array()) {
    if (error != nullptr) *error = "checkpoint manifest has no files";
    return false;
  }
  return true;
}

bool manifest_files(const Json& manifest, std::map<std::string, FileInfo>* out,
                    std::size_t* total_bytes, std::string* error) {
  out->clear();
  *total_bytes = 0;
  for (const Json& item : manifest["files"].items()) {
    if (!item.is_object()) {
      if (error != nullptr) *error = "invalid checkpoint file entry";
      return false;
    }
    FileInfo info;
    info.path = item["path"].as_string();
    info.size = static_cast<std::size_t>(item["size"].as_number(0));
    info.hash = item["sha256"].as_string();
    if (!safe_relative(info.path) || info.hash.empty()) {
      if (error != nullptr) *error = "invalid checkpoint file path or hash";
      return false;
    }
    if (out->count(info.path) != 0) {
      if (error != nullptr) *error = "duplicate checkpoint file path";
      return false;
    }
    out->emplace(info.path, info);
    *total_bytes += info.size;
  }
  return true;
}

}  // namespace

CheckpointManager::CheckpointManager(std::string workspace, PathGuard write_guard,
                                     CheckpointLimits limits)
    : workspace_(canonical_path(workspace)),
      write_guard_(std::move(write_guard)),
      limits_(limits) {
  if (workspace_.empty() || !write_guard_.allows(workspace_)) return;
  if (limits_.max_files == 0) limits_.max_files = 1;
  if (limits_.max_total_bytes == 0) limits_.max_total_bytes = 1;
  if (limits_.max_file_bytes == 0) limits_.max_file_bytes = 1;
  valid_ = true;
}

bool CheckpointManager::valid_id(const std::string& id) {
  if (id.empty() || id.size() > 80) return false;
  for (unsigned char c : id) {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9') || c == '-' || c == '_') {
      continue;
    }
    return false;
  }
  return true;
}

bool CheckpointManager::checkpoint_root(std::string* out, std::string* error) const {
  if (!valid_) {
    if (error != nullptr) *error = "checkpoint workspace is outside its write guard";
    return false;
  }
  const std::string root = join_path(workspace_, ".ps5h/checkpoints");
  if (!write_guard_.allows(root)) {
    if (error != nullptr) *error = "checkpoint directory is outside its write guard";
    return false;
  }
  *out = root;
  return true;
}

bool CheckpointManager::snapshot_dir(const std::string& id, std::string* out) const {
  std::string root;
  if (!checkpoint_root(&root, nullptr) || !valid_id(id)) return false;
  *out = join_path(root, id);
  return write_guard_.allows(*out);
}

bool CheckpointManager::create(std::string* id, std::string* error) const {
  std::lock_guard<std::mutex> lock(mutex_);
  if (error != nullptr) error->clear();
  if (id != nullptr) id->clear();
  std::string root;
  if (!checkpoint_root(&root, error)) return false;
  std::vector<FileInfo> files;
  if (!walk_files(workspace_, std::string(), &files, limits_, 0, error)) return false;
  std::size_t total = 0;
  for (const FileInfo& file : files) {
    if (file.size > limits_.max_total_bytes - std::min(total, limits_.max_total_bytes)) {
      if (error != nullptr) *error = "checkpoint exceeds the total byte cap";
      return false;
    }
    total += file.size;
  }
  if (!make_dirs(root, error)) return false;

  std::string chosen;
  std::string directory;
  for (int attempt = 0; attempt < 100; ++attempt) {
    chosen = new_id();
    if (!snapshot_dir(chosen, &directory)) {
      if (error != nullptr) *error = "invalid checkpoint id";
      return false;
    }
    if (::mkdir(directory.c_str(), 0700) == 0) break;
    if (errno != EEXIST) {
      if (error != nullptr) *error = "cannot create checkpoint";
      return false;
    }
    chosen.clear();
  }
  if (chosen.empty()) {
    if (error != nullptr) *error = "cannot allocate a checkpoint id";
    return false;
  }

  const std::string files_root = join_path(directory, "files");
  if (!make_dirs(files_root, error)) {
    remove_tree(directory);
    return false;
  }

  Json manifest = Json::object();
  manifest["version"] = 1;
  manifest["id"] = chosen;
  manifest["created_at"] = now_utc();
  manifest["files"] = Json::array();
  for (const FileInfo& file : files) {
    const std::string destination = join_path(files_root, file.path);
    const std::size_t slash = destination.find_last_of('/');
    if (slash != std::string::npos &&
        !make_dirs(destination.substr(0, slash), error)) {
      remove_tree(directory);
      return false;
    }
    if (!copy_file(join_path(workspace_, file.path), destination, error)) {
      remove_tree(directory);
      return false;
    }
    Json item = Json::object();
    item["path"] = file.path;
    item["size"] = static_cast<long long>(file.size);
    item["sha256"] = file.hash;
    manifest["files"].push_back(std::move(item));
  }
  if (!write_file(join_path(directory, "manifest.json"), manifest.dump(2), error)) {
    remove_tree(directory);
    return false;
  }
  if (id != nullptr) *id = chosen;
  return true;
}

bool CheckpointManager::list(std::vector<CheckpointInfo>* out,
                             std::string* error) const {
  std::lock_guard<std::mutex> lock(mutex_);
  if (error != nullptr) error->clear();
  out->clear();
  std::string root;
  if (!checkpoint_root(&root, error)) return false;
  DIR* dir = ::opendir(root.c_str());
  if (dir == nullptr) {
    if (errno == ENOENT) return true;
    if (error != nullptr) *error = "cannot list checkpoints";
    return false;
  }
  std::vector<CheckpointInfo> found;
  while (dirent* item = ::readdir(dir)) {
    const std::string id = item->d_name;
    if (!valid_id(id)) continue;
    Json manifest;
    std::string ignored;
    if (!load_manifest(id, &manifest, &ignored)) continue;
    CheckpointInfo info;
    info.id = id;
    info.created_at = manifest["created_at"].as_string();
    std::map<std::string, FileInfo> files;
    std::size_t bytes = 0;
    if (!manifest_files(manifest, &files, &bytes, &ignored)) continue;
    info.files = files.size();
    info.bytes = bytes;
    found.push_back(std::move(info));
    if (found.size() >= kMaxListedCheckpoints) break;
  }
  ::closedir(dir);
  std::sort(found.begin(), found.end(), [](const CheckpointInfo& left,
                                          const CheckpointInfo& right) {
    return left.id > right.id;
  });
  *out = std::move(found);
  return true;
}

bool CheckpointManager::load_manifest(const std::string& id, Json* manifest,
                                      std::string* error) const {
  std::string directory;
  if (!snapshot_dir(id, &directory)) {
    if (error != nullptr) *error = "invalid checkpoint id";
    return false;
  }
  return read_manifest(join_path(directory, "manifest.json"), manifest, error);
}

bool CheckpointManager::diff(const std::string& id, CheckpointDiff* out,
                             std::string* error) const {
  std::lock_guard<std::mutex> lock(mutex_);
  if (error != nullptr) error->clear();
  *out = CheckpointDiff{};
  Json manifest;
  if (!load_manifest(id, &manifest, error)) return false;
  std::map<std::string, FileInfo> before;
  std::size_t before_bytes = 0;
  if (!manifest_files(manifest, &before, &before_bytes, error)) return false;

  std::vector<FileInfo> after_files;
  if (!walk_files(workspace_, std::string(), &after_files, limits_, 0, error)) {
    return false;
  }
  std::map<std::string, FileInfo> after;
  for (const FileInfo& file : after_files) after.emplace(file.path, file);

  for (const auto& item : after) {
    const auto old = before.find(item.first);
    if (old == before.end()) {
      if (out->added.size() >= kMaxDiffEntries) {
        out->truncated = true;
      } else {
        out->added.push_back(CheckpointEntry{item.first, 0, item.second.size});
      }
    } else if (old->second.hash != item.second.hash ||
               old->second.size != item.second.size) {
      if (out->changed.size() >= kMaxDiffEntries) {
        out->truncated = true;
      } else {
        out->changed.push_back(CheckpointEntry{item.first, old->second.size,
                                               item.second.size});
      }
    }
  }
  for (const auto& item : before) {
    if (after.find(item.first) != after.end()) continue;
    if (out->deleted.size() >= kMaxDiffEntries) {
      out->truncated = true;
    } else {
      out->deleted.push_back(CheckpointEntry{item.first, item.second.size, 0});
    }
  }
  return true;
}

bool CheckpointManager::rewind(const std::string& id, std::string* error) const {
  std::lock_guard<std::mutex> lock(mutex_);
  if (error != nullptr) error->clear();
  Json manifest;
  if (!load_manifest(id, &manifest, error)) return false;
  std::map<std::string, FileInfo> saved;
  std::size_t saved_bytes = 0;
  if (!manifest_files(manifest, &saved, &saved_bytes, error)) return false;

  std::string directory;
  if (!snapshot_dir(id, &directory)) {
    if (error != nullptr) *error = "invalid checkpoint id";
    return false;
  }
  const std::string files_root = join_path(directory, "files");

  // Restore the recorded regular files first. A file that has become a
  // directory or a symlink is refused instead of being followed.
  for (const auto& item : saved) {
    const std::string destination = join_path(workspace_, item.first);
    if (!write_guard_.allows(destination)) {
      if (error != nullptr) *error = "checkpoint path escapes the write guard";
      return false;
    }
    struct stat existing {};
    if (::lstat(destination.c_str(), &existing) == 0 && S_ISDIR(existing.st_mode)) {
      if (error != nullptr) *error = "checkpoint target is a directory: " + item.first;
      return false;
    }
    const std::size_t slash = destination.find_last_of('/');
    if (slash != std::string::npos &&
        !make_dirs(destination.substr(0, slash), error)) {
      return false;
    }
    if (!copy_file(join_path(files_root, item.first), destination, error)) return false;
  }

  // Remove regular files created after the snapshot. Skipped directories,
  // secret-looking files and the checkpoint store are outside this scope.
  std::vector<FileInfo> current;
  if (!walk_files(workspace_, std::string(), &current, limits_, 0, error)) {
    return false;
  }
  for (const FileInfo& file : current) {
    if (saved.find(file.path) != saved.end()) continue;
    const std::string target = join_path(workspace_, file.path);
    if (!write_guard_.allows(target)) continue;
    if (std::remove(target.c_str()) != 0) {
      if (error != nullptr) *error = "cannot remove added file: " + file.path;
      return false;
    }
  }
  return true;
}

void register_checkpoint_tools(
    ToolRegistry& registry,
    const std::shared_ptr<CheckpointManager>& checkpoints) {
  if (!checkpoints) return;
  auto error_json = [](const std::string& operation,
                       const std::string& error) {
    Json out = Json::object();
    out["ok"] = false;
    out["operation"] = operation;
    out["error"] = error;
    return out;
  };

  {
    Tool tool;
    tool.name = "checkpoint_create";
    tool.description =
        "Save a bounded snapshot of the workspace before a risky or large edit. "
        "The snapshot is stored under .ps5h/checkpoints.";
    tool.parameters["type"] = "object";
    tool.parameters["properties"] = Json::object();
    tool.timeout_ms = 60000;
    tool.handler = [checkpoints, error_json](const Json&) -> Json {
      std::string id;
      std::string error;
      if (!checkpoints->create(&id, &error)) {
        return error_json("create", error);
      }
      Json out = Json::object();
      out["ok"] = true;
      out["id"] = id;
      return out;
    };
    registry.add(std::move(tool));
  }

  {
    Tool tool;
    tool.name = "checkpoint_list";
    tool.description = "List saved workspace checkpoints, newest first.";
    tool.parameters["type"] = "object";
    tool.parameters["properties"] = Json::object();
    tool.timeout_ms = 10000;
    tool.handler = [checkpoints, error_json](const Json&) -> Json {
      std::vector<CheckpointInfo> list;
      std::string error;
      if (!checkpoints->list(&list, &error)) return error_json("list", error);
      Json items = Json::array();
      for (const CheckpointInfo& info : list) {
        Json item = Json::object();
        item["id"] = info.id;
        item["created_at"] = info.created_at;
        item["files"] = static_cast<long long>(info.files);
        item["bytes"] = static_cast<long long>(info.bytes);
        items.push_back(std::move(item));
      }
      Json out = Json::object();
      out["ok"] = true;
      out["checkpoints"] = items;
      return out;
    };
    registry.add(std::move(tool));
  }

  {
    Tool tool;
    tool.name = "checkpoint_diff";
    tool.description =
        "Compare a checkpoint with the current workspace. Shows added, changed "
        "and deleted files.";
    tool.parameters["type"] = "object";
    tool.parameters["properties"] = Json::object();
    tool.parameters["properties"]["id"] = Json::object();
    tool.parameters["properties"]["id"]["type"] = "string";
    tool.parameters["properties"]["id"]["description"] = "Checkpoint id.";
    tool.parameters["required"] = Json::array();
    tool.parameters["required"].push_back("id");
    tool.timeout_ms = 60000;
    tool.handler = [checkpoints, error_json](const Json& arguments) -> Json {
      CheckpointDiff diff;
      std::string error;
      if (!checkpoints->diff(arguments["id"].as_string(), &diff, &error)) {
        return error_json("diff", error);
      }
      auto rows = [](const std::vector<CheckpointEntry>& entries) {
        Json out = Json::array();
        for (const CheckpointEntry& entry : entries) {
          Json item = Json::object();
          item["path"] = entry.path;
          item["before_bytes"] = static_cast<long long>(entry.before_bytes);
          item["after_bytes"] = static_cast<long long>(entry.after_bytes);
          out.push_back(std::move(item));
        }
        return out;
      };
      Json out = Json::object();
      out["ok"] = true;
      out["added"] = rows(diff.added);
      out["changed"] = rows(diff.changed);
      out["deleted"] = rows(diff.deleted);
      out["truncated"] = diff.truncated;
      return out;
    };
    registry.add(std::move(tool));
  }

  {
    Tool tool;
    tool.name = "checkpoint_rewind";
    tool.description =
        "Restore the workspace to a checkpoint. Files added after the snapshot "
        "are removed and changed files are restored.";
    tool.parameters["type"] = "object";
    tool.parameters["properties"] = Json::object();
    tool.parameters["properties"]["id"] = Json::object();
    tool.parameters["properties"]["id"]["type"] = "string";
    tool.parameters["properties"]["id"]["description"] = "Checkpoint id.";
    tool.parameters["required"] = Json::array();
    tool.parameters["required"].push_back("id");
    tool.timeout_ms = 120000;
    tool.handler = [checkpoints, error_json](const Json& arguments) -> Json {
      std::string error;
      if (!checkpoints->rewind(arguments["id"].as_string(), &error)) {
        return error_json("rewind", error);
      }
      Json out = Json::object();
      out["ok"] = true;
      out["id"] = arguments["id"].as_string();
      return out;
    };
    registry.add(std::move(tool));
  }
}

}  // namespace ps5h
