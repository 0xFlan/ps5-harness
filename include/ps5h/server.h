#pragma once

#include <deque>
#include <memory>
#include <mutex>
#include <string>

#include "ps5h/agent.h"
#include "ps5h/checkpoint.h"
#include "ps5h/federation.h"
#include "ps5h/home_tile.h"
#include "ps5h/model_limits.h"
#include "ps5h/session.h"

namespace ps5h {

class ConsoleUi;
class PermissionManager;
class SessionArchive;

// Shared with the agent's log callback so the browser can poll live activity
// while a turn is running.
class ActivityLog {
 public:
  void add(const std::string& message);
  Json snapshot() const;
  void clear();

 private:
  mutable std::mutex mutex_;
  std::deque<std::string> entries_;
};

struct ServerOptions {
  int port = 8787;
  int https_port = 0;
  // UDP service discovery. 0 disables it; the HTTP discovery document is
  // always available at /.well-known/ps5h while the listener is running.
  int discovery_port = 8799;
  bool https = false;
  std::string token;
  std::string session_path;
  std::string build_id;
  std::string model;
  // Runtime model/endpoint changes use the same URL policy as model turns.
  UrlPolicy policy;
  std::string tls_cert;
  std::string tls_key;
  bool plan_mode = false;
  // The native desktop backend exposes only the API. It does not serve the
  // console HTML or its browser assets.
  bool native_desktop = false;
  std::size_t context_chars = kDefaultContextChars;
  // True when the person set the budget on the command line. A model that
  // publishes a larger window does not override that explicit choice.
  bool context_chars_fixed = false;
  // Shared sandbox and approval policy. The browser approval endpoint resolves
  // the same broker the agent waits on.
  std::shared_ptr<PermissionManager> permissions;
  // Bounded cross-session archive. Null disables recall persistence; the
  // read-only memory_recall tool is still registered when the main process has
  // an archive.
  std::shared_ptr<SessionArchive> archive;
  // /api/sessions/open rebuilds the prompt from the archived directory. The
  // base prompt has no current-directory context; the suffix carries any plan
  // overlay, so a reopened session keeps the policy of this process.
  std::string resume_base_prompt;
  std::string resume_suffix;
  std::string workspace_root;
  PathGuard read_guard;
  // Workspace snapshots and rewind. Null disables the checkpoint routes and
  // tools; the agent still runs normally.
  std::shared_ptr<CheckpointManager> checkpoints;
  // Used only for the local ShadowMountPlus registration API and the embedded
  // home-screen tile. It is empty in tests that do not need a network client.
  HttpFn http;
  HomeTileConfig home_tile;
  // The agent's own screen, shared with the screen_* tools. When it is null the
  // server has no console surface to drive.
  std::shared_ptr<ConsoleUi> ui;
  // LAN session mesh. When it is null the peer endpoints answer 503 and the
  // session still serves its own browser workspace.
  std::shared_ptr<PeerMesh> mesh;
  // Whether another session may start a turn here with POST /api/peer/ask.
  // Set false to let peers see this node but never act on it.
  bool allow_peer_turns = true;
  // Share this node's on-device model with token-authenticated peers. Off by
  // default: a provider key is never shared, and raw model compute is a
  // separate opt-in from peer turns.
  bool share_compute = false;
  // True only when this process actually started its on-console model runtime.
  // A remote-only node refuses a runtime switch to local with a clear error
  // instead of accepting a loopback endpoint that has no server behind it.
  bool local_runtime_ready = false;
  // Startup --compute-peer state. The server restores this provider when a
  // person or API call stops the route. It never contains a peer token.
  bool has_compute_fallback = false;
  ModelConfig compute_fallback;
};

// Serves the embedded single-page harness UI and its small JSON API. Blocks
// until the process is interrupted. Access requires the bearer token; the page
// itself is public so it can render the token prompt.
int run_server(const ServerOptions& options, Agent& agent, ChatSession& session,
               const AgentOptions& agent_options, const ToolRegistry& tools,
               const ActivityLog& activity, LogFn log);

}  // namespace ps5h
