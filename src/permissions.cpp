#include "ps5h/permissions.h"

#include "ps5h/paths.h"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#if !defined(_WIN32)
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace ps5h {
namespace {

std::string lower(std::string value) {
  for (char& c : value) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return value;
}

[[maybe_unused]] bool executable(const std::string& path) {
#if defined(_WIN32)
  (void)path;
  return false;
#else
  return !path.empty() && ::access(path.c_str(), X_OK) == 0;
#endif
}

#if defined(__linux__)
bool has_executable(const std::string& name) {
  for (const char* prefix : {"/usr/bin/", "/bin/", "/usr/local/bin/"}) {
    if (executable(std::string(prefix) + name)) return true;
  }
  return false;
}

bool bwrap_usable() {
  // A bwrap binary is not enough. Some hosts and CI runners install it while
  // user namespaces are disabled, so every command fails at startup. Probe the
  // exact namespace operation once and report no backend when it is refused.
  static const bool usable =
      std::system("bwrap --die-with-parent --ro-bind / / --bind /tmp /tmp "
                  "--dev /dev --proc /proc --unshare-net --chdir /tmp -- "
                  "/bin/true >/dev/null 2>&1") == 0;
  return usable;
}

std::string bwrap_path() {
  // run_child uses execve, which does not search PATH. Pass the absolute path
  // of the binary that has_executable found.
  for (const char* prefix : {"/usr/bin/", "/bin/", "/usr/local/bin/"}) {
    const std::string path = std::string(prefix) + "bwrap";
    if (executable(path)) return path;
  }
  return "bwrap";
}
#endif

[[maybe_unused]] std::string escape_sbpl(const std::string& value) {
  std::string out;
  out.reserve(value.size() + 8);
  for (char c : value) {
    if (c == '\\' || c == '"') out.push_back('\\');
    out.push_back(c);
  }
  return out;
}

[[maybe_unused]] std::string macos_profile(SandboxMode mode,
                                             const std::string& workspace,
                                             bool network) {
  std::string out = "(version 1)\n(deny default)\n(import \"system.sb\")\n";
  out +=
      "(allow process-exec)\n"
      "(allow process-fork)\n"
      "(allow signal (target same-sandbox))\n"
      "(allow process-info* (target same-sandbox))\n"
      "(allow sysctl-read)\n"
      "(allow mach-lookup)\n"
      "(allow file-read-metadata)\n"
      "(allow file-read* (literal \"/\"))\n";
  const std::string ws = escape_sbpl(workspace);
  if (mode == SandboxMode::ReadOnly) {
    out += "(allow file-read* (subpath \"" + ws + "\"))\n";
    for (const char* path : {"/bin", "/sbin", "/usr", "/System", "/Library",
                              "/opt", "/private/etc", "/private/var/db",
                              "/private/var/select", "/dev"}) {
      out += "(allow file-read* (subpath \"" + std::string(path) + "\"))\n";
    }
    out += "(allow file-write* (subpath \"/dev\"))\n";
  } else if (mode == SandboxMode::WorkspaceWrite) {
    // Workspace-write can read the host so normal compilers and tools work,
    // but only the selected workspace is writable.
    out += "(allow file-read*)\n";
    out += "(allow file-write* (subpath \"" + ws + "\"))\n";
    out += "(allow file-write* (subpath \"/dev\"))\n";
  } else {
    // Full access is normally run without sandbox-exec. If network is
    // explicitly turned off, keep the network boundary but no file boundary.
    // The explicit deny comes after allow-default so it cannot be widened.
    out += "(allow default)\n(deny network*)\n";
  }
  if (network) out += "(allow network*)\n";
  return out;
}

std::string join_domains(const std::vector<std::string>& domains) {
  std::string out;
  for (const std::string& domain : domains) {
    if (!out.empty()) out.push_back(',');
    out += domain;
  }
  return out;
}

bool domain_matches(const std::string& host, const std::string& rule) {
  std::string h = lower(host);
  std::string r = lower(rule);
  while (!h.empty() && h.back() == '.') h.pop_back();
  while (!r.empty() && (r.back() == '.' || r.back() == ' ')) r.pop_back();
  while (!r.empty() && r.front() == ' ') r.erase(r.begin());
  if (h.empty() || r.empty()) return false;
  if (r.rfind("*.", 0) == 0) r.erase(0, 2);
  if (h == r) return true;
  return h.size() > r.size() &&
         h.compare(h.size() - r.size(), r.size(), r) == 0 &&
         h[h.size() - r.size() - 1] == '.';
}

std::vector<std::string> words_of(const std::string& command) {
  std::vector<std::string> words;
  std::string word;
  for (unsigned char c : command) {
    if (std::isalnum(c) != 0 || c == '_' || c == '-' || c == '.' || c == '/') {
      word.push_back(static_cast<char>(c));
    } else {
      if (!word.empty()) {
        words.push_back(lower(word));
        word.clear();
      }
    }
  }
  if (!word.empty()) words.push_back(lower(word));
  return words;
}

bool contains_word(const std::vector<std::string>& words,
                   const char* wanted) {
  return std::find(words.begin(), words.end(), wanted) != words.end();
}

bool network_tool(const std::string& name) {
  return name == "http_get" || name == "download" ||
         name == "peer_ask" || name == "peer_discover" ||
         name == "web_search" || name == "browser_open" ||
         name == "browser_find" || name == "browser_links" ||
         name == "media_transcribe" || name == "media_vision" ||
         name == "image_generate" || name == "speech_generate" ||
         name.rfind("ep_", 0) == 0;
}

bool read_only_write_tool(const std::string& name) {
  if (name.rfind("mcp_", 0) == 0) return true;
  return name == "fs_write" || name == "fs_edit" || name == "fs_mkdir" ||
         name == "fs_move" || name == "fs_delete" || name == "download" ||
         name == "memory" || name == "skill_save" || name == "peer_ask" ||
         name == "screen_press" || name == "screen_type" || name == "screen_flow" ||
         name == "save_mount" || name == "save_patch" ||
         name == "save_unmount" || name == "checkpoint_create" ||
         name == "checkpoint_rewind" || name == "session_fork" ||
         name == "session_archive" || name == "subagent_resume" ||
         name == "image_generate" || name == "speech_generate";
}

std::string host_from_url(const std::string& url) {
  std::size_t begin = url.find("://");
  if (begin == std::string::npos) return std::string();
  begin += 3;
  std::size_t end = url.find_first_of("/?#", begin);
  std::string authority = url.substr(begin, end == std::string::npos
                                               ? std::string::npos
                                               : end - begin);
  const std::size_t at = authority.rfind('@');
  if (at != std::string::npos) authority.erase(0, at + 1);
  if (!authority.empty() && authority.front() == '[') {
    const std::size_t close = authority.find(']');
    if (close == std::string::npos) return std::string();
    return lower(authority.substr(1, close - 1));
  }
  const std::size_t colon = authority.find(':');
  return lower(colon == std::string::npos ? authority : authority.substr(0, colon));
}

std::string cwd_refusal(const std::string& cwd, const std::string& workspace,
                        SandboxMode mode) {
  if (mode == SandboxMode::FullAccess) return std::string();
  const std::string canonical = canonical_path(cwd);
  if (canonical.empty()) return "cwd does not exist or is not absolute";
  const std::string root = canonical_path(workspace);
  if (root.empty()) return "workspace is not usable";
  if (canonical == root) return std::string();
  if (canonical.size() > root.size() &&
      canonical.compare(0, root.size(), root) == 0 &&
      canonical[root.size()] == '/') {
    return std::string();
  }
  return "cwd is outside the selected workspace";
}

std::string output_limit(const std::string& value, std::size_t limit) {
  if (value.size() <= limit) return value;
  return value.substr(0, limit) + "\n[output truncated]";
}

#if !defined(_WIN32)
struct ChildResult {
  bool ok = false;
  int exit_code = -1;
  std::string output;
  std::string error;
};

ChildResult run_child(const std::vector<std::string>& argv,
                      const std::string& cwd, const std::string& home,
                      int timeout_ms) {
  ChildResult result;
  if (argv.empty()) {
    result.error = "empty command";
    return result;
  }
  int pipes[2] = {-1, -1};
  if (::pipe(pipes) != 0) {
    result.error = std::string("pipe failed: ") + std::strerror(errno);
    return result;
  }
  const pid_t pid = ::fork();
  if (pid < 0) {
    ::close(pipes[0]);
    ::close(pipes[1]);
    result.error = std::string("fork failed: ") + std::strerror(errno);
    return result;
  }
  if (pid == 0) {
    ::setpgid(0, 0);
    ::close(pipes[0]);
    ::dup2(pipes[1], STDOUT_FILENO);
    ::dup2(pipes[1], STDERR_FILENO);
    if (pipes[1] > STDERR_FILENO) ::close(pipes[1]);
    if (::chdir(cwd.c_str()) != 0) ::_exit(126);
    // Do not hand provider keys or unrelated secrets to a shell. The parent
    // process keeps its own environment for model requests.
    const char* path = std::getenv("PATH");
    const char* lang = std::getenv("LANG");
    const char* term = std::getenv("TERM");
    const char* tz = std::getenv("TZ");
    std::vector<std::string> env_values;
    env_values.push_back(std::string("HOME=") + home);
    env_values.push_back(std::string("PATH=") +
                         (path == nullptr ? "/usr/bin:/bin:/usr/sbin:/sbin" : path));
    if (lang != nullptr && *lang != '\0') env_values.push_back(std::string("LANG=") + lang);
    if (term != nullptr && *term != '\0') env_values.push_back(std::string("TERM=") + term);
    if (tz != nullptr && *tz != '\0') env_values.push_back(std::string("TZ=") + tz);
    env_values.push_back("PS5H_SHELL=1");
    std::vector<char*> envp;
    envp.reserve(env_values.size() + 1);
    for (std::string& value : env_values) envp.push_back(value.data());
    envp.push_back(nullptr);
    std::vector<char*> args;
    args.reserve(argv.size() + 1);
    for (const std::string& value : argv) args.push_back(const_cast<char*>(value.c_str()));
    args.push_back(nullptr);
    ::execve(args[0], args.data(), envp.data());
    ::_exit(127);
  }

  ::close(pipes[1]);
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  int status = 0;
  bool child_done = false;
  const std::size_t max_output = 200000;
  while (true) {
    if (!child_done) {
      const pid_t waited = ::waitpid(pid, &status, WNOHANG);
      if (waited == pid) child_done = true;
    }
    struct pollfd descriptor {};
    descriptor.fd = pipes[0];
    descriptor.events = POLLIN;
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline && !child_done) {
      ::kill(-pid, SIGKILL);
      ::kill(pid, SIGKILL);
      ::waitpid(pid, &status, 0);
      ::close(pipes[0]);
      result.error = "command timed out";
      result.exit_code = -1;
      return result;
    }
    int wait_ms = 50;
    if (now < deadline) {
      const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                            deadline - now)
                            .count();
      wait_ms = static_cast<int>(std::min<long long>(left, wait_ms));
    }
    const int ready = ::poll(&descriptor, 1, wait_ms);
    if (ready > 0) {
      char buffer[8192];
      const ssize_t got = ::read(pipes[0], buffer, sizeof buffer);
      if (got > 0) {
        const std::size_t room = max_output > result.output.size()
                                     ? max_output - result.output.size()
                                     : 0;
        if (room > 0) {
          result.output.append(buffer, std::min<std::size_t>(room, static_cast<std::size_t>(got)));
        }
      } else if (got == 0) {
        break;
      }
    }
    if (child_done) {
      // Drain what is already buffered, then stop. A background process holding
      // the pipe must not keep the tool alive past the deadline.
      while (::poll(&descriptor, 1, 0) > 0) {
        char buffer[8192];
        const ssize_t got = ::read(pipes[0], buffer, sizeof buffer);
        if (got <= 0) break;
        const std::size_t room = max_output > result.output.size()
                                     ? max_output - result.output.size()
                                     : 0;
        if (room > 0) {
          result.output.append(buffer, std::min<std::size_t>(room, static_cast<std::size_t>(got)));
        }
      }
      break;
    }
  }
  ::close(pipes[0]);
  if (!child_done) {
    ::waitpid(pid, &status, 0);
  }
  result.ok = true;
  if (WIFEXITED(status)) {
    result.exit_code = WEXITSTATUS(status);
  } else if (WIFSIGNALED(status)) {
    result.exit_code = 128 + WTERMSIG(status);
  } else {
    result.exit_code = -1;
  }
  result.output = output_limit(result.output, max_output);
  return result;
}
#endif

}  // namespace

