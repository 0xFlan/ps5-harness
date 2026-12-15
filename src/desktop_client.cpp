#include "ps5h/desktop_client.h"

#include "ps5h/desktop_sessions.h"

#include "ps5h/net.h"
#include "ps5h/platform.h"

#include <cerrno>
#include <chrono>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <curl/curl.h>
#else
#include <curl/curl.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#endif

namespace ps5h {
namespace {

std::string env_value(const char* name) {
  const char* value = std::getenv(name);
  return value == nullptr ? std::string() : std::string(value);
}

std::string random_token() {
  unsigned char bytes[16] = {};
  std::random_device device;
  for (unsigned char& byte : bytes) {
    byte = static_cast<unsigned char>(device() & 0xffu);
  }
  char text[33] = {};
  for (std::size_t i = 0; i < sizeof bytes; ++i) {
    std::snprintf(text + i * 2, 3, "%02x", bytes[i]);
  }
  return std::string(text);
}

std::string executable_path() {
#if defined(_WIN32)
  char buffer[4096] = {};
  const DWORD length = GetModuleFileNameA(nullptr, buffer, sizeof buffer);
  if (length == 0 || length >= sizeof buffer) return std::string();
  return std::string(buffer, length);
#elif defined(__APPLE__)
  uint32_t size = 0;
  _NSGetExecutablePath(nullptr, &size);
  std::string path(size + 1, '\0');
  if (_NSGetExecutablePath(path.data(), &size) != 0) return std::string();
  path.resize(size);
  char resolved[PATH_MAX] = {};
  if (realpath(path.c_str(), resolved) != nullptr) return std::string(resolved);
  return path;
#else
  char buffer[4096] = {};
  const ssize_t length = readlink("/proc/self/exe", buffer, sizeof buffer - 1);
  if (length <= 0) return std::string();
  buffer[length] = '\0';
  return std::string(buffer);
#endif
}

std::string backend_name() {
#if defined(_WIN32)
  return "ps5-harness.exe";
#else
  return "ps5-harness";
#endif
}

std::string resolve_backend() {
  const std::string override = env_value("PS5H_DESKTOP_BACKEND");
  if (!override.empty() && std::filesystem::is_regular_file(override)) {
    return override;
  }
  const std::string executable = executable_path();
  if (!executable.empty()) {
    const std::filesystem::path beside =
        std::filesystem::path(executable).parent_path() / backend_name();
    if (std::filesystem::is_regular_file(beside)) return beside.string();
  }
  const std::filesystem::path work = std::filesystem::current_path();
  const std::vector<std::filesystem::path> candidates = {
      work / "build" / "harness", work / "build" / "harness.exe",
      work / "build" / backend_name()};
  for (const auto& candidate : candidates) {
    if (std::filesystem::is_regular_file(candidate)) return candidate.string();
  }
  return std::string();
}

std::string home_directory() {
  std::string home = env_value("PS5H_HOME");
  if (home.empty()) home = env_value("HOME");
#if defined(_WIN32)
  if (home.empty()) home = env_value("USERPROFILE");
#endif
  return home;
}

std::string log_file() {
  const std::string home = home_directory();
  if (home.empty()) return std::string();
  std::error_code error;
  const std::filesystem::path directory = std::filesystem::path(home) / ".ps5h";
  std::filesystem::create_directories(directory, error);
  if (error) return std::string();
  return (directory / "desktop.log").string();
}

int free_loopback_port() {
  net::ensure();
  net::Socket socket = ::socket(AF_INET, SOCK_STREAM, 0);
  if (!net::valid(socket)) return 0;
  net::set_reuseaddr(socket);
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port = 0;
  if (::bind(socket, reinterpret_cast<sockaddr*>(&address), sizeof address) != 0) {
    net::close_socket(socket);
    return 0;
  }
  socklen_t length = sizeof address;
  if (::getsockname(socket, reinterpret_cast<sockaddr*>(&address), &length) != 0) {
    net::close_socket(socket);
    return 0;
  }
  const int port = ntohs(address.sin_port);
  net::close_socket(socket);
  return port;
}

std::size_t write_body(char* data, std::size_t size, std::size_t count, void* user) {
  auto* body = static_cast<std::string*>(user);
  body->append(data, size * count);
  return size * count;
}

void ensure_curl() {
  static std::once_flag once;
  std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

bool process_alive(long long pid) {
#if defined(_WIN32)
  if (pid == 0) return false;
  const HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
                                    static_cast<DWORD>(pid));
  if (handle == nullptr) return false;
  DWORD code = 0;
  const bool alive = GetExitCodeProcess(handle, &code) != 0 && code == STILL_ACTIVE;
  CloseHandle(handle);
  return alive;
#else
  if (pid <= 0) return false;
  const pid_t child = static_cast<pid_t>(pid);
  // Reap an exited direct child. Otherwise it stays a zombie and kill(pid, 0)
  // succeeds, which makes a rejected launch wait for the full startup timeout.
  int status = 0;
  pid_t result = 0;
  do {
    result = ::waitpid(child, &status, WNOHANG);
  } while (result < 0 && errno == EINTR);
  if (result == child) return false;
  return result == 0;
#endif
}

}  // namespace

DesktopClient::DesktopClient() : token_(random_token()) {}

DesktopClient::~DesktopClient() { shutdown(); }

std::string DesktopClient::base_url() const {
  return port_ == 0 ? std::string() : "http://127.0.0.1:" + std::to_string(port_);
}

bool DesktopClient::launch(const std::vector<std::string>& extra_args,
                           std::string* error) {
  if (error != nullptr) error->clear();
  shutdown();
  launch_error_.clear();

  const std::string backend = resolve_backend();
  if (backend.empty()) {
    launch_error_ =
        "cannot find ps5-harness next to this app or in build/. Set "
        "PS5H_DESKTOP_BACKEND to the harness path.";
    if (error != nullptr) *error = launch_error_;
    return false;
  }

  port_ = free_loopback_port();
  if (port_ == 0) {
    launch_error_ = "cannot choose a loopback port for the backend";
    if (error != nullptr) *error = launch_error_;
    return false;
  }
  token_ = random_token();
  log_path_ = log_file();
  if (log_path_.empty()) {
    port_ = 0;
    launch_error_ = "cannot find a home directory for the desktop log";
    if (error != nullptr) *error = launch_error_;
    return false;
  }

  std::vector<std::string> args = {
      backend, "--desktop", "--serve", std::to_string(port_),
      "--serve-token", token_};
  args.insert(args.end(), extra_args.begin(), extra_args.end());

#if defined(_WIN32)
  std::string command;
  for (const std::string& arg : args) {
    if (!command.empty()) command.push_back(' ');
    command.push_back('"');
    command.append(arg);
    command.push_back('"');
  }
  SECURITY_ATTRIBUTES security{};
  security.nLength = sizeof security;
  security.bInheritHandle = TRUE;
  HANDLE log_handle = CreateFileA(
      log_path_.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
      &security, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (log_handle == INVALID_HANDLE_VALUE) {
    port_ = 0;
    launch_error_ = "cannot open backend log: " + log_path_;
    if (error != nullptr) *error = launch_error_;
    return false;
  }
  STARTUPINFOA startup{};
  startup.cb = sizeof startup;
  startup.dwFlags = STARTF_USESTDHANDLES;
  startup.hStdOutput = log_handle;
  startup.hStdError = log_handle;
  startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
  PROCESS_INFORMATION process{};
  const BOOL started = CreateProcessA(
      nullptr, command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
      nullptr, nullptr, &startup, &process);
  CloseHandle(log_handle);
  if (!started) {
    port_ = 0;
    launch_error_ = "cannot start backend: " + log_path_;
    if (error != nullptr) *error = launch_error_;
    return false;
  }
  // Tie the backend lifetime to this process. If the window or a test
  // process crashes or is killed, Windows closes the job handle and takes
  // the backend (and any shell children it started) down with it.
  HANDLE job = CreateJobObjectA(nullptr, nullptr);
  if (job != nullptr) {
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation,
                                 &limits, sizeof limits) ||
        !AssignProcessToJobObject(job, process.hProcess)) {
      CloseHandle(job);
      job = nullptr;
    }
  }
  process_ = process.hProcess;
  job_ = job;
  CloseHandle(process.hThread);
  pid_ = static_cast<long long>(process.dwProcessId);
#else
  const pid_t child = ::fork();
  if (child < 0) {
    port_ = 0;
    launch_error_ = "cannot fork the backend";
    if (error != nullptr) *error = launch_error_;
    return false;
  }
  if (child == 0) {
    const int log = ::open(log_path_.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0600);
    if (log >= 0) {
      ::dup2(log, STDOUT_FILENO);
      ::dup2(log, STDERR_FILENO);
      if (log > STDERR_FILENO) ::close(log);
    }
    std::vector<char*> argv;
    argv.reserve(args.size() + 1);
    for (const std::string& arg : args) {
      argv.push_back(const_cast<char*>(arg.c_str()));
    }
    argv.push_back(nullptr);
    ::execv(backend.c_str(), argv.data());
    ::_exit(127);
  }
  pid_ = static_cast<long long>(child);
#endif

