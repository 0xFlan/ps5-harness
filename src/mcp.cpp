#include "ps5h/mcp.h"

#include <fcntl.h>
#include <sys/stat.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#include <io.h>
#else
#include <poll.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace ps5h {
namespace {

constexpr int kMinTimeoutMs = 500;
constexpr int kMaxTimeoutMs = 300000;
constexpr std::size_t kMaxServers = 8;
constexpr std::size_t kMaxTools = 200;
constexpr std::size_t kMaxName = 32;
constexpr std::size_t kMaxArgs = 64;
constexpr std::size_t kMaxEnv = 32;
constexpr std::size_t kMaxScopedTools = 200;
constexpr std::size_t kMaxToolNameFilter = 128;

bool valid_name(const std::string& name) {
  if (name.empty() || name.size() > kMaxName) return false;
  for (unsigned char c : name) {
    if (std::isalnum(c) == 0 && c != '_' && c != '-') return false;
  }
  return true;
}

bool valid_header_name(const std::string& name) {
  if (name.empty() || name.size() > 128) return false;
  for (unsigned char c : name) {
    if (std::isalnum(c) == 0 && c != '-' && c != '_') return false;
  }
  return true;
}

std::string trim_ascii(std::string value) {
  std::size_t begin = 0;
  while (begin < value.size() &&
         (value[begin] == ' ' || value[begin] == '\t' || value[begin] == '\r')) {
    ++begin;
  }
  std::size_t end = value.size();
  while (end > begin &&
         (value[end - 1] == ' ' || value[end - 1] == '\t' ||
          value[end - 1] == '\r')) {
    --end;
  }
  return value.substr(begin, end - begin);
}

// MCP Streamable HTTP servers may return one JSON object or an SSE stream whose
// data lines each carry a JSON-RPC message. Ignore comments and event names.
bool parse_http_messages(const std::string& body, std::vector<Json>* messages,
                         std::string* error) {
  const std::string trimmed = trim_ascii(body);
  if (trimmed.empty()) return true;
  if (trimmed.find("data:") == std::string::npos) {
    try {
      Json parsed = Json::parse(trimmed);
      if (parsed.is_array()) {
        for (const Json& item : parsed.items()) {
          if (item.is_object()) messages->push_back(item);
        }
      } else if (parsed.is_object()) {
        messages->push_back(std::move(parsed));
      }
      return true;
    } catch (const JsonError& failure) {
      if (error != nullptr) *error = std::string("invalid JSON-RPC response: ") + failure.what();
      return false;
    }
  }
  std::size_t start = 0;
  while (start <= body.size()) {
    const std::size_t end = body.find('\n', start);
    std::string line = body.substr(
        start, end == std::string::npos ? std::string::npos : end - start);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.rfind("data:", 0) == 0) {
      const std::string data = trim_ascii(line.substr(5));
      if (!data.empty() && data != "[DONE]") {
        try {
          const Json parsed = Json::parse(data);
          if (parsed.is_array()) {
            for (const Json& item : parsed.items()) {
              if (item.is_object()) messages->push_back(item);
            }
          } else if (parsed.is_object()) {
            messages->push_back(parsed);
          }
        } catch (const JsonError& failure) {
          if (error != nullptr) {
            *error = std::string("invalid SSE JSON-RPC data: ") + failure.what();
          }
          return false;
        }
      }
    }
    if (end == std::string::npos) break;
    start = end + 1;
  }
  return true;
}

bool read_line(FILE* stream, std::string* line) {
  line->clear();
  bool any = false;
  int c = 0;
  while ((c = std::fgetc(stream)) != EOF) {
    any = true;
    if (c == '\n') break;
    line->push_back(static_cast<char>(c));
  }
  return any;
}

Json default_schema() {
  Json schema = Json::object();
  schema["type"] = "object";
  schema["properties"] = Json::object();
  return schema;
}

void close_fd(int* fd) {
  if (*fd < 0) return;
#if defined(_WIN32)
  ::_close(*fd);
#else
  ::close(*fd);
#endif
  *fd = -1;
}

std::string tool_result_text(const Json& content) {
  std::string text;
  if (!content.is_array()) {
    if (content.is_string()) return content.as_string();
    return content.dump();
  }
  for (const Json& item : content.items()) {
    if (!item.is_object()) {
      text += item.is_string() ? item.as_string() : item.dump();
      continue;
    }
    if (item["type"].as_string() == "text") {
      text += item["text"].as_string();
    } else {
      text += item.dump();
    }
    text += "\n";
  }
  while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) {
    text.pop_back();
  }
  return text;
}

#if defined(_WIN32)
std::string quote_arg(const std::string& value) {
  if (!value.empty() && value.find_first_of(" \t\"") == std::string::npos) {
    return value;
  }
  std::string out = "\"";
  for (char c : value) {
    if (c == '"' || c == '\\') out.push_back('\\');
    out.push_back(c);
  }
  out.push_back('"');
  return out;
}