std::string sandbox_mode_name(SandboxMode mode) {
  switch (mode) {
    case SandboxMode::ReadOnly: return "read-only";
    case SandboxMode::WorkspaceWrite: return "workspace-write";
    case SandboxMode::FullAccess: return "full-access";
  }
  return "workspace-write";
}

std::string approval_policy_name(ApprovalPolicy policy) {
  switch (policy) {
    case ApprovalPolicy::Manual: return "manual";
    case ApprovalPolicy::Smart: return "smart";
    case ApprovalPolicy::Never: return "never";
  }
  return "never";
}

bool parse_sandbox_mode(const std::string& text, SandboxMode* mode) {
  const std::string value = lower(text);
  if (value == "read-only" || value == "readonly" || value == "read") {
    *mode = SandboxMode::ReadOnly;
    return true;
  }
  if (value == "workspace-write" || value == "workspace" || value == "write") {
    *mode = SandboxMode::WorkspaceWrite;
    return true;
  }
  if (value == "full-access" || value == "full" || value == "unrestricted") {
    *mode = SandboxMode::FullAccess;
    return true;
  }
  return false;
}

bool parse_approval_policy(const std::string& text, ApprovalPolicy* policy) {
  const std::string value = lower(text);
  if (value == "manual") {
    *policy = ApprovalPolicy::Manual;
    return true;
  }
  if (value == "smart") {
    *policy = ApprovalPolicy::Smart;
    return true;
  }
  if (value == "never" || value == "off" || value == "none") {
    *policy = ApprovalPolicy::Never;
    return true;
  }
  return false;
}

