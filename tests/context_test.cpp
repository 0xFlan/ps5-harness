#include "ps5h/context.h"

#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

void write_text(const std::filesystem::path& path, const std::string& text) {
  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  file << text;
}

}  // namespace

int main() {
  namespace fs = std::filesystem;
  std::error_code error;
  const fs::path root =
      fs::temp_directory_path() /
      ("ps5h-context-" +
       std::to_string(std::chrono::steady_clock::now()
                          .time_since_epoch()
                          .count()));
  fs::remove_all(root, error);
  fs::create_directories(root, error);
  assert(!error);

  write_text(root / ".hermes.md", "HERMES RULE\n");
  write_text(root / "AGENTS.md", "AGENT RULE\n");
  write_text(root / "CLAUDE.md", "CLAUDE RULE\n");
  write_text(root / "unrelated.md", "DO NOT LOAD\n");

  std::string guard_error;
  const ps5h::PathGuard guard =
      ps5h::PathGuard::from_roots({root.string()}, &guard_error);
  assert(!guard.empty());

  const ps5h::ContextLoad loaded =
      ps5h::load_context_files(root.string(), guard);
  assert(loaded.files.size() == 3);
  assert(loaded.files[0].name == ".hermes.md");
  assert(loaded.files[1].name == "AGENTS.md");
  assert(loaded.files[2].name == "CLAUDE.md");
  assert(loaded.block.find("HERMES RULE") != std::string::npos);
  assert(loaded.block.find("AGENT RULE") != std::string::npos);
  assert(loaded.block.find("CLAUDE RULE") != std::string::npos);
  assert(loaded.block.find("DO NOT LOAD") == std::string::npos);
  assert(loaded.block.find("permission grant") != std::string::npos);

  // The caps apply to the file and to the complete block.
  const ps5h::ContextLoad capped =
      ps5h::load_context_files(root.string(), guard, 24, 8);
  assert(capped.bytes <= 24);
  assert(capped.block.find("[file truncated") != std::string::npos);
  assert(capped.files.size() == 3);

  // A symlink out of the workspace is ignored even when its name matches a
  // context file.
  const fs::path outside = root.parent_path() / (root.filename().string() + "-outside.md");
  write_text(outside, "OUTSIDE SECRET\n");
  fs::create_symlink(outside, root / "SOUL.md", error);
  if (!error) {
    const ps5h::ContextLoad linked =
        ps5h::load_context_files(root.string(), guard);
    assert(linked.files.size() == 3);
    assert(linked.block.find("OUTSIDE SECRET") == std::string::npos);
  }

  // AGENTS.override.md replaces the plain AGENTS.md for this workspace.
  write_text(root / "AGENTS.override.md", "OVERRIDE RULE\n");
  const ps5h::ContextLoad overridden =
      ps5h::load_context_files(root.string(), guard);
  assert(overridden.files.size() == 3);
  assert(overridden.block.find("OVERRIDE RULE") != std::string::npos);
  assert(overridden.block.find("AGENT RULE") == std::string::npos);

  // The Codex/Claude Code layout: a root file imports another file, and a
  // nested directory adds its own instructions. The chain is root -> cwd and
  // imported files are deduplicated even when an import cycles back.
  const fs::path chain = root / "chain";
  fs::create_directories(chain / "sub", error);
  assert(!error);
  write_text(chain / "AGENTS.md", "ROOT CHAIN\n@shared.md\n@AGENTS.md\n");
  write_text(chain / "shared.md", "IMPORTED CHAIN\n");
  write_text(chain / "sub" / "CLAUDE.md", "NESTED CHAIN\n");
  const ps5h::PathGuard chain_guard =
      ps5h::PathGuard::from_roots({chain.string()}, &guard_error);
  assert(!chain_guard.empty());
  const ps5h::ContextLoad nested = ps5h::load_context_chain(
      chain.string(), (chain / "sub").string(), chain_guard);
  assert(nested.files.size() == 3);
  assert(nested.block.find("ROOT CHAIN") != std::string::npos);
  assert(nested.block.find("IMPORTED CHAIN") != std::string::npos);
  assert(nested.block.find("NESTED CHAIN") != std::string::npos);
  assert(nested.block.find("ROOT CHAIN") < nested.block.find("NESTED CHAIN"));

  fs::remove_all(root, error);
  fs::remove(outside, error);
  return 0;
}
