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
  Json peers(std::string* error);
  Json compute(std::string* error);
  Json model(std::string* error);
  Json reset(std::string* error);
  Json chat(const std::string& message, std::string* error);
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
#endif
};

}  // namespace ps5h