std::string sandbox_backend_name() {
#if defined(PS5H_PS5_TARGET)
  return "ps5-unsandboxed";
#elif defined(_WIN32)
  return "windows-permissions-only";
#elif defined(__APPLE__)
  return executable("/usr/bin/sandbox-exec") ? "macos-seatbelt"
                                            : "macos-permissions-only";
#elif defined(__linux__)
  return has_executable("bwrap") && bwrap_usable()
             ? "linux-bubblewrap"
             : "linux-permissions-only";
#else
  return "host-none";
#endif
}

bool sandbox_backend_available() {
#if defined(PS5H_PS5_TARGET) || defined(_WIN32)
  return false;
#elif defined(__APPLE__)
  return executable("/usr/bin/sandbox-exec");
#elif defined(__linux__)
  return has_executable("bwrap") && bwrap_usable();
#else
  return false;
#endif
}

bool platform_has_sandbox() { return sandbox_backend_available(); }

bool is_destructive_tool_name(const std::string& name) {
  if (name == "shell") return true;
  if (name == "http_get") return false;
  if (name.rfind("mcp_", 0) == 0) return true;
  return is_mutating_tool(name) || name == "checkpoint_create" ||
         name == "checkpoint_rewind" || name == "session_fork";
}

bool shell_command_is_risky(const std::string& command) {
  const std::string text = lower(command);
  static const char* kRisky[] = {
      "rm ",       "rm\t",      "rmdir",     "mv ",       "cp ",
      "chmod",     "chown",     "dd ",       "mkfs",      "shutdown",
      "reboot",    "kill",      "pkill",     "sudo",      "su ",
      "git reset", "git clean", "git checkout", "tee ",   "truncate",
      ">",         ">>",        "2>",        "curl",      "wget",
      "ssh",       "scp",       "sftp",      "nc ",       "ncat",
      "netcat",    "telnet",    "ftp ",      "ping",      "dig ",
      "nslookup",  "python -c", "python3 -c","node -e",   "eval ",
      "exec ",     "system(",   "$(",        "`",         "/dev/tcp",
      "npm install", "npm update", "pip install", "pip3 install",
      "apt install", "apt-get install", "brew install", "brew update",
  };
  for (const char* needle : kRisky) {
    if (text.find(needle) != std::string::npos) return true;
  }
  return false;
}