  std::string health_error;
  if (!wait_until_healthy(&health_error)) {
    launch_error_ = health_error + " (backend log: " + log_path_ + ")";
    if (error != nullptr) *error = launch_error_;
    terminate();
    return false;
  }
  return true;
}

bool DesktopClient::wait_until_healthy(std::string* error) {
  const std::string base = base_url();
  for (int attempt = 0; attempt < 300; ++attempt) {
    if (!process_alive(pid_)) {
      if (error != nullptr) *error = "backend exited before it became ready";
      return false;
    }
    ensure_curl();
    CURL* curl = curl_easy_init();
    if (curl == nullptr) {
      if (error != nullptr) *error = "cannot initialize the HTTP client";
      return false;
    }
    std::string body;
    const std::string url = base + "/api/health";
    const std::string auth = "Authorization: Bearer " + token_;
    curl_slist* headers = nullptr;
    headers = curl_slist_append(headers, auth.c_str());
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 1L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 2L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_body);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    const CURLcode result = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    if (result == CURLE_OK && status == 200 && body.find("\"ok\"") != std::string::npos) {
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  if (error != nullptr)     *error = "backend did not answer /api/health in 30 seconds";
  return false;
}

Json DesktopClient::get(const std::string& path, std::string* error,
                        long timeout_seconds) {
  return post(path, Json(), error, timeout_seconds);
}

Json DesktopClient::post(const std::string& path, const Json& body,
                         std::string* error, long timeout_seconds) {
  if (error != nullptr) error->clear();
  if (port_ == 0) {
    if (error != nullptr) *error = "the backend is not running";
    return Json();
  }
  ensure_curl();
  CURL* curl = curl_easy_init();
  if (curl == nullptr) {
    if (error != nullptr) *error = "cannot initialize the HTTP client";
    return Json();
  }
  // An object means POST, including the empty object used by reset/shutdown.
  // A null value means GET.
  const bool has_body = body.is_object();
  const std::string payload = has_body ? body.dump() : std::string();
  std::string response_body;
  const std::string url = base_url() + path;
  const std::string auth = "Authorization: Bearer " + token_;
  curl_slist* headers = nullptr;
  headers = curl_slist_append(headers, auth.c_str());
  if (has_body) headers = curl_slist_append(headers, "Content-Type: application/json");
  curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeout_seconds);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_body);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response_body);
  if (has_body) {
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payload.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(payload.size()));
  }
  const CURLcode result = curl_easy_perform(curl);
  long status = 0;
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
  curl_slist_free_all(headers);
  curl_easy_cleanup(curl);
  if (result != CURLE_OK) {
    if (error != nullptr) *error = curl_easy_strerror(result);
    return Json();
  }
  Json parsed;
  try {
    parsed = Json::parse(response_body);
  } catch (const JsonError& failure) {
    if (error != nullptr) *error = std::string("invalid backend response: ") + failure.what();
    return Json();
  }
  if (status < 200 || status >= 300) {
    if (error != nullptr) {
      *error = parsed["error"].as_string("backend returned HTTP " + std::to_string(status));
    }
  }
  return parsed;
}

