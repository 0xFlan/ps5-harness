#pragma once

#include <functional>
#include <string>
#include <vector>

#include "ps5h/json.h"

namespace ps5h {

// Launches the harness backend and talks to its local JSON API. The native
// desktop windows use this instead of a browser or an embedded WebView.
class DesktopClient {
 public:
  DesktopClient();
  ~DesktopClient();

  DesktopClient(const DesktopClient&) = delete;
  DesktopClient& operator=(const DesktopClient&) = delete;

  // Starts the backend on a free loopback port. Returns false and fills error
  // when the backend cannot start or does not become healthy. Extra arguments
  // are passed through to the harness, for example --config.
  bool launch(const std::vector<std::string>& extra_args, std::string* error);

  // Stops the backend. Safe to call more than once.
  void shutdown();

  bool running() const { return pid_ != 0; }
  std::string base_url() const;
  std::string log_path() const { return log_path_; }
  std::string error() const { return launch_error_; }

  Json get(const std::string& path, std::string* error, long timeout_seconds = 20);
  Json post(const std::string& path, const Json& body, std::string* error,
            long timeout_seconds = 900);

  Json state(std::string* error);
  Json sessions(std::string* error);
  // Reopens one archived conversation in the backend session. The next turn
  // is saved under the same id.
  Json open_session(const std::string& id, std::string* error);
  Json peers(std::string* error);
  // Sends one bounded task to a configured peer session through this node's
  // mesh link. The peer token stays in the backend.
  Json ask_peer(const std::string& peer, const std::string& task,
                std::string* error, int timeout_seconds = 120);
  Json compute(std::string* error);
  Json model(std::string* error);
  // Applies one model form update, for example model, base_url, max_tokens or
  // reasoning_effort. POST /api/model is the same path the PS5 page uses.
  Json apply_model(const Json& fields, std::string* error);
  // Changes the live sandbox mode or approval policy. POST /api/access is the
  // same path the PS5 page uses. A turn must be idle.
  Json apply_access(const Json& fields, std::string* error);
  Json reset(std::string* error);
  Json chat(const std::string& message, std::string* error);
  // Streams assistant text from /api/chat/stream. The callback runs on the
  // calling thread for each delta. The returned object is the final done event.
  Json chat_stream(const std::string& message,
                   const std::function<void(const std::string&)>& on_delta,
                   std::string* error);
  Json cancel_chat(std::string* error);
  Json fork_session(std::string* error);
  Json checkpoint(std::string* error);
  Json use_compute(const std::string& peer, std::string* error);
  Json stop_compute(std::string* error);

 private:
  bool wait_until_healthy(std::string* error);
  void terminate();

  int port_ = 0;
  long long pid_ = 0;
  std::string token_;
  std::string log_path_;
  std::string launch_error_;
#if defined(_WIN32)
  void* process_ = nullptr;
  void* job_ = nullptr;
#endif
};

}  // namespace ps5h