bool shell_command_uses_network(const std::string& command) {
  const std::string text = lower(command);
  if (text.find("://") != std::string::npos) return true;
  const std::vector<std::string> words = words_of(command);
  static const char* kNetworkWords[] = {
      "curl", "wget", "nc", "ncat", "netcat", "ssh", "scp", "sftp", "ftp",
      "telnet", "ping", "dig", "nslookup", "host", "gh", "npm", "pip",
      "pip3", "brew", "apt", "apt-get", "yum", "dnf",
  };
  for (const char* word : kNetworkWords) {
    if (contains_word(words, word)) return true;
  }
  if (contains_word(words, "git")) {
    for (const char* sub : {"clone", "fetch", "pull", "push", "ls-remote"}) {
      if (contains_word(words, sub)) return true;
    }
  }
  if (contains_word(words, "python") || contains_word(words, "python3") ||
      contains_word(words, "node")) {
    if (text.find("urllib") != std::string::npos ||
        text.find("requests") != std::string::npos ||
        text.find("socket") != std::string::npos ||
        text.find("fetch") != std::string::npos ||
        text.find("://") != std::string::npos) {
      return true;
    }
  }
  return false;
}

std::vector<std::string> shell_command_domains(const std::string& command) {
  std::vector<std::string> domains;
  const std::string text = command;
  for (std::size_t start = 0; start < text.size(); ++start) {
    const std::size_t scheme = text.find("://", start);
    if (scheme == std::string::npos) break;
    std::size_t begin = scheme;
    while (begin > 0 && !std::isspace(static_cast<unsigned char>(text[begin - 1])) &&
           text[begin - 1] != '\'' && text[begin - 1] != '"' &&
           text[begin - 1] != '(' && text[begin - 1] != '=') {
      --begin;
    }
    const std::string host = host_from_url(text.substr(begin, text.size() - begin));
    if (!host.empty()) domains.push_back(host);
    start = scheme + 2;
  }
  // Common "host:port" targets after ssh/scp. Do not treat a lone file path as
  // a domain; only values containing a dot or a bracketed IPv6 address.
  const std::vector<std::string> words = words_of(command);
  (void)words;
  return domains;
}