Json DesktopClient::state(std::string* error) { return get("/api/state", error); }
Json DesktopClient::sessions(std::string* error) {
  return get("/api/sessions", error);
}
Json DesktopClient::open_session(const std::string& id, std::string* error) {
  return post("/api/sessions/open", desktop_open_session_body(id), error, 60);
}
Json DesktopClient::peers(std::string* error) { return get("/api/peers", error); }
Json DesktopClient::ask_peer(const std::string& peer, const std::string& task,
                             std::string* error, int timeout_seconds) {
  if (timeout_seconds <= 0) timeout_seconds = 120;
  Json body = Json::object();
  body["peer"] = peer;
  body["task"] = task;
  body["timeout_seconds"] = timeout_seconds;
  Json reply = post("/api/peers/ask", body, error, timeout_seconds + 15);
  if (error != nullptr && error->empty() && reply.is_object() &&
      !reply["ok"].as_bool(false)) {
    *error = reply["error"].as_string("peer ask failed");
  }
  return reply;
}
Json DesktopClient::compute(std::string* error) { return get("/api/compute", error); }
Json DesktopClient::model(std::string* error) { return get("/api/model", error); }
Json DesktopClient::apply_model(const Json& fields, std::string* error) {
  return post("/api/model", fields, error, 30);
}
Json DesktopClient::apply_access(const Json& fields, std::string* error) {
  return post("/api/access", fields, error, 20);
}