std::string environment_block(const std::map<std::string, std::string>& extra) {
  std::vector<std::string> entries;
  std::vector<std::string> lowered;
  for (const auto& item : extra) {
    std::string key = item.first;
    for (char& c : key) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    lowered.push_back(key);
  }
  LPCH block = GetEnvironmentStringsA();
  if (block != nullptr) {
    const char* cursor = block;
    while (*cursor != '\0') {
      std::string entry(cursor);
      cursor += entry.size() + 1;
      const std::size_t equal = entry.find('=');
      std::string key = equal == std::string::npos ? entry : entry.substr(0, equal);
      for (char& c : key) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      bool replaced = false;
      for (const std::string& name : lowered) {
        if (name == key) {
          replaced = true;
          break;
        }
      }
      if (!replaced) entries.push_back(std::move(entry));
    }
    FreeEnvironmentStringsA(block);
  }
  for (const auto& item : extra) {
    entries.push_back(item.first + "=" + item.second);
  }
  std::string out;
  for (const std::string& entry : entries) {
    out += entry;
    out.push_back('\0');
  }
  out.push_back('\0');
  return out;
}
#endif

}  // namespace

bool mcp_configs_from_json(const Json& value, std::vector<McpServerConfig>* out,
                           std::string* error) {
  out->clear();
  if (error != nullptr) error->clear();
  if (!value.is_array()) {
    if (error != nullptr) *error = "mcp_servers must be an array";
    return false;
  }
  if (value.items().size() > kMaxServers) {
    if (error != nullptr) {
      *error = "at most " + std::to_string(kMaxServers) + " MCP servers";
    }
    return false;
  }
  std::vector<std::string> names;
  for (const Json& entry : value.items()) {
    if (!entry.is_object()) {
      if (error != nullptr) *error = "each MCP server must be an object";
      return false;
    }
    McpServerConfig config;
    config.name = entry["name"].as_string();
    if (!valid_name(config.name)) {
      if (error != nullptr) {
        *error = "MCP server name must be 1..32 letters, digits, '_' or '-'";
      }
      return false;
    }
    for (const std::string& used : names) {
      if (used == config.name) {
        if (error != nullptr) *error = "duplicate MCP server name: " + config.name;
        return false;
      }
    }
    names.push_back(config.name);
    config.command = entry["command"].as_string();
    config.url = entry["url"].as_string();
    const std::string transport = entry["transport"].as_string();
    if (!transport.empty() && transport != "stdio" && transport != "http") {
      if (error != nullptr) {
        *error = "MCP server '" + config.name + "' transport must be stdio or http";
      }
      return false;
    }
    if (!config.url.empty() && !config.command.empty()) {
      if (error != nullptr) {
        *error = "MCP server '" + config.name + "' must use either command or url, not both";
      }
      return false;
    }
    if (!config.url.empty()) {
      if (transport == "stdio") {
        if (error != nullptr) {
          *error = "MCP server '" + config.name + "' transport stdio cannot use url";
        }
        return false;
      }
      if (config.url.size() > 4096 ||
          config.url.find_first_of(" \t\r\n") != std::string::npos) {
        if (error != nullptr) {
          *error = "MCP server '" + config.name + "' url must be one URL without spaces";
        }
        return false;
      }
      ParsedUrl parsed;
      if (!parse_url(config.url, &parsed) ||
          (parsed.scheme != "http" && parsed.scheme != "https")) {
        if (error != nullptr) {
          *error = "MCP server '" + config.name + "' url must be an absolute http or https URL";
        }
        return false;
      }
    } else {
      if (transport == "http") {
        if (error != nullptr) {
          *error = "MCP server '" + config.name + "' transport http needs a url";
        }
        return false;
      }
      if (config.command.empty() || config.command.size() > 4096) {
        if (error != nullptr) *error = "MCP server '" + config.name + "' needs a command or url";
        return false;
      }
    }
    if (entry["headers"].is_object()) {
      const std::size_t count = entry["headers"].fields().size();
      if (count > 32) {
        if (error != nullptr) {
          *error = "MCP server '" + config.name + "' has too many headers";
        }
        return false;
      }
      for (const auto& item : entry["headers"].fields()) {
        if (!valid_header_name(item.first) || !item.second.is_string() ||
            item.second.as_string().size() > 4096 ||
            item.second.as_string().find_first_of("\r\n") != std::string::npos) {
          if (error != nullptr) {
            *error = "MCP server '" + config.name + "' headers must be valid names and single-line strings";
          }
          return false;
        }
        config.headers.emplace_back(item.first, item.second.as_string());
      }
    }
    config.auth_token_env = entry["auth_token_env"].as_string();
    if (!config.auth_token_env.empty() &&
        (config.auth_token_env.size() > 128 ||
         config.auth_token_env.find_first_not_of(
             "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_") !=
             std::string::npos)) {
      if (error != nullptr) {
        *error = "MCP server '" + config.name + "' auth_token_env must be an environment variable name";
      }
      return false;
    }
    if (entry["args"].is_array()) {
      if (entry["args"].items().size() > kMaxArgs) {
        if (error != nullptr) {
          *error = "MCP server '" + config.name + "' has too many args";
        }
        return false;
      }
      for (const Json& arg : entry["args"].items()) {
        if (!arg.is_string()) {
          if (error != nullptr) {
            *error = "MCP server '" + config.name + "' args must be strings";
          }
          return false;
        }
        config.args.push_back(arg.as_string());
      }
    }
    if (entry["env"].is_object()) {
      if (entry["env"].dump().size() > 8192) {
        if (error != nullptr) {
          *error = "MCP server '" + config.name + "' env is too large";
        }
        return false;
      }
      std::size_t count = 0;
      for (const auto& item : entry["env"].fields()) {
        if (!item.second.is_string() || item.first.empty()) {
          if (error != nullptr) {
            *error = "MCP server '" + config.name + "' env must be string pairs";
          }
          return false;
        }
        if (++count > kMaxEnv) {
          if (error != nullptr) {
            *error = "MCP server '" + config.name + "' has too many env values";
          }
          return false;
        }
        config.env[item.first] = item.second.as_string();
      }
    }
    for (const char* key : {"allowed_tools", "denied_tools"}) {
      const Json& list = entry[key];
      if (!list.is_array()) continue;
      if (list.items().size() > kMaxScopedTools) {
        if (error != nullptr) {
          *error = "MCP server '" + config.name + "' has too many " + key;
        }
        return false;
      }
      std::vector<std::string>* target =
          std::strcmp(key, "allowed_tools") == 0 ? &config.allowed_tools
                                                 : &config.denied_tools;
      for (const Json& item : list.items()) {
        if (!item.is_string() || item.as_string().empty() ||
            item.as_string().size() > kMaxToolNameFilter) {
          if (error != nullptr) {
            *error = std::string("MCP server '") + config.name + "' " + key +
                     " entries must be 1.." +
                     std::to_string(kMaxToolNameFilter) + " bytes";
          }
          return false;
        }
        target->push_back(item.as_string());
      }
    }
    if (entry["startup_timeout_ms"].is_number()) {
      config.startup_timeout_ms =
          static_cast<int>(entry["startup_timeout_ms"].as_number());
    }
    if (entry["call_timeout_ms"].is_number()) {
      config.call_timeout_ms =
          static_cast<int>(entry["call_timeout_ms"].as_number());
    }
    if (config.startup_timeout_ms < kMinTimeoutMs ||
        config.startup_timeout_ms > kMaxTimeoutMs ||
        config.call_timeout_ms < kMinTimeoutMs ||
        config.call_timeout_ms > kMaxTimeoutMs) {
      if (error != nullptr) {
        *error = "MCP server '" + config.name +
                 "' timeouts must be " + std::to_string(kMinTimeoutMs) + ".." +
                 std::to_string(kMaxTimeoutMs) + " ms";
      }
      return false;
    }
    out->push_back(std::move(config));
  }
  return true;
}