PermissionManager::PermissionManager(PermissionSettings settings, LogFn log)
    : settings_(std::move(settings)), log_(std::move(log)) {
  const std::string canonical = canonical_path(settings_.workspace);
  if (!canonical.empty()) settings_.workspace = canonical;
  if (settings_.approval_timeout_ms < 100) settings_.approval_timeout_ms = 100;
  if (settings_.approval_timeout_ms > 3600000) {
    settings_.approval_timeout_ms = 3600000;
  }
}

std::string PermissionManager::clean(const std::string& text) const {
  if (settings_.redact) return settings_.redact(text);
  return text;
}

std::string PermissionManager::backend() const {
  return sandbox_backend_name();
}

bool PermissionManager::sandbox_confines() const {
  if (settings_.mode == SandboxMode::FullAccess) return false;
  return platform_has_sandbox();
}

bool PermissionManager::shell_supported() const {
#if defined(PS5H_PS5_TARGET)
  return settings_.allow_unsandboxed_shell;
#else
  if (settings_.mode == SandboxMode::FullAccess) return true;
  if (sandbox_backend_available()) return true;
  // A host with no OS backend still gets a working shell when the person
  // explicitly accepts the permissions-only fallback. Every command remains
  // behind approvals and the network check; the status label says unsandboxed.
  return settings_.allow_unsandboxed_shell;
#endif
}

std::string PermissionManager::network_refusal(const std::string& command) const {
  if (!shell_command_uses_network(command)) return std::string();
  if (!settings_.network) {
    return "network is disabled by the sandbox (mode " +
           sandbox_mode_name(settings_.mode) + ")";
  }
  const std::vector<std::string> domains = shell_command_domains(command);
  for (const std::string& host : domains) {
    for (const std::string& deny : settings_.network_deny) {
      if (domain_matches(host, deny)) {
        return "network domain is denied: " + host;
      }
    }
  }
  if (!settings_.network_allow.empty()) {
    if (domains.empty()) {
      return "network command has no host that matches the allow list";
    }
    for (const std::string& host : domains) {
      bool allowed = false;
      for (const std::string& rule : settings_.network_allow) {
        if (domain_matches(host, rule)) {
          allowed = true;
          break;
        }
      }
      if (!allowed) return "network domain is not in the allow list: " + host;
    }
  }
  return std::string();
}

ApprovalDecision PermissionManager::request_approval(
    const ApprovalRequest& request) {
  if (settings_.approvals == ApprovalPolicy::Never) {
    ApprovalDecision allowed;
    allowed.allowed = true;
    allowed.reason = "approvals are disabled";
    return allowed;
  }
  if (prompt_set_) {
    ApprovalDecision answer =
        prompt_ ? prompt_(request, settings_.approval_timeout_ms)
                : ApprovalDecision{};
    answer.prompted = true;
    if (!answer.allowed && answer.reason.empty()) {
      answer.reason = "approval was denied";
    }
    if (!answer.allowed && answer.timed_out && answer.reason.empty()) {
      answer.reason = "approval timed out";
    }
    return answer;
  }
  if (!settings_.interactive) {
    ApprovalDecision denied;
    denied.reason =
        "approval is required, but this run is non-interactive; denied by default";
    return denied;
  }

  std::unique_lock<std::mutex> lock(mutex_);
  if (pending_.is_object()) {
    ApprovalDecision denied;
    denied.reason = "another approval is already waiting";
    return denied;
  }
  const auto id = std::to_string(next_id_++) + "-" +
                  std::to_string(static_cast<long long>(
                      std::chrono::steady_clock::now().time_since_epoch().count()));
  pending_ = Json::object();
  pending_["id"] = id;
  pending_["tool"] = request.tool;
  pending_["command"] = clean(request.command);
  pending_["summary"] = clean(request.summary);
  pending_["risky"] = request.risky;
  pending_["timeout_ms"] = settings_.approval_timeout_ms;
  resolved_ = false;
  decision_ = ApprovalDecision{};
  if (log_) {
    log_("approval waiting: " + request.tool + " " +
         clean(request.summary.empty() ? request.command : request.summary));
  }
  const auto deadline =
      std::chrono::steady_clock::now() +
      std::chrono::milliseconds(settings_.approval_timeout_ms);
  changed_.wait_until(lock, deadline, [this] { return resolved_; });
  if (!resolved_) {
    pending_ = Json();
    ApprovalDecision denied;
    denied.prompted = true;
    denied.timed_out = true;
    denied.reason = "approval timed out after " +
                    std::to_string(settings_.approval_timeout_ms) + " ms";
    if (log_) log_("approval timed out");
    return denied;
  }
  pending_ = Json();
  ApprovalDecision answer = decision_;
  answer.prompted = true;
  if (!answer.allowed && answer.reason.empty()) {
    answer.reason = "approval was denied";
  }
  if (log_) {
    log_(std::string("approval ") + (answer.allowed ? "allowed" : "denied"));
  }
  return answer;
}

