#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include "ps5h/core.h"
#include "ps5h/json.h"
#include "ps5h/paths.h"
#include "ps5h/permissions.h"

namespace ps5h {

// One archived session. `cwd` is the directory the session ran in, so
// --continue can choose the newest session for one project folder.
struct SessionRecord {
  std::string id;
  std::string cwd;
  long long updated = 0;
  Json messages = Json::array();
};

// One row for --list-sessions and the browser history column. `title` is the
// first user line, clipped to one line; `turns` counts user messages.
struct SessionSummary {
  std::string id;
  std::string cwd;
  std::string title;
  std::size_t turns = 0;
  long long updated = 0;
};

// Bounded on-disk archive of recent sessions. One JSON file per session holds
// the last messages, so a later session can recall decisions without scanning
// an unbounded history. The archive is written only through the permission
// layer and every file is capped.
class SessionArchive {
 public:
  SessionArchive(std::string directory,
                 std::shared_ptr<PermissionManager> permissions,
                 std::size_t max_sessions = 64,
                 std::size_t max_file_bytes = 65536,
                 std::size_t max_total_bytes = 8u * 1024u * 1024u);

  bool enabled() const { return !directory_.empty() && permissions_ != nullptr; }
  const std::string& directory() const { return directory_; }

  // Persists the last (bounded) messages for one session. A read-only run is
  // denied by the same gate as fs_write, so it leaves no archive behind.
  bool save(const std::string& session_id, const Json& messages,
            std::string* error, const std::string& cwd = std::string());

  // Reloads one saved session with its messages and recorded cwd. Returns
  // false when the archive is unavailable, the id is not usable, or the record
  // fails its bounds. The read passes the archive root guard and the file cap.
  bool load(const std::string& session_id, SessionRecord* record,
            std::string* error) const;

  // Newest saved session whose recorded cwd matches. Corrupt records are
  // skipped, so one bad file cannot block --continue. An empty cwd chooses the
  // newest session overall.
  bool latest(const std::string& cwd, std::string* session_id,
              std::string* error) const;

  // Newest-first summaries, at most `limit` records. Corrupt records are
  // skipped so one bad file cannot hide the rest of the list.
  std::vector<SessionSummary> list(std::size_t limit,
                                   std::string* error) const;

  // Literal, case-insensitive search across archived messages. The scan stops
  // at max_sessions files and each file is read with a hard cap.
  Json search(const std::string& query, std::size_t limit,
              std::string* error) const;

  // A small prompt block naming the most recent sessions (never transcript
  // bodies), so the model knows recall is available. Empty when no archive.
  std::string recent_prompt(std::size_t max_sessions = 5) const;

 private:
  struct Entry {
    std::string path;
    long long modified = 0;
    unsigned long long bytes = 0;
  };
  std::vector<Entry> entries(std::string* error) const;
  bool read_record(const std::string& path, SessionRecord* record,
                   std::string* error) const;
  void prune() const;

  std::string directory_;
  PathGuard guard_;
  std::shared_ptr<PermissionManager> permissions_;
  std::size_t max_sessions_ = 64;
  std::size_t max_file_bytes_ = 65536;
  std::size_t max_total_bytes_ = 8u * 1024u * 1024u;
};

// The "memory_recall" tool. It is read-only and always routes through the
// agent's tool gate; the handler also re-checks the permission manager so a
// direct call cannot bypass plan-mode denial.
Tool make_memory_recall_tool(std::shared_ptr<SessionArchive> archive);

}  // namespace ps5h