McpClient::McpClient(McpServerConfig config) : config_(std::move(config)) {}

McpClient::~McpClient() { stop(); }

void McpClient::set_runtime(HttpFn http, UrlPolicy policy) {
  http_ = std::move(http);
  policy_ = std::move(policy);
}

void McpClient::set_sampler(std::function<Json(const Json&)> sampler) {
  sampler_ = std::move(sampler);
}

bool McpClient::spawn(std::string* error) {
  if (config_.command.empty()) {
    if (error != nullptr) *error = "no command configured";
    return false;
  }
#if defined(_WIN32)
  SECURITY_ATTRIBUTES security{};
  security.nLength = sizeof security;
  security.bInheritHandle = TRUE;
  HANDLE out_read = nullptr;
  HANDLE out_write = nullptr;
  HANDLE in_read = nullptr;
  HANDLE in_write = nullptr;
  if (!CreatePipe(&out_read, &out_write, &security, 0) ||
      !CreatePipe(&in_read, &in_write, &security, 0)) {
    if (error != nullptr) *error = "cannot create MCP pipes";
    return false;
  }
  SetHandleInformation(out_read, HANDLE_FLAG_INHERIT, 0);
  SetHandleInformation(in_write, HANDLE_FLAG_INHERIT, 0);

  std::string command = quote_arg(config_.command);
  for (const std::string& arg : config_.args) {
    command += " " + quote_arg(arg);
  }
  std::string env_block = environment_block(config_.env);
  STARTUPINFOA startup{};
  startup.cb = sizeof startup;
  startup.dwFlags = STARTF_USESTDHANDLES;
  startup.hStdInput = in_read;
  startup.hStdOutput = out_write;
  startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
  PROCESS_INFORMATION process{};
  const BOOL ok = CreateProcessA(
      nullptr, command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
      env_block.empty() ? nullptr : env_block.data(), nullptr, &startup,
      &process);
  CloseHandle(out_write);
  CloseHandle(in_read);
  if (!ok) {
    CloseHandle(out_read);
    CloseHandle(in_write);
    if (error != nullptr) {
      *error = "cannot start '" + config_.command + "' (error " +
               std::to_string(GetLastError()) + ")";
    }
    return false;
  }
  CloseHandle(process.hThread);
  process_handle_ = process.hProcess;
  pid_ = static_cast<long long>(process.dwProcessId);
  read_fd_ = _open_osfhandle(reinterpret_cast<intptr_t>(out_read),
                             _O_RDONLY | _O_BINARY);
  write_fd_ = _open_osfhandle(reinterpret_cast<intptr_t>(in_write),
                              _O_WRONLY | _O_BINARY);
  if (read_fd_ < 0 || write_fd_ < 0) {
    if (error != nullptr) *error = "cannot open MCP pipe descriptors";
    stop_process();
    return false;
  }
#else
  int in_pipe[2] = {-1, -1};
  int out_pipe[2] = {-1, -1};
  int err_pipe[2] = {-1, -1};
  if (::pipe(in_pipe) != 0 || ::pipe(out_pipe) != 0 || ::pipe(err_pipe) != 0) {
    if (error != nullptr) *error = "cannot create MCP pipes";
    return false;
  }
  const int flags = ::fcntl(err_pipe[1], F_GETFD);
  if (flags >= 0) ::fcntl(err_pipe[1], F_SETFD, flags | FD_CLOEXEC);
  const pid_t child = ::fork();
  if (child < 0) {
    if (error != nullptr) *error = "cannot fork the MCP server";
    return false;
  }
  if (child == 0) {
    ::dup2(in_pipe[0], STDIN_FILENO);
    ::dup2(out_pipe[1], STDOUT_FILENO);
    ::close(in_pipe[0]);
    ::close(in_pipe[1]);
    ::close(out_pipe[0]);
    ::close(out_pipe[1]);
    for (const auto& item : config_.env) {
      ::setenv(item.first.c_str(), item.second.c_str(), 1);
    }
    std::vector<char*> argv;
    argv.push_back(const_cast<char*>(config_.command.c_str()));
    for (const std::string& arg : config_.args) {
      argv.push_back(const_cast<char*>(arg.c_str()));
    }
    argv.push_back(nullptr);
    ::execvp(config_.command.c_str(), argv.data());
    const int failed = errno;
    (void)::write(err_pipe[1], &failed, sizeof failed);
    ::_exit(127);
  }
  ::close(in_pipe[0]);
  ::close(out_pipe[1]);
  ::close(err_pipe[1]);
  // A successful exec closes the write end, so the parent sees EOF at once.
  // Some hosts accept FD_CLOEXEC without setting it (the PS5 console layer
  // does); the server then keeps the write end open. Use a short bounded wait
  // so a started server cannot block its own startup.
  int child_error = 0;
  ssize_t got = -1;
  struct pollfd error_ready {
    err_pipe[0], POLLIN, 0
  };
  if (::poll(&error_ready, 1, 500) > 0) {
    got = ::read(err_pipe[0], &child_error, sizeof child_error);
  }
  ::close(err_pipe[0]);
  if (got == static_cast<ssize_t>(sizeof child_error)) {
    int status = 0;
    ::waitpid(child, &status, 0);
    if (error != nullptr) {
      *error = "cannot start '" + config_.command + "': " +
               std::strerror(child_error);
    }
    return false;
  }
  pid_ = static_cast<long long>(child);
  read_fd_ = out_pipe[0];
  write_fd_ = in_pipe[1];
#endif
#if defined(_WIN32)
  reader_stream_ = ::_fdopen(read_fd_, "rb");
#else
  reader_stream_ = ::fdopen(read_fd_, "rb");
#endif
  if (reader_stream_ == nullptr) {
    if (error != nullptr) *error = "cannot read from the MCP server";
    close_fd(&read_fd_);
    stop_process();
    return false;
  }
  started_ = true;
  closed_ = false;
  reader_ = std::thread([this] { reader_loop(); });
  return true;
}

