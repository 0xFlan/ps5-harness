#include "ps5h/acp.h"

#include <chrono>
#include <exception>
#include <future>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "ps5h/context.h"
#include "ps5h/json.h"
#include "ps5h/paths.h"
#include "ps5h/session.h"

namespace ps5h {
namespace {

Json rpc_error(const Json& id, int code, const std::string& message) {
  Json out = Json::object();
  out["jsonrpc"] = "2.0";
  out["id"] = id;
  out["error"]["code"] = code;
  out["error"]["message"] = message;
  return out;
}

Json rpc_result(const Json& id, Json result) {
  Json out = Json::object();
  out["jsonrpc"] = "2.0";
  out["id"] = id;
  out["result"] = std::move(result);
  return out;
}

std::string text_from_prompt(const Json& prompt) {
  std::string text;
  if (!prompt.is_array()) return text;
  for (const Json& block : prompt.items()) {
    if (block["type"].as_string() != "text") continue;
    if (!text.empty()) text += "\n";
    text += block["text"].as_string();
  }
  return text;
}

bool inside_workspace(const std::string& workspace, const std::string& cwd) {
  if (workspace.empty()) return true;
  const std::string root = canonical_path(workspace);
  const std::string target = canonical_path(cwd);
  if (root.empty() || target.empty()) return false;
  if (target == root) return true;
  return target.size() > root.size() &&
         target.compare(0, root.size(), root) == 0 &&
         (root.back() == '/' || target[root.size()] == '/');
}

}  // namespace

AcpServer::AcpServer(Agent& agent, const AgentOptions& options,
                     std::shared_ptr<PermissionManager> permissions,
                     std::shared_ptr<SessionArchive> archive,
                     const PathGuard& read_guard, Writer writer, LogFn log)
    : agent_(agent),
      options_(options),
      permissions_(std::move(permissions)),
      archive_(std::move(archive)),
      read_guard_(read_guard),
      writer_(std::move(writer)),
      log_(std::move(log)) {
  if (permissions_) {
    permissions_->set_prompt([this](const ApprovalRequest& request,
                                    int timeout_ms) -> ApprovalDecision {
      auto pending = std::make_shared<PendingPermission>();
      const std::string request_id =
          "perm-" + std::to_string(++next_request_);
      {
        std::lock_guard<std::mutex> lock(permissions_mutex_);
        pending_[request_id] = pending;
      }
      send_permission_request(request, request_id, timeout_ms, pending.get());
      std::unique_lock<std::mutex> lock(pending->mutex);
      const bool ready = pending->changed.wait_for(
          lock, std::chrono::milliseconds(timeout_ms),
          [&pending]() { return pending->done; });
      ApprovalDecision decision;
      decision.prompted = true;
      decision.allowed = ready && pending->allowed;
      decision.timed_out = !ready;
      decision.reason = ready ? pending->reason : "approval timed out";
      {
        std::lock_guard<std::mutex> guard(permissions_mutex_);
        pending_.erase(request_id);
      }
      return decision;
    });
  }
}

std::shared_ptr<AcpServer::SessionState> AcpServer::find_session(
    const std::string& id) {
  std::lock_guard<std::mutex> lock(sessions_mutex_);
  const auto found = sessions_.find(id);
  return found == sessions_.end() ? nullptr : found->second;
}

void AcpServer::send(const Json& message) {
  std::lock_guard<std::mutex> lock(write_mutex_);
  if (writer_) writer_(message);
}

void AcpServer::send_update(const std::string& session_id,
                            const std::string& text) {
  if (text.empty()) return;
  Json update = Json::object();
  update["jsonrpc"] = "2.0";
  update["method"] = "session/update";
  update["params"]["sessionId"] = session_id;
  update["params"]["update"]["sessionUpdate"] = "agent_message_chunk";
  update["params"]["update"]["content"]["type"] = "text";
  update["params"]["update"]["content"]["text"] = text;
  send(update);
}

void AcpServer::send_permission_request(const ApprovalRequest& request,
                                        const std::string& request_id,
                                        int timeout_ms,
                                        PendingPermission* pending) {
  (void)pending;
  (void)timeout_ms;
  std::string session_id;
  {
    std::lock_guard<std::mutex> lock(active_session_mutex_);
    session_id = active_session_;
  }
  Json message = Json::object();
  message["jsonrpc"] = "2.0";
  // The ACP request id is also the pending key; the client's response resolves
  // exactly the waiter created above.
  message["id"] = request_id;
  message["method"] = "session/request_permission";
  message["params"]["sessionId"] = session_id;
  message["params"]["toolCall"]["toolCallId"] =
      request.id.empty() ? request_id : request.id;
  message["params"]["toolCall"]["title"] = request.summary.empty()
                                               ? request.tool
                                               : request.summary;
  message["params"]["toolCall"]["kind"] = "other";
  Json options = Json::array();
  Json allow = Json::object();
  allow["optionId"] = "allow";
  allow["name"] = "Allow once";
  allow["kind"] = "allow_once";
  options.push_back(std::move(allow));
  Json deny = Json::object();
  deny["optionId"] = "deny";
  deny["name"] = "Deny";
  deny["kind"] = "reject_once";
  options.push_back(std::move(deny));
  message["params"]["options"] = std::move(options);
  send(message);
}

Json AcpServer::respond_permission(const Json& message) {
  const Json& id = message["id"];
  const std::string key = id.is_string()
                              ? id.as_string()
                              : std::to_string(static_cast<long long>(
                                    id.as_number(0)));
  std::shared_ptr<PendingPermission> pending;
  {
    std::lock_guard<std::mutex> lock(permissions_mutex_);
    const auto found = pending_.find(key);
    if (found != pending_.end()) pending = found->second;
  }
  if (!pending) return Json();
  Json outcome = message["result"]["outcome"];
  const std::string option = outcome["optionId"].as_string();
  std::lock_guard<std::mutex> lock(pending->mutex);
  pending->allowed = option == "allow";
  pending->reason = pending->allowed ? "approved by the ACP client"
                                     : "denied by the ACP client";
  pending->done = true;
  pending->changed.notify_all();
  return Json();
}

std::string AcpServer::prompt_for(const std::string& cwd) const {
  if (read_guard_.empty()) return options_.system_prompt;
  std::string root;
  if (permissions_) root = permissions_->workspace();
  const std::string target = cwd.empty() ? root : cwd;
  if (root.empty()) root = target;
  if (root.empty() || target.empty()) return options_.system_prompt;
  const ContextLoad context = load_context_chain(root, target, read_guard_);
  if (context.files.empty() || context.block.empty()) {
    return options_.system_prompt;
  }
  if (log_) {
    log_("acp context: " + std::to_string(context.files.size()) +
         " file(s), " + std::to_string(context.bytes) + " bytes");
  }
  return options_.system_prompt + context.block;
}

Json AcpServer::initialize(const Json& params) {
  (void)params;
  Json result = Json::object();
  result["protocolVersion"] = 1;
  // Advertise loading only when an archive exists to reload from. A client
  // that sees true can then expect session/load to restore real history.
  result["agentCapabilities"]["loadSession"] = can_load_sessions();
  result["agentCapabilities"]["promptCapabilities"]["image"] = false;
  result["agentCapabilities"]["promptCapabilities"]["audio"] = false;
  result["agentCapabilities"]["promptCapabilities"]["embeddedContext"] = true;
  result["agentCapabilities"]["mcpCapabilities"]["http"] = true;
  result["agentCapabilities"]["mcpCapabilities"]["sse"] = true;
  result["agentInfo"]["name"] = "ps5-harness";
  result["agentInfo"]["version"] = "1";
  result["authMethods"] = Json::array();
  return result;
}

Json AcpServer::new_session(const Json& params) {
  const std::string cwd = params["cwd"].as_string();
  if (!cwd.empty() && permissions_ &&
      !inside_workspace(permissions_->workspace(), cwd)) {
    Json error = Json::object();
    error["code"] = -32602;
    error["message"] = "cwd is outside the configured workspace";
    return error;
  }
  auto state = std::make_shared<SessionState>();
  state->session = std::make_shared<ChatSession>();
  state->session->reset(prompt_for(cwd));
  state->cancel = std::make_shared<std::atomic<bool>>(false);
  Json result = Json::object();
  result["sessionId"] = state->session->id;
  {
    std::lock_guard<std::mutex> lock(sessions_mutex_);
    if (sessions_.size() >= 32) {
      Json error = Json::object();
      error["code"] = -32001;
      error["message"] = "too many ACP sessions";
      return error;
    }
    sessions_[state->session->id] = state;
  }
  return result;
}

Json AcpServer::load_session(const Json& params) {
  const std::string id = params["sessionId"].as_string();
  if (find_session(id)) {
    Json result = Json::object();
    result["sessionId"] = id;
    return result;
  }
  if (!can_load_sessions()) {
    Json error = Json::object();
    error["code"] = -32601;
    error["message"] =
        "session/load is unavailable: no session archive is configured";
    return error;
  }
  const std::string cwd = params["cwd"].as_string();
  if (!cwd.empty() && permissions_ &&
      !inside_workspace(permissions_->workspace(), cwd)) {
    Json error = Json::object();
    error["code"] = -32602;
    error["message"] = "cwd is outside the configured workspace";
    return error;
  }
  Json messages;
  std::string load_error;
  if (!archive_->load(id, &messages, &load_error)) {
    Json error = Json::object();
    error["code"] = -32602;
    error["message"] = "cannot reload the saved session: " + load_error;
    return error;
  }
  auto state = std::make_shared<SessionState>();
  state->session = std::make_shared<ChatSession>();
  const std::string prompt = prompt_for(cwd);
  state->session->reset(prompt);
  // Keep the saved id: the editor and the archive must name one session.
  state->session->id = id;
  state->session->system_prompt = prompt;
  state->session->messages = messages;
  if (state->session->messages[0]["role"].as_string() != "system") {
    Json rebuilt = Json::array();
    Json system = Json::object();
    system["role"] = "system";
    system["content"] = prompt;
    rebuilt.push_back(std::move(system));
    for (const Json& message : state->session->messages.items()) {
      rebuilt.push_back(message);
    }
    state->session->messages = std::move(rebuilt);
  } else {
    // The current process's prompt, including project instructions and any
    // plan-mode overlay, wins over stored text from an older run.
    state->session->messages[0]["content"] = prompt;
  }
  state->cancel = std::make_shared<std::atomic<bool>>(false);
  {
    std::lock_guard<std::mutex> lock(sessions_mutex_);
    if (sessions_.size() >= 32) {
      Json error = Json::object();
      error["code"] = -32001;
      error["message"] = "too many ACP sessions";
      return error;
    }
    sessions_[id] = state;
  }
  Json result = Json::object();
  result["sessionId"] = id;
  return result;
}

Json AcpServer::prompt(const Json& params) {
  const std::string session_id = params["sessionId"].as_string();
  auto state = find_session(session_id);
  if (!state) {
    Json error = Json::object();
    error["code"] = -32602;
    error["message"] = "unknown ACP session";
    return error;
  }
  const std::string text = text_from_prompt(params["prompt"]);
  if (text.empty() || text.size() > 32768) {
    Json error = Json::object();
    error["code"] = -32602;
    error["message"] = "prompt must contain 1..32768 bytes of text";
    return error;
  }
  {
    std::lock_guard<std::mutex> lock(active_session_mutex_);
    active_session_ = session_id;
  }
  std::lock_guard<std::mutex> turn(state->turn);
  state->cancel->store(false);
  AgentOptions options = options_;
  options.cancel = [state]() { return state->cancel->load(); };
  options.on_stream = [this, session_id](const std::string& delta) {
    send_update(session_id, delta);
  };
  std::string answer;
  std::string error;
  const bool ok = state->session->send(agent_, text, options, &answer, &error);
  if (archive_) {
    std::string archive_error;
    if (!archive_->save(state->session->id, state->session->messages,
                        &archive_error) &&
        log_) {
      log_("ACP session archive: " + archive_error);
    }
  }
  Json result = Json::object();
  result["stopReason"] = ok ? "end_turn"
                            : (state->cancel->load() ? "cancelled"
                                                     : "max_turn_requests");
  if (!error.empty() && log_) log_("ACP prompt: " + error);
  return result;
}

Json AcpServer::cancel(const Json& params) {
  const std::string session_id = params["sessionId"].as_string();
  auto state = find_session(session_id);
  if (state) state->cancel->store(true);
  return Json();
}

Json AcpServer::handle(const Json& message) {
  if (!message.is_object()) return Json();
  const Json& id = message["id"];
  const std::string method = message["method"].as_string();
  if (method.empty()) {
    if (message.contains("result")) return respond_permission(message);
    return Json();
  }
  if (method == "session/update") return Json();
  if (method == "session/cancel") {
    cancel(message["params"]);
    if (id.is_null()) return Json();
    return rpc_result(id, Json::object());
  }
  Json payload;
  if (method == "initialize") {
    payload = initialize(message["params"]);
  } else if (method == "authenticate") {
    payload = Json::object();
  } else if (method == "session/new") {
    payload = new_session(message["params"]);
  } else if (method == "session/load") {
    payload = load_session(message["params"]);
  } else if (method == "session/prompt") {
    payload = prompt(message["params"]);
  } else {
    if (id.is_null()) return Json();
    return rpc_error(id, -32601, "method not found");
  }
  if (id.is_null()) return Json();
  if (payload.is_object() && payload.contains("code") &&
      payload.contains("message") &&
      !payload.contains("sessionId") && !payload.contains("stopReason") &&
      !payload.contains("protocolVersion")) {
    return rpc_error(id, static_cast<int>(payload["code"].as_number(-32603)),
                     payload["message"].as_string("request failed"));
  }
  return rpc_result(id, std::move(payload));
}

int AcpServer::run() {
  constexpr std::size_t kMaxPromptWorkers = 32;
  std::vector<std::future<void>> workers;
  std::string line;
  while (std::getline(std::cin, line)) {
    // Reap completed turns so a long-lived editor cannot accumulate threads.
    for (auto it = workers.begin(); it != workers.end();) {
      if (it->wait_for(std::chrono::milliseconds(0)) ==
          std::future_status::ready) {
        it->get();
        it = workers.erase(it);
      } else {
        ++it;
      }
    }
    if (line.empty()) continue;
    Json message;
    try {
      message = Json::parse(line);
    } catch (const JsonError& failure) {
      Json error = rpc_error(Json(), -32700, failure.what());
      send(error);
      continue;
    }
    if (message["method"].as_string() == "session/prompt" &&
        !message["id"].is_null()) {
      if (workers.size() >= kMaxPromptWorkers) {
        send(rpc_error(message["id"], -32000,
                       "too many concurrent ACP prompts"));
        continue;
      }
      workers.emplace_back(std::async(std::launch::async, [this, message]() {
        const Json id = message["id"];
        try {
          const Json response = handle(message);
          if (!response.is_null()) {
            Json with_id = response;
            with_id["id"] = id;
            send(with_id);
          }
        } catch (const std::exception& failure) {
          send(rpc_error(id, -32603, failure.what()));
        }
      }));
      continue;
    }
    const Json response = handle(message);
    if (!response.is_null()) send(response);
  }
  {
    std::lock_guard<std::mutex> lock(sessions_mutex_);
    for (const auto& entry : sessions_) entry.second->cancel->store(true);
  }
  // Pending permission waits must not outlive stdio. Resolve them as denied
  // before joining prompt workers.
  std::vector<std::shared_ptr<PendingPermission>> waiting;
  {
    std::lock_guard<std::mutex> lock(permissions_mutex_);
    for (const auto& entry : pending_) waiting.push_back(entry.second);
  }
  for (const auto& pending : waiting) {
    std::lock_guard<std::mutex> lock(pending->mutex);
    pending->allowed = false;
    pending->reason = "ACP session closed before approval";
    pending->done = true;
    pending->changed.notify_all();
  }
  for (std::future<void>& worker : workers) {
    if (worker.valid()) worker.get();
  }
  return 0;
}

}  // namespace ps5h
