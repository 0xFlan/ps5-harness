#pragma once

#include <cstddef>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "ps5h/core.h"
#include "ps5h/json.h"
#include "ps5h/paths.h"

namespace ps5h {

// Bounded workspace snapshots. A checkpoint lives under
// <workspace>/.ps5h/checkpoints/<id>/ and never follows a symlink. The manager
// is deliberately independent from the agent: callers can expose it as tools or
// HTTP endpoints, and the shared permission gate still decides whether the
// caller may create or rewind one.
struct CheckpointLimits {
  std::size_t max_files = 2000;
  std::size_t max_total_bytes = 64ull * 1024ull * 1024ull;
  std::size_t max_file_bytes = 8ull * 1024ull * 1024ull;
};

struct CheckpointInfo {
  std::string id;
  std::string created_at;
  std::size_t files = 0;
  std::size_t bytes = 0;
};

struct CheckpointEntry {
  std::string path;
  std::size_t before_bytes = 0;
  std::size_t after_bytes = 0;
};

struct CheckpointDiff {
  std::vector<CheckpointEntry> added;
  std::vector<CheckpointEntry> changed;
  std::vector<CheckpointEntry> deleted;
  bool truncated = false;
};

class CheckpointManager {
 public:
  // workspace must be an existing absolute directory and write_guard must allow
  // it. The checkpoint directory is created on the first create() call.
  CheckpointManager(std::string workspace, PathGuard write_guard,
                    CheckpointLimits limits = CheckpointLimits());

  bool valid() const { return valid_; }
  const std::string& workspace() const { return workspace_; }
  const CheckpointLimits& limits() const { return limits_; }

  // Creates a snapshot. On failure the partial snapshot directory is removed.
  bool create(std::string* id, std::string* error) const;

  // Lists complete snapshots, newest first.
  bool list(std::vector<CheckpointInfo>* out, std::string* error) const;

  // Compares a snapshot with the current workspace. Output is capped at 1000
  // entries per category, and truncated is set when a category was cut.
  bool diff(const std::string& id, CheckpointDiff* out, std::string* error) const;

  // Restores regular files and removes regular files added since the snapshot
  // inside the checkpointed workspace scope. Skipped directories and
  // secret-looking files are never touched.
  bool rewind(const std::string& id, std::string* error) const;

  static bool valid_id(const std::string& id);

 private:
  bool snapshot_dir(const std::string& id, std::string* out) const;
  bool checkpoint_root(std::string* out, std::string* error) const;
  bool load_manifest(const std::string& id, Json* manifest,
                     std::string* error) const;

  std::string workspace_;
  PathGuard write_guard_;
  CheckpointLimits limits_;
  bool valid_ = false;
  // Tool calls can run in parallel. One snapshot or rewind at a time keeps a
  // checkpoint consistent with the workspace it records.
  mutable std::mutex mutex_;
};

// Adds checkpoint_create, checkpoint_list, checkpoint_diff and
// checkpoint_rewind. The agent permission gate still checks every call; the
// mutating names are listed in core.cpp and permissions.cpp.
void register_checkpoint_tools(
    ToolRegistry& registry,
    const std::shared_ptr<CheckpointManager>& checkpoints);

}  // namespace ps5h