void McpClient::stop_process() {
#if defined(_WIN32)
  if (write_fd_ >= 0) {
    ::_close(write_fd_);
    write_fd_ = -1;
  }
  HANDLE handle = reinterpret_cast<HANDLE>(process_handle_);
  if (handle != nullptr) {
    if (WaitForSingleObject(handle, 1000) == WAIT_TIMEOUT) {
      TerminateProcess(handle, 0);
      WaitForSingleObject(handle, 5000);
    }
    CloseHandle(handle);
    process_handle_ = nullptr;
  }
#else
  if (write_fd_ >= 0) {
    ::close(write_fd_);
    write_fd_ = -1;
  }
  if (pid_ > 0) {
    int status = 0;
    bool reaped = false;
    for (int attempt = 0; attempt < 20; ++attempt) {
      if (::waitpid(static_cast<pid_t>(pid_), &status, WNOHANG) ==
          static_cast<pid_t>(pid_)) {
        reaped = true;
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    if (!reaped) {
      ::kill(static_cast<pid_t>(pid_), SIGTERM);
      for (int attempt = 0; attempt < 20; ++attempt) {
        if (::waitpid(static_cast<pid_t>(pid_), &status, WNOHANG) ==
            static_cast<pid_t>(pid_)) {
          reaped = true;
          break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
      }
    }
    if (!reaped) {
      ::kill(static_cast<pid_t>(pid_), SIGKILL);
      ::waitpid(static_cast<pid_t>(pid_), nullptr, 0);
    }
    pid_ = 0;
  }
#endif
}

void McpClient::reader_loop() {
  std::string line;
  while (reader_stream_ != nullptr && read_line(reader_stream_, &line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty()) continue;
    Json message;
    try {
      message = Json::parse(line);
    } catch (const JsonError&) {
      continue;
    }
    if (message["method"].is_string()) {
      if (message["id"].is_number()) {
        std::string sampling_error;
        if (message["method"].as_string() == "sampling/createMessage" &&
            sampler_) {
          if (answer_server_request(message, &sampling_error)) continue;
        } else {
          sampling_error = "method not supported by ps5-harness";
        }
        // Answer every unserved server request with a protocol error so a
        // server that asks for sampling cannot wait forever.
        Json reply = Json::object();
        reply["jsonrpc"] = "2.0";
        reply["id"] = message["id"];
        reply["error"]["code"] = -32601;
        reply["error"]["message"] = sampling_error.empty()
                                        ? "method not supported by ps5-harness"
                                        : sampling_error;
        std::string ignored;
        write_message(reply, &ignored);
      }
      continue;
    }
    {
      std::lock_guard<std::mutex> lock(inbox_mutex_);
      inbox_.push_back(std::move(message));
    }
    inbox_cv_.notify_all();
  }
  {
    std::lock_guard<std::mutex> lock(inbox_mutex_);
    closed_ = true;
  }
  inbox_cv_.notify_all();
  if (reader_stream_ != nullptr) {
    std::fclose(reader_stream_);
    reader_stream_ = nullptr;
  }
}

bool McpClient::write_message(const Json& message, std::string* error) {
  std::lock_guard<std::mutex> lock(write_mutex_);
  if (write_fd_ < 0) {
    if (error != nullptr) *error = "server is not running";
    return false;
  }
  const std::string line = message.dump() + "\n";
  std::size_t sent = 0;
  while (sent < line.size()) {
    const ssize_t wrote = ::write(write_fd_, line.data() + sent, line.size() - sent);
    if (wrote <= 0) {
      if (error != nullptr) *error = "cannot write to the MCP server";
      return false;
    }
    sent += static_cast<std::size_t>(wrote);
  }
  return true;
}

bool McpClient::post_http(const Json& message, int timeout_ms, Json* response,
                          std::string* error) {
  HttpRequest request;
  request.method = "POST";
  request.url = config_.url;
  request.timeout_seconds = timeout_ms > 0 ? (timeout_ms / 1000) + 2 : 60;
  request.max_body_bytes = 4u * 1024u * 1024u;
  bool has_content_type = false;
  bool has_accept = false;
  bool has_authorization = false;
  for (const auto& header : config_.headers) {
    std::string name = header.first;
    for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    has_content_type = has_content_type || name == "content-type";
    has_accept = has_accept || name == "accept";
    has_authorization = has_authorization || name == "authorization";
    request.headers.emplace_back(header.first, header.second);
  }
  if (!has_content_type) {
    request.headers.emplace_back("Content-Type", "application/json");
  }
  if (!has_accept) {
    request.headers.emplace_back("Accept", "application/json, text/event-stream");
  }
  if (!auth_token_.empty() && !has_authorization) {
    request.headers.emplace_back("Authorization", "Bearer " + auth_token_);
  }
  {
    std::lock_guard<std::mutex> lock(session_mutex_);
    if (!http_session_id_.empty()) {
      request.headers.emplace_back("Mcp-Session-Id", http_session_id_);
    }
  }
  request.body = message.dump();
  const HttpResponse http_response = http_(request);
  const auto session_header = http_response.headers.find("mcp-session-id");
  if (session_header != http_response.headers.end() &&
      !session_header->second.empty()) {
    std::lock_guard<std::mutex> lock(session_mutex_);
    http_session_id_ = session_header->second;
  }
  if (!http_response.error.empty()) {
    if (error != nullptr) *error = "MCP HTTP request failed: " + http_response.error;
    return false;
  }
  if (http_response.status < 200 || http_response.status >= 300) {
    if (error != nullptr) {
      *error = "MCP HTTP returned status " + std::to_string(http_response.status);
    }
    return false;
  }
  if (response == nullptr) return true;
  std::vector<Json> messages;
  if (!parse_http_messages(http_response.body, &messages, error)) return false;
  for (const Json& item : messages) {
    if (item.is_object() && item["id"].is_number() &&
        static_cast<long long>(item["id"].as_number()) ==
            static_cast<long long>(message["id"].as_number())) {
      *response = item;
      return true;
    }
  }
  if (error != nullptr) *error = "MCP HTTP response did not contain the request id";
  return false;
}

bool McpClient::answer_server_request(const Json& message, std::string* error) {
  if (message["method"].as_string() != "sampling/createMessage") {
    if (error != nullptr) *error = "method not supported by ps5-harness";
    return false;
  }
  if (!sampler_) {
    if (error != nullptr) *error = "sampling is not configured";
    return false;
  }
  Json reply = Json::object();
  reply["jsonrpc"] = "2.0";
  reply["id"] = message["id"];
  try {
    reply["result"] = sampler_(message["params"]);
  } catch (const std::exception& failure) {
    if (error != nullptr) *error = std::string("sampling failed: ") + failure.what();
    return false;
  }
  if (!reply["result"].is_object()) {
    if (error != nullptr) *error = "sampling callback did not return an object";
    return false;
  }
  if (http_transport()) {
    Json ignored;
    return post_http(reply, config_.call_timeout_ms, nullptr, error);
  }
  return write_message(reply, error);
}

bool McpClient::request_http(const std::string& method, const Json& params,
                             int timeout_ms, Json* result, std::string* error) {
  const long long id = next_id_++;
  Json message = Json::object();
  message["jsonrpc"] = "2.0";
  message["id"] = id;
  message["method"] = method;
  if (params.is_object()) message["params"] = params;
  std::vector<Json> messages;
  HttpRequest request;
  request.method = "POST";
  request.url = config_.url;
  request.timeout_seconds = timeout_ms > 0 ? (timeout_ms / 1000) + 2 : 60;
  request.max_body_bytes = 4u * 1024u * 1024u;
  bool has_content_type = false;
  bool has_accept = false;
  bool has_authorization = false;
  for (const auto& header : config_.headers) {
    std::string name = header.first;
    for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    has_content_type = has_content_type || name == "content-type";
    has_accept = has_accept || name == "accept";
    has_authorization = has_authorization || name == "authorization";
    request.headers.emplace_back(header.first, header.second);
  }
  if (!has_content_type) {
    request.headers.emplace_back("Content-Type", "application/json");
  }
  if (!has_accept) {
    request.headers.emplace_back("Accept", "application/json, text/event-stream");
  }
  if (!auth_token_.empty() && !has_authorization) {
    request.headers.emplace_back("Authorization", "Bearer " + auth_token_);
  }
  {
    std::lock_guard<std::mutex> lock(session_mutex_);
    if (!http_session_id_.empty()) {
      request.headers.emplace_back("Mcp-Session-Id", http_session_id_);
    }
  }
  request.body = message.dump();
  const HttpResponse http_response = http_(request);
  const auto session_header = http_response.headers.find("mcp-session-id");
  if (session_header != http_response.headers.end() &&
      !session_header->second.empty()) {
    std::lock_guard<std::mutex> lock(session_mutex_);
    http_session_id_ = session_header->second;
  }
  if (!http_response.error.empty()) {
    if (error != nullptr) *error = "MCP HTTP request failed: " + http_response.error;
    return false;
  }
  if (http_response.status < 200 || http_response.status >= 300) {
    if (error != nullptr) {
      *error = "MCP HTTP returned status " + std::to_string(http_response.status);
    }
    return false;
  }
  if (!parse_http_messages(http_response.body, &messages, error)) return false;
  for (const Json& item : messages) {
    if (!item.is_object()) continue;
    if (item["method"].is_string() && item["id"].is_number()) {
      std::string server_error;
      if (!answer_server_request(item, &server_error) && !server_error.empty()) {
        // A server request that cannot be answered is reported, but does not
        // hide a valid response for our own request that may follow.
      }
      continue;
    }
    if (item["id"].is_number() &&
        static_cast<long long>(item["id"].as_number()) == id) {
      if (item["error"].is_object()) {
        if (error != nullptr) {
          *error = item["error"]["message"].as_string("MCP error");
        }
        return false;
      }
      if (result != nullptr) *result = item["result"];
      return true;
    }
  }
  if (error != nullptr) {
    *error = "MCP HTTP response did not answer " + method + " within " +
             std::to_string(timeout_ms) + " ms";
  }
  return false;
}

bool McpClient::request(const std::string& method, const Json& params,
                        int timeout_ms, Json* result, std::string* error) {
  std::lock_guard<std::mutex> call(call_mutex_);
  if (http_transport()) {
    return request_http(method, params, timeout_ms, result, error);
  }
  const long long id = next_id_++;
  Json message = Json::object();
  message["jsonrpc"] = "2.0";
  message["id"] = id;
  message["method"] = method;
  if (params.is_object()) message["params"] = params;
  std::string write_error;
  if (!write_message(message, &write_error)) {
    if (error != nullptr) *error = write_error;
    return false;
  }
  std::unique_lock<std::mutex> lock(inbox_mutex_);
  const auto deadline = std::chrono::steady_clock::now() +
                        std::chrono::milliseconds(timeout_ms);
  while (true) {
    for (auto item = inbox_.begin(); item != inbox_.end(); ++item) {
      if (!item->is_object() || !(*item)["id"].is_number()) continue;
      if (static_cast<long long>((*item)["id"].as_number()) != id) continue;
      if ((*item)["error"].is_object()) {
        if (error != nullptr) {
          *error = (*item)["error"]["message"].as_string("MCP error");
        }
        inbox_.erase(item);
        return false;
      }
      if (result != nullptr) *result = (*item)["result"];
      inbox_.erase(item);
      return true;
    }
    if (closed_) {
      if (error != nullptr) *error = "server closed the connection";
      return false;
    }
    if (inbox_cv_.wait_until(lock, deadline) == std::cv_status::timeout) {
      inbox_.clear();
      if (error != nullptr) {
        *error = "server did not answer " + method + " within " +
                 std::to_string(timeout_ms) + " ms";
      }
      return false;
    }
  }
}

bool McpClient::notify(const std::string& method, const Json& params) {
  Json message = Json::object();
  message["jsonrpc"] = "2.0";
  message["method"] = method;
  if (params.is_object()) message["params"] = params;
  std::string ignored;
  if (http_transport()) {
    std::lock_guard<std::mutex> call(call_mutex_);
    return post_http(message, config_.startup_timeout_ms, nullptr, &ignored);
  }
  return write_message(message, &ignored);
}

bool McpClient::start(std::string* error) {
  if (error != nullptr) error->clear();
#if !defined(_WIN32)
  // A server can exit between two calls. Writing to its pipe must return an
  // error, not kill the harness with SIGPIPE.
  ::signal(SIGPIPE, SIG_IGN);
#endif
  stop();
  tools_.clear();
  auth_token_.clear();
  if (http_transport()) {
    if (!http_) {
      if (error != nullptr) *error = "no HTTP backend is available for this MCP server";
      return false;
    }
    const UrlPolicy::Decision decision = policy_.check(config_.url);
    if (!decision.allowed) {
      if (error != nullptr) *error = "MCP url blocked by policy: " + decision.reason;
      return false;
    }
    if (!config_.auth_token_env.empty()) {
      const char* token = std::getenv(config_.auth_token_env.c_str());
      if (token == nullptr || *token == '\0') {
        if (error != nullptr) {
          *error = "MCP auth environment variable is empty: " + config_.auth_token_env;
        }
        return false;
      }
      auth_token_ = token;
    }
    started_ = true;
    closed_ = false;
  } else if (!spawn(error)) {
    return false;
  }

  Json initialize = Json::object();
  initialize["protocolVersion"] = "2024-11-05";
  initialize["capabilities"] = Json::object();
  initialize["clientInfo"]["name"] = "ps5-harness";
  initialize["clientInfo"]["version"] = "0.1.0";
  Json ignored;
  if (!request("initialize", initialize, config_.startup_timeout_ms, &ignored,
               error)) {
    stop();
    return false;
  }
  notify("notifications/initialized", Json::object());

  std::string cursor;
  for (int page = 0; page < 8; ++page) {
    Json params = Json::object();
    if (!cursor.empty()) params["cursor"] = cursor;
    Json listed;
    if (!request("tools/list", params, config_.startup_timeout_ms, &listed,
                 error)) {
      stop();
      return false;
    }
    const Json& tools = listed["tools"];
    if (tools.is_array()) {
      for (const Json& item : tools.items()) {
        if (!item.is_object()) continue;
        McpTool tool;
        tool.name = item["name"].as_string();
        if (tool.name.empty()) continue;
        // Filters use the server's original tool name, before the namespaced
        // mcp_<server>_<tool> wrapper. Deny wins over allow.
        if (std::find(config_.denied_tools.begin(), config_.denied_tools.end(),
                      tool.name) != config_.denied_tools.end()) {
          continue;
        }
        if (!config_.allowed_tools.empty() &&
            std::find(config_.allowed_tools.begin(), config_.allowed_tools.end(),
                      tool.name) == config_.allowed_tools.end()) {
          continue;
        }
        tool.description = item["description"].as_string();
        if (item["inputSchema"].is_object()) {
          tool.input_schema = item["inputSchema"];
        } else {
          tool.input_schema = default_schema();
        }
        tools_.push_back(std::move(tool));
        if (tools_.size() >= kMaxTools) break;
      }
    }
    cursor = listed["nextCursor"].as_string();
    if (cursor.empty() || tools_.size() >= kMaxTools) break;
  }
  return true;
}

void McpClient::stop() {
  if (!started_) return;
  stop_process();
  if (reader_.joinable()) reader_.join();
  started_ = false;
  {
    std::lock_guard<std::mutex> lock(inbox_mutex_);
    closed_ = true;
    inbox_.clear();
  }
  read_fd_ = -1;
  if (reader_stream_ != nullptr) {
    std::fclose(reader_stream_);
    reader_stream_ = nullptr;
  }
}

Json McpClient::call_tool(const std::string& tool, const Json& arguments,
                          std::string* error) {
  if (error != nullptr) error->clear();
  if (!started_) {
    if (error != nullptr) *error = "server is not running";
    return Json();
  }
  Json params = Json::object();
  params["name"] = tool;
  params["arguments"] = arguments.is_object() ? arguments : Json::object();
  Json result;
  if (!request("tools/call", params, config_.call_timeout_ms, &result, error)) {
    return Json();
  }
  if (result["isError"].as_bool(false)) {
    const std::string text = tool_result_text(result["content"]);
    if (error != nullptr) *error = text.empty() ? "tool returned an error" : text;
    return result;
  }
  return result;
}

std::size_t start_mcp_servers(
    const std::vector<McpServerConfig>& configs, bool plan_mode,
    std::vector<std::shared_ptr<McpClient>>* clients, const LogFn& log,
    const McpRuntime& runtime) {
  clients->clear();
  if (configs.empty()) return 0;
  if (plan_mode) {
    if (log) {
      log("mcp: " + std::to_string(configs.size()) +
          " server(s) not started in plan mode");
    }
    return 0;
  }
  for (const McpServerConfig& config : configs) {
    auto client = std::make_shared<McpClient>(config);
    client->set_runtime(runtime.http, runtime.policy);
    client->set_sampler(runtime.sampler);
    std::string error;
    if (!client->start(&error)) {
      if (log) log("mcp '" + config.name + "': " + error);
      continue;
    }
    clients->push_back(std::move(client));
  }
  return clients->size();
}

std::size_t register_mcp_tools(
    ToolRegistry& registry,
    const std::vector<std::shared_ptr<McpClient>>& clients, const LogFn& log) {
  std::size_t count = 0;
  for (const std::shared_ptr<McpClient>& client : clients) {
    if (!client) continue;
    for (const McpTool& discovered : client->tools()) {
      std::string base = "mcp_" + sanitize_tool_name(client->name()) + "_" +
                         sanitize_tool_name(discovered.name);
      if (base.size() > 64) base.resize(64);
      std::string name = base;
      int suffix = 2;
      while (registry.has(name)) {
        name = base;
        if (name.size() > 60) name.resize(60);
        name += "_" + std::to_string(suffix++);
      }
      Tool tool;
      tool.name = name;
      tool.description = "[mcp:" + client->name() + "] " + discovered.description;
      tool.parameters = discovered.input_schema.is_object()
                            ? discovered.input_schema
                            : default_schema();
      tool.timeout_ms = client->call_timeout_ms() + 2000;
      const std::shared_ptr<McpClient> owner = client;
      const std::string remote = discovered.name;
      tool.handler = [owner, remote](const Json& arguments) -> Json {
        std::string error;
        const Json result = owner->call_tool(remote, arguments, &error);
        Json out = Json::object();
        if (!error.empty()) {
          out["ok"] = false;
          out["error"] = error;
          out["server"] = owner->name();
          out["tool"] = remote;
          return out;
        }
        out["ok"] = true;
        out["content"] = tool_result_text(result["content"]);
        if (result["isError"].as_bool(false)) out["isError"] = true;
        return out;
      };
      registry.add(std::move(tool));
      ++count;
    }
    if (log) log("mcp '" + client->name() + "': " +
                 std::to_string(client->tools().size()) + " tool(s)");
  }
  return count;
}

}  // namespace ps5h
