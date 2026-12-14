#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "ps5h/paths.h"

namespace ps5h {

// A project instruction file loaded from the workspace root. Context files are
// user-owned guidance, not a permission grant: every tool call still goes
// through the configured roots, URL policy, secrets and limits.
struct ContextFile {
  std::string name;
  std::string path;
  std::string text;
  bool truncated = false;
};

struct ContextLoad {
  std::vector<ContextFile> files;
  std::string block;
  std::size_t bytes = 0;
};

// Loads AGENTS.md, CLAUDE.md, .hermes.md, SOUL.md and .cursorrules from
// `directory`. The read guard is checked before each file, so a symlink that
// leaves the configured roots is ignored. Each file and the total block are
// capped; a cap sets `truncated` instead of growing the prompt without bound.
ContextLoad load_context_files(const std::string& directory,
                               const PathGuard& read_guard,
                               std::size_t max_total_bytes = 32768,
                               std::size_t max_file_bytes = 16384);

// Same formats, walked from the workspace root down to `cwd`, so a project
// can keep instructions next to the code being edited. `@relative/path` lines
// are imported Claude Code style, up to 4 levels and 48 files. Imports are
// cycle-safe and pass the same read guard and secret-name policy.
ContextLoad load_context_chain(const std::string& workspace_root,
                               const std::string& cwd,
                               const PathGuard& read_guard,
                               std::size_t max_total_bytes = 32768,
                               std::size_t max_file_bytes = 16384);

}  // namespace ps5h
