#include "ps5h/paths.h"

#include <cctype>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <unistd.h>

namespace ps5h {
namespace {

bool absolute_path(const std::string& path) {
#if defined(_WIN32)
  // Drive-absolute (C:/x) or UNC (//server/share). A bare /x is drive-relative
  // on Windows, so it is not accepted as a root.
  if (path.size() >= 3 && std::isalpha(static_cast<unsigned char>(path[0])) &&
      path[1] == ':' && (path[2] == '/' || path[2] == '\\')) {
    return true;
  }
  return path.size() >= 2 && path[0] == '/' && path[1] == '/';
#else
  return !path.empty() && path.front() == '/';
#endif
}

std::string normalise_separators(std::string path) {
#if defined(_WIN32)
  for (char& c : path) {
    if (c == '\\') c = '/';
  }
#endif
  return path;
}

bool is_root(const std::string& path) {
  if (path == "/") return true;
  return path.size() == 3 && path[1] == ':' && path[2] == '/';
}

std::string trim_trailing_slashes(std::string path) {
  while (path.size() > 1 && path.back() == '/') {
    if (path.size() == 3 && path[1] == ':') break;
    path.pop_back();
  }
  return path;
}

bool under_root(const std::string& canonical, const std::string& root) {
  if (canonical == root) return true;
  if (root.size() == 3 && root[1] == ':') {
    return canonical.rfind(root, 0) == 0;
  }
  return canonical.size() > root.size() &&
         canonical.compare(0, root.size(), root) == 0 &&
         canonical[root.size()] == '/';
}

}  // namespace

std::string canonical_path(const std::string& raw_path) {
  const std::string path = normalise_separators(raw_path);
  if (!absolute_path(path)) {
    return std::string();
  }

  // Reject traversal before resolving. Windows collapses "sub/.." while it
  // opens a path, even when "sub" does not exist, so realpath alone would
  // accept a component that POSIX rejects.
  for (std::size_t start = 0; start <= path.size();) {
    const std::size_t slash = path.find('/', start);
    const std::string part =
        path.substr(start, slash == std::string::npos ? std::string::npos
                                                      : slash - start);
    if (part == "..") {
      return std::string();
    }
    if (slash == std::string::npos) {
      break;
    }
    start = slash + 1;
  }

  char resolved[PATH_MAX];
  if (::realpath(path.c_str(), resolved) != nullptr) {
    return std::string(resolved);
  }

  // Target does not exist yet: canonicalise the nearest existing ancestor and
  // re-append the remaining components, rejecting traversal.
  std::string current = path;
  std::vector<std::string> tail;
  while (true) {
    if (current.empty() || is_root(current)) {
      break;
    }
    std::size_t slash = current.find_last_of('/');
    if (slash == std::string::npos) {
      return std::string();
    }
    std::string base = current.substr(slash + 1);
    if (base.empty() || base == "." || base == "..") {
      return std::string();
    }
    tail.push_back(base);
    if (slash == 0) {
      current = "/";
    } else if (slash == 2 && current[1] == ':') {
      current = current.substr(0, 3);
    } else {
      current = current.substr(0, slash);
    }

    if (::realpath(current.c_str(), resolved) != nullptr) {
      std::string out = resolved;
      for (auto it = tail.rbegin(); it != tail.rend(); ++it) {
        if (out.empty() || out.back() != '/') {
          out.push_back('/');
        }
        out += *it;
      }
      return out;
    }
  }
  return std::string();
}

PathGuard PathGuard::from_roots(const std::vector<std::string>& roots,
                                std::string* error) {
  PathGuard guard;
  for (const auto& root : roots) {
    if (root.empty()) {
      continue;
    }
    std::string canonical = canonical_path(root);
    if (canonical.empty()) {
      if (error != nullptr) {
        *error = "allowed root does not exist or is not absolute: " + root;
      }
      return PathGuard{};
    }
    guard.roots_.push_back(trim_trailing_slashes(canonical));
  }
  if (guard.roots_.empty() && error != nullptr) {
    *error = "no usable allowed roots";
  }
  return guard;
}

bool PathGuard::allows(const std::string& target) const {
  if (roots_.empty()) {
    return false;
  }
  std::string canonical = canonical_path(target);
  if (canonical.empty()) {
    return false;
  }
  for (const auto& root : roots_) {
    if (under_root(canonical, root)) {
      return true;
    }
  }
  return false;
}

bool looks_secret(const std::string& canonical_path) {
  static const char* kDenied[] = {"config.json",  "state.db", ".env",
                                  "logs",         "secrets",  "token",
                                  "credential",   "credentials", ".ssh",
                                  "auth.json",    "id_rsa",   "id_ed25519",
                                  "ps5-harness"};
  std::string lower;
  lower.reserve(canonical_path.size());
  for (unsigned char c : canonical_path) {
    lower.push_back(static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c));
  }
  if (lower.find(".key") != std::string::npos || lower.find(".pem") != std::string::npos) {
    return true;
  }
  // "ps5-harness" is also the repository directory name. Match the file name,
  // not a parent directory, so a checkout under .../ps5-harness still reads.
  const std::size_t slash = lower.find_last_of('/');
  const std::string base = slash == std::string::npos ? lower : lower.substr(slash + 1);
  if (base.rfind("ps5-harness", 0) == 0) {
    return true;
  }
  for (const char* needle : kDenied) {
    if (std::strcmp(needle, "ps5-harness") == 0) continue;
    if (lower.find(needle) != std::string::npos) {
      return true;
    }
  }
  return false;
}

}  // namespace ps5h