Json DesktopClient::reset(std::string* error) {
  return post("/api/reset", Json::object(), error);
}

Json DesktopClient::chat(const std::string& message, std::string* error) {
  Json body = Json::object();
  body["message"] = message;
  return post("/api/chat", body, error, 900);
}

namespace {
struct SseState {
  std::string pending;
  Json done;
  std::string error;
  const std::function<void(const std::string&)>* on_delta = nullptr;
};

std::size_t sse_write(char* data, std::size_t size, std::size_t count,
                      void* user) {
  auto* state = static_cast<SseState*>(user);
  const std::size_t total = size * count;
  state->pending.append(data, total);
  while (true) {
    const std::size_t split = state->pending.find("\n\n");
    if (split == std::string::npos) break;
    const std::string block = state->pending.substr(0, split);
    state->pending.erase(0, split + 2);
    std::string event;
    std::string payload;
    std::size_t start = 0;
    while (start <= block.size()) {
      const std::size_t end = block.find('\n', start);
      std::string line = block.substr(
          start, end == std::string::npos ? std::string::npos : end - start);
      if (!line.empty() && line.back() == '\r') line.pop_back();
      if (line.rfind("event:", 0) == 0) {
        event = line.substr(6);
        while (!event.empty() && event.front() == ' ') event.erase(0, 1);
      } else if (line.rfind("data:", 0) == 0) {
        if (!payload.empty()) payload.push_back('\n');
        payload += line.substr(5);
        while (!payload.empty() && payload.front() == ' ') payload.erase(0, 1);
      }
      if (end == std::string::npos) break;
      start = end + 1;
    }
    if (payload.empty()) continue;
    try {
      const Json parsed = Json::parse(payload);
      if (event == "delta") {
        const std::string text = parsed["text"].as_string();
        if (!text.empty() && state->on_delta != nullptr && *state->on_delta) {
          (*state->on_delta)(text);
        }
      } else if (event == "done") {
        state->done = parsed;
      }
    } catch (const JsonError& failure) {
      state->error = std::string("invalid stream event: ") + failure.what();
      return 0;
    }
  }
  return total;
}
}  // namespace

