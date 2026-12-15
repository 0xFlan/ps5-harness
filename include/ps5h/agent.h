#pragma once

#include <functional>
#include <string>
#include <vector>

#include "ps5h/core.h"
#include "ps5h/model_limits.h"
#include "ps5h/policy.h"
#include "ps5h/pool.h"
#include "ps5h/runtime.h"
#include "ps5h/secrets.h"

namespace ps5h {

class PermissionManager;

struct ModelConfig {
  std::string base_url = "https://api.openai.com/v1";
  std::string model = "gpt-4o-mini";
  // The local model mode starts llama.cpp inside this process. It is
  // loopback-only, cleartext-only and sends no Authorization header. The
  // default remains a remote HTTPS provider; this is an explicit opt-in.
  bool local_model = false;
  std::string local_model_path;
  int local_model_port = 18081;
  int local_model_threads = 4;
  // The full tool schema set is about 5.5k tokens for most local models, so a
  // 4k window cannot start a normal turn. 8192 leaves room for a reply.
  int local_model_context = 8192;
  std::string api_key_env = "PS5H_API_KEY";
  // Optional console-friendly fallback for a loader that cannot set env vars.
  // The key itself is never stored in the config; this is only a path.
  std::string api_key_file;
  // Set only by the peer-compute route. A non-empty compute_peer sends
  // completions to that peer's /api/compute/v1 endpoint instead of a provider.
  // The bearer token lives in Agent::compute_token_, not here: this struct is
  // copied into shared state and its fields are returned to the browser.
  std::string compute_peer;
  double temperature = 0.2;
  int max_tokens = 0;
  // Published model limits. Zero means unknown: the harness then leaves the
  // provider default in place instead of inventing a smaller one. A positive
  // value is a ceiling the model advertises, never a harness policy.
  int max_output_tokens = 0;
  int context_window = 0;
  int request_timeout_seconds = 0;
  // Optional hint for providers that expose reasoning effort. Empty leaves
  // the provider default unchanged. Every value from none to max is accepted
  // and forwarded unchanged; see model_limits.h.
  std::string reasoning_effort;
};

// One peer in an automatic LAN compute pool. The token belongs to that peer
// link and is sent only to that peer's fixed /api/compute/v1 path.
struct ComputeRoute {
  std::string peer;
  std::string origin;
  std::string token;
  std::string model;
};

struct AgentOptions {
  int max_steps = 32;
  std::string system_prompt;
  // Optional live assistant-text sink. The agent asks the provider for SSE and
  // emits text deltas as they arrive. A provider that ignores stream=true still
  // works; its final text is emitted once.
  std::function<void(const std::string&)> on_stream;
  // Cooperative stop. It is polled during the model request, before tool
  // execution and between steps. A cancelled turn never runs a pending tool.
  std::function<bool()> cancel;
  // Optional lifecycle hook callback. It must return {"ok":true} to continue;
  // the host supplies a HookRunner, which routes every command through the
  // permission layer. A null callback means no hooks are configured.
  std::function<Json(const std::string&, const Json&)> on_hook;
};

// Usage for one agent run. A delegator charges the child's own steps/tokens
// through its shared budget; this struct does not include grandchildren.
struct AgentRunStats {
  int steps = 0;
  long long prompt_tokens = 0;
  long long completion_tokens = 0;
  long long total_tokens = 0;
  bool usage_reported = false;
  bool usage_complete = true;  // every completion in this run reported usage
  bool cancelled = false;
};

class Agent {
 public:
  Agent(ModelConfig config, HttpFn http, ToolRegistry& registry, EnvFn env, LogFn log,
        LogFn say, UrlPolicy policy, SecretSet secrets,
        RuntimeBudget budget = RuntimeBudget{});

  bool run(const std::string& prompt, const AgentOptions& options,
           AgentRunStats* stats = nullptr);

  // Continues an existing OpenAI-style message array. The caller owns the
  // system message and prior turns; this appends the assistant/tool messages
  // for the new turn. `answer` receives the final assistant text.
  bool run_messages(Json* messages, const AgentOptions& options,
                    AgentRunStats* stats = nullptr,
                    std::string* answer = nullptr);

  // Compresses a transcript into a bounded summary for context rollover.
  // Uses no tools and no recursive agent run.
  std::string summarize(const std::string& transcript);

  // Answers one MCP sampling/createMessage request with this agent's provider.
  // The MCP runtime calls it only after the server is trusted; no tools are
  // exposed to the sampled reply.
  Json sample(const Json& params);
  int workers() const { return executor_.workers(); }

  // The browser server changes the provider between turns. These accessors are
  // not independently synchronized; callers must serialize an update with
  // run/run_messages (the server holds its chat mutex for both).
  ModelConfig model_config() const { return config_; }
  void set_model_config(const ModelConfig& config) { config_ = config; }
  // Optional approval/sandbox gate. It is checked before every tool handler.
  // A null gate is the legacy permissive path used by isolated unit tests.
  void set_permissions(PermissionManager* permissions) {
    permissions_ = permissions;
  }
  void set_api_key_override(const std::string& key);
  // The peer token is never part of ModelConfig or model_json. Callers set it
  // only when they install a validated compute route, and clear it when they
  // leave that route.
  void set_compute_token(const std::string& token);
  // Set a pool of validated compute peers. The agent tries them in order and
  // moves to the next when a peer is busy, unreachable or returns an error.
  // An empty list returns to the single-route behavior.
  void set_compute_routes(std::vector<ComputeRoute> routes);

 private:
  Json completion(const Json& messages, AgentRunStats* stats,
                  bool include_tools = true,
                  const AgentOptions* options = nullptr);

  ModelConfig config_;
  HttpFn http_;
  ToolRegistry& registry_;
  EnvFn env_;
  LogFn log_;
  LogFn say_;
  UrlPolicy policy_;
  SecretSet secrets_;
  RuntimeBudget budget_;
  ToolExecutor executor_;
  PermissionManager* permissions_ = nullptr;
  std::string api_key_override_;
  std::string compute_token_;
  std::vector<ComputeRoute> compute_routes_;
};

}  // namespace ps5h
