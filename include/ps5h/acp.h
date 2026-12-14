#pragma once

#include <atomic>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "ps5h/agent.h"
#include "ps5h/core.h"
#include "ps5h/json.h"
#include "ps5h/paths.h"
#include "ps5h/recall.h"
#include "ps5h/session.h"

namespace ps5h {

// Minimal Agent Client Protocol (ACP v1) server. It speaks line-delimited
// JSON-RPC over stdio and reuses this harness's Agent, tools, session and
// PermissionManager; ACP is a transport, not a second permission path.
class AcpServer {
 public:
  using Writer = std::function<void(const Json&)>;

  AcpServer(Agent& agent, const AgentOptions& options,
            std::shared_ptr<PermissionManager> permissions,
            std::shared_ptr<SessionArchive> archive,
            const PathGuard& read_guard, Writer writer,
            LogFn log = LogFn());

  // Handles one JSON-RPC message. Returns a response object, or null for a
  // notification. Tests call this directly; run() uses the same path.
  Json handle(const Json& message);

  // Reads stdin until EOF. Prompt requests run on workers so session/cancel and
  // permission responses can still be read while a model turn is active.
  int run();

  const std::shared_ptr<PermissionManager>& permissions() const {
    return permissions_;
  }

 private:
  struct PendingPermission {
    std::mutex mutex;
    std::condition_variable changed;
    bool done = false;
    bool allowed = false;
    std::string reason;
  };
  struct SessionState {
    std::shared_ptr<ChatSession> session;
    std::string cwd;
    std::shared_ptr<std::atomic<bool>> cancel;
    std::mutex turn;
  };

  bool can_load_sessions() const {
    return archive_ != nullptr && archive_->enabled();
  }
  // Base prompt plus the project instruction chain from the workspace root to
  // the requested cwd. The same bounded, guarded loader as the CLI is used.
  std::string prompt_for(const std::string& cwd) const;

  Json initialize(const Json& params);
  Json new_session(const Json& params);
  Json load_session(const Json& params);
  Json prompt(const Json& params);
  Json cancel(const Json& params);
  Json respond_permission(const Json& message);
  void send(const Json& message);
  void send_update(const std::string& session_id, const std::string& text);
  void send_permission_request(const ApprovalRequest& request,
                               const std::string& request_id, int timeout_ms,
                               PendingPermission* pending);
  std::shared_ptr<SessionState> find_session(const std::string& id);

  Agent& agent_;
  AgentOptions options_;
  std::shared_ptr<PermissionManager> permissions_;
  std::shared_ptr<SessionArchive> archive_;
  PathGuard read_guard_;
  Writer writer_;
  LogFn log_;
  std::mutex write_mutex_;
  std::mutex sessions_mutex_;
  std::map<std::string, std::shared_ptr<SessionState>> sessions_;
  std::mutex permissions_mutex_;
  std::map<std::string, std::shared_ptr<PendingPermission>> pending_;
  std::atomic<unsigned long long> next_request_{1};
  std::string active_session_;
  std::mutex active_session_mutex_;
};

}  // namespace ps5h