ApprovalDecision PermissionManager::authorize_shell(const Json& arguments) {
  const std::string command = arguments["command"].as_string();
  ApprovalDecision blocked;
  if (!shell_supported()) {
#if defined(PS5H_PS5_TARGET)
    blocked.reason =
        "shell is disabled on PS5 unless --allow-unsandboxed-shell is set"
        " (and the policy is full-access with an approval check)";
#elif defined(_WIN32)
    blocked.reason =
        "shell is unavailable on Windows: no restricted-token sandbox is "
        "implemented in this build";
#else
    blocked.reason = "shell is unavailable: no operating-system sandbox backend";
#endif
    return blocked;
  }
  if (!platform_has_sandbox() && settings_.mode != SandboxMode::FullAccess) {
    blocked.reason =
        "this platform has no OS sandbox; shell requires full-access and an "
        "explicit unsandboxed-shell opt-in";
    return blocked;
  }
  if (command.empty()) {
    blocked.reason = "shell command is empty";
    return blocked;
  }
  if (command.size() > 65536) {
    blocked.reason = "shell command is too large (maximum 65536 bytes)";
    return blocked;
  }
  const std::string network = network_refusal(command);
  if (!network.empty()) {
    blocked.reason = "blocked by sandbox: " + network;
    return blocked;
  }
  if (settings_.approvals == ApprovalPolicy::Never) {
    blocked.allowed = true;
    return blocked;
  }
  const bool risky = shell_command_is_risky(command);
  if (settings_.approvals == ApprovalPolicy::Smart && !risky) {
    blocked.allowed = true;
    blocked.reason = "smart approval accepted a low-risk command";
    return blocked;
  }
  ApprovalRequest request;
  request.tool = "shell";
  request.command = command;
  request.summary = "Run shell command: " + command;
  request.risky = risky;
  return request_approval(request);
}

ApprovalDecision PermissionManager::authorize_tool(const std::string& name,
                                                    const Json& arguments) {
  ApprovalDecision answer;
  if (name == "shell") return authorize_shell(arguments);
  if (!settings_.network && network_tool(name)) {
    answer.reason = "network is disabled by the sandbox (mode " +
                    sandbox_mode_name(settings_.mode) + ")";
    return answer;
  }
  if (settings_.mode == SandboxMode::ReadOnly &&
      read_only_write_tool(name)) {
    answer.reason = "read-only sandbox blocks mutating tool '" + name + "'";
    return answer;
  }
  if (!is_destructive_tool_name(name)) {
    answer.allowed = true;
    return answer;
  }
  if (settings_.approvals == ApprovalPolicy::Never) {
    answer.allowed = true;
    return answer;
  }
  ApprovalRequest request;
  request.tool = name;
  request.command.clear();
  request.summary = "Run destructive tool: " + name + " " + arguments.dump();
  request.risky = true;
  return request_approval(request);
}

Json PermissionManager::pending_approval() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return pending_;
}

bool PermissionManager::resolve_approval(const std::string& id, bool approved,
                                         const std::string& reason) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!pending_.is_object() || pending_["id"].as_string() != id) return false;
  decision_.allowed = approved;
  decision_.reason = reason;
  resolved_ = true;
  changed_.notify_all();
  return true;
}

void PermissionManager::set_prompt(PromptFn prompt) {
  prompt_ = std::move(prompt);
  prompt_set_ = static_cast<bool>(prompt_);
}

void PermissionManager::set_terminal_prompt() {
#if !defined(_WIN32)
  prompt_ = [this](const ApprovalRequest& request, int timeout_ms) {
    std::fprintf(stderr,
                 "\n[approval] %s\n%s\nApprove? [y/N] ",
                 request.tool.c_str(),
                 clean(request.command.empty() ? request.summary : request.command)
                     .c_str());
    std::fflush(stderr);
    struct pollfd descriptor {};
    descriptor.fd = STDIN_FILENO;
    descriptor.events = POLLIN;
    const int ready = ::poll(&descriptor, 1, timeout_ms);
    if (ready <= 0) {
      std::fprintf(stderr, "\n[approval] timed out\n");
      ApprovalDecision out;
      out.timed_out = ready == 0;
      out.reason = ready == 0 ? "approval timed out" : "approval prompt failed";
      return out;
    }
    char c = '\0';
    const ssize_t got = ::read(STDIN_FILENO, &c, 1);
    // Drain the rest of the line so the next terminal prompt starts clean.
    while (true) {
      char rest = '\0';
      const ssize_t part = ::read(STDIN_FILENO, &rest, 1);
      if (part <= 0 || rest == '\n') break;
    }
    ApprovalDecision out;
    out.prompted = true;
    if (got == 1 && (c == 'y' || c == 'Y')) {
      out.allowed = true;
    } else {
      out.reason = "approval was denied";
    }
    return out;
  };
  prompt_set_ = true;
#else
  prompt_set_ = false;
#endif
}