Json DesktopClient::chat_stream(
    const std::string& message,
    const std::function<void(const std::string&)>& on_delta,
    std::string* error) {
  if (error != nullptr) error->clear();
  if (port_ == 0) {
    if (error != nullptr) *error = "the backend is not running";
    return Json();
  }
  ensure_curl();
  CURL* curl = curl_easy_init();
  if (curl == nullptr) {
    if (error != nullptr) *error = "cannot initialize the HTTP client";
    return Json();
  }
  Json body = Json::object();
  body["message"] = message;
  const std::string payload = body.dump();
  const std::string url = base_url() + "/api/chat/stream";
  const std::string auth = "Authorization: Bearer " + token_;
  curl_slist* headers = nullptr;
  headers = curl_slist_append(headers, auth.c_str());
  headers = curl_slist_append(headers, "Content-Type: application/json");
  headers = curl_slist_append(headers, "Accept: text/event-stream");
  SseState state;
  state.on_delta = &on_delta;
  curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, 900L);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, sse_write);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &state);
  curl_easy_setopt(curl, CURLOPT_POST, 1L);
  curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payload.c_str());
  curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(payload.size()));
  const CURLcode result = curl_easy_perform(curl);
  long status = 0;
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
  curl_slist_free_all(headers);
  curl_easy_cleanup(curl);
  if (result != CURLE_OK) {
    if (error != nullptr) *error = curl_easy_strerror(result);
    return Json();
  }
  if (!state.error.empty()) {
    if (error != nullptr) *error = state.error;
    return Json();
  }
  if (status < 200 || status >= 300) {
    if (error != nullptr) *error = "backend returned HTTP " + std::to_string(status);
    return Json();
  }
  if (!state.done.is_object()) {
    if (error != nullptr) *error = "stream ended without a done event";
    return Json();
  }
  if (!state.done["ok"].as_bool(false) && error != nullptr) {
    *error = state.done["error"].as_string("the turn did not complete");
  }
  return state.done;
}

Json DesktopClient::cancel_chat(std::string* error) {
  return post("/api/chat/cancel", Json::object(), error, 10);
}

Json DesktopClient::fork_session(std::string* error) {
  return post("/api/session/fork", Json::object(), error, 30);
}

Json DesktopClient::checkpoint(std::string* error) {
  return post("/api/checkpoints", Json::object(), error, 120);
}

Json DesktopClient::use_compute(const std::string& peer, std::string* error) {
  Json body = Json::object();
  body["peer"] = peer;
  return post("/api/compute/use", body, error, 30);
}

Json DesktopClient::stop_compute(std::string* error) {
  return post("/api/compute/off", Json::object(), error);
}

void DesktopClient::terminate() {
#if defined(_WIN32)
  if (process_ != nullptr) {
    HANDLE handle = static_cast<HANDLE>(process_);
    WaitForSingleObject(handle, 5000);
    TerminateProcess(handle, 0);
    CloseHandle(handle);
    process_ = nullptr;
  }
  if (job_ != nullptr) {
    CloseHandle(static_cast<HANDLE>(job_));
    job_ = nullptr;
  }
#else
  const pid_t child = static_cast<pid_t>(pid_);
  if (child > 0) {
    for (int attempt = 0; attempt < 50; ++attempt) {
      int status = 0;
      const pid_t result = ::waitpid(child, &status, WNOHANG);
      if (result == child || (result < 0 && errno == ECHILD)) break;
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    ::kill(child, SIGTERM);
    for (int attempt = 0; attempt < 50; ++attempt) {
      int status = 0;
      const pid_t result = ::waitpid(child, &status, WNOHANG);
      if (result == child || (result < 0 && errno == ECHILD)) break;
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    ::kill(child, SIGKILL);
    ::waitpid(child, nullptr, 0);
  }
#endif
  pid_ = 0;
  port_ = 0;
}

void DesktopClient::shutdown() {
  if (pid_ == 0) return;
  std::string ignored;
  post("/api/shutdown", Json::object(), &ignored, 2);
  terminate();
}

}  // namespace ps5h