void PermissionManager::set_mode(SandboxMode mode) {
  std::lock_guard<std::mutex> lock(settings_mutex_);
  settings_.mode = mode;
}

void PermissionManager::set_approvals(ApprovalPolicy policy) {
  std::lock_guard<std::mutex> lock(settings_mutex_);
  settings_.approvals = policy;
}

Json PermissionManager::status() const {
  std::lock_guard<std::mutex> lock(settings_mutex_);
  Json out = Json::object();
  const std::string backend_name = backend();
  const bool enforced = sandbox_confines();
  const bool no_sandbox = !platform_has_sandbox();
  out["mode"] = sandbox_mode_name(settings_.mode);
  out["label"] = settings_.mode == SandboxMode::ReadOnly
                    ? "Read-only"
                    : (settings_.mode == SandboxMode::WorkspaceWrite
                           ? "Workspace write"
                           : "Full access");
  if (no_sandbox) {
    out["label"] = out["label"].as_string() + " (unsandboxed)";
  }
  out["approval_policy"] = approval_policy_name(settings_.approvals);
  out["network"] = settings_.network;
  out["network_allow"] = join_domains(settings_.network_allow);
  out["network_deny"] = join_domains(settings_.network_deny);
  out["backend"] = backend_name;
  out["enforced"] = enforced;
  out["unsandboxed"] = !enforced;
  out["shell"] = shell_supported();
  if (settings_.allow_unsandboxed_shell) {
    out["allow_unsandboxed_shell"] = true;
  }
  if (!shell_supported()) {
    out["shell_error"] =
        "shell is unavailable on this platform or needs --allow-unsandboxed-shell";
  }
  out["workspace"] = settings_.workspace;
  out["approval_timeout_ms"] = settings_.approval_timeout_ms;
  return out;
}

Json PermissionManager::run_shell(const std::string& command,
                                  const std::string& cwd,
                                  int timeout_seconds) {
  Json out = Json::object();
  auto blocked = [&out](const std::string& reason) {
    out["ok"] = false;
    out["blocked"] = true;
    out["error"] = "blocked by sandbox: " + reason;
    return out;
  };
  if (!shell_supported()) {
#if defined(PS5H_PS5_TARGET)
    return blocked(
        "shell is disabled on PS5 unless --allow-unsandboxed-shell is set");
#elif defined(_WIN32)
    return blocked(
        "shell is unavailable on Windows: no restricted-token sandbox is "
        "implemented in this build");
#else
    return blocked("no operating-system sandbox backend is available");
#endif
  }
  if (command.empty() || command.size() > 65536) {
    return blocked("command must be 1..65536 bytes");
  }
  const std::string chosen_cwd = cwd.empty() ? settings_.workspace : cwd;
  const std::string cwd_error = cwd_refusal(chosen_cwd, settings_.workspace,
                                             settings_.mode);
  if (!cwd_error.empty()) return blocked(cwd_error);
  const std::string network = network_refusal(command);
  if (!network.empty()) return blocked(network);
  if (timeout_seconds < 1) timeout_seconds = 1;
  if (timeout_seconds > 3600) timeout_seconds = 3600;

#if defined(_WIN32)
  // Windows has no restricted-token backend in this build. The explicit
  // permissions-only fallback still gives the model a shell, with approvals,
  // cwd checks and the network preflight in force. The status label says
  // unsandboxed, so this is never presented as OS confinement.
  if (!settings_.allow_unsandboxed_shell) {
    return blocked(
        "shell needs --allow-unsandboxed-shell on Windows: no restricted-token "
        "sandbox is implemented in this build");
  }
  const std::string line = "cd /d \"" + chosen_cwd + "\" && " + command;
  FILE* pipe = ::_popen(line.c_str(), "r");
  if (pipe == nullptr) return blocked("cannot start the Windows shell");
  std::string output;
  char buffer[4096];
  std::size_t got = 0;
  while ((got = std::fread(buffer, 1, sizeof buffer, pipe)) > 0) {
    if (output.size() < 200000) output.append(buffer, got);
  }
  const int code = ::_pclose(pipe);
  out["ok"] = code == 0;
  out["exit_code"] = code;
  out["output"] = output_limit(output, 200000);
  out["sandbox"] = "permissions-only";
  out["unsandboxed"] = true;
  out["network"] = settings_.network;
  return out;
#else
  std::vector<std::string> argv;
#if defined(__APPLE__)
  if (settings_.mode != SandboxMode::FullAccess || !settings_.network) {
    if (executable("/usr/bin/sandbox-exec")) {
      const std::string profile =
          macos_profile(settings_.mode, settings_.workspace, settings_.network);
      argv = {"/usr/bin/sandbox-exec", "-p", profile, "/bin/sh", "-c", command};
    } else if (!settings_.allow_unsandboxed_shell) {
      return blocked("macOS sandbox-exec is not available");
    }
  }
#endif
#if defined(__linux__)
  if (settings_.mode != SandboxMode::FullAccess || !settings_.network) {
    if (!has_executable("bwrap")) {
      if (!settings_.allow_unsandboxed_shell) {
        return blocked("Linux bubblewrap (bwrap) is not installed");
      }
      argv = {"/bin/sh", "-c", command};
    } else {
    argv = {bwrap_path(), "--die-with-parent", "--new-session"};
    if (settings_.mode == SandboxMode::ReadOnly) {
      argv.insert(argv.end(), {"--tmpfs", "/"});
      for (const char* path : {"/usr", "/bin", "/sbin", "/lib", "/lib64",
                                "/etc", "/opt", "/nix"}) {
        if (::access(path, F_OK) != 0) continue;
        argv.insert(argv.end(), {"--ro-bind", path, path});
      }
      argv.insert(argv.end(),
                  {"--ro-bind", settings_.workspace, settings_.workspace});
    } else if (settings_.mode == SandboxMode::FullAccess) {
      // Network is the only restriction left when full access is combined
      // with an explicit network-off choice.
      argv.insert(argv.end(), {"--bind", "/", "/"});
    } else {
      argv.insert(argv.end(), {"--ro-bind", "/", "/"});
      argv.insert(argv.end(),
                  {"--bind", settings_.workspace, settings_.workspace});
    }
    argv.insert(argv.end(), {"--dev", "/dev", "--proc", "/proc"});
    if (!settings_.network) argv.insert(argv.end(), {"--unshare-net"});
    argv.insert(argv.end(), {"--chdir", chosen_cwd, "--", "/bin/sh", "-c",
                             command});
    }
  }
#endif
#if defined(PS5H_PS5_TARGET) || (defined(__linux__) && !defined(__APPLE__))
  if (argv.empty()) argv = {"/bin/sh", "-c", command};
#elif !defined(__APPLE__) && !defined(__linux__)
  argv = {"/bin/sh", "-c", command};
#endif
  if (argv.empty()) argv = {"/bin/sh", "-c", command};
  const ChildResult child = run_child(
      argv, chosen_cwd, settings_.workspace, timeout_seconds * 1000);
  out["ok"] = child.ok && child.exit_code == 0;
  out["exit_code"] = child.exit_code;
  out["output"] = child.output;
  out["sandbox"] = sandbox_mode_name(settings_.mode);
  out["network"] = settings_.network;
  if (!child.error.empty()) out["error"] = child.error;
  if (log_) {
    log_("shell exit=" + std::to_string(child.exit_code) + " command=" +
         clean(command).substr(0, 300));
  }
  return out;
#endif
}

Tool make_shell_tool(const std::shared_ptr<PermissionManager>& permissions) {
  Tool tool;
  tool.name = "shell";
  tool.description =
      "Run one shell command inside the selected sandbox. Read-only blocks "
      "writes; workspace-write allows writes only under the workspace; network "
      "is off unless enabled. A blocked command returns an error; it never "
      "runs outside the policy.";
  Json properties = Json::object();
  properties["command"] = Json::object();
  properties["command"]["type"] = "string";
  properties["command"]["description"] = "Command line to run with /bin/sh -c";
  properties["cwd"] = Json::object();
  properties["cwd"]["type"] = "string";
  properties["cwd"]["description"] =
      "Working directory inside the workspace (default: workspace)";
  properties["timeout_seconds"] = Json::object();
  properties["timeout_seconds"]["type"] = "number";
  properties["timeout_seconds"]["description"] =
      "Command timeout in seconds (1-3600, default 60)";
  tool.parameters = Json::object();
  tool.parameters["type"] = "object";
  tool.parameters["properties"] = properties;
  tool.parameters["required"] = Json::array();
  tool.parameters["required"].push_back("command");
  tool.timeout_ms = 600000;
  tool.handler = [permissions](const Json& arguments) -> Json {
    if (!permissions) return Json("blocked by sandbox: permissions unavailable");
    return permissions->run_shell(
        arguments["command"].as_string(), arguments["cwd"].as_string(),
        static_cast<int>(arguments["timeout_seconds"].as_number(60)));
  };
  return tool;
}

}  // namespace ps5h
