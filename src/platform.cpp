#include "ps5h/platform.h"

#include <cstdio>

bool ps5h_replace_file(const char* source, const char* destination) {
#if defined(_WIN32)
  return MoveFileExA(source, destination,
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
  return ::rename(source, destination) == 0;
#endif
}

#if defined(_WIN32)

#include <cctype>
#include <string>
#include <vector>

namespace {

bool ensure_temp_root() {
  if (_mkdir("C:\\ps5h") == 0) return true;
  return errno == EEXIST;
}

std::string unique_suffix() {
  static unsigned counter = 0;
  const unsigned long long ticks = static_cast<unsigned long long>(GetTickCount64());
  const unsigned value = ++counter;
  char suffix[32] = {};
  std::snprintf(suffix, sizeof suffix, "%06llx%03x",
                ticks & 0xffffffULL, value & 0xfffU);
  return suffix;
}

bool write_short_path(char* pattern, const std::string& path) {
  if (pattern == nullptr || path.size() + 1 > std::strlen(pattern) + 1) {
    return false;
  }
  // The caller's buffer is only as large as its template. Never write past it:
  // every test template is at least 22 bytes, and C:/ps5h/xxxxxx is 15.
  std::memcpy(pattern, path.c_str(), path.size() + 1);
  return true;
}

}  // namespace

char* ps5h_mkdtemp(char* pattern) {
  if (pattern == nullptr || !ensure_temp_root()) return nullptr;
  for (int attempt = 0; attempt < 100; ++attempt) {
    const std::string path = "C:/ps5h/t" + unique_suffix();
    if (_mkdir(path.c_str()) == 0) {
      if (!write_short_path(pattern, path)) {
        _rmdir(path.c_str());
        return nullptr;
      }
      return pattern;
    }
    if (errno != EEXIST) return nullptr;
  }
  return nullptr;
}

int ps5h_mkstemp(char* pattern) {
  if (pattern == nullptr || !ensure_temp_root()) return -1;
  for (int attempt = 0; attempt < 100; ++attempt) {
    const std::string path = "C:/ps5h/f" + unique_suffix();
    const int fd = _open(path.c_str(),
                         _O_CREAT | _O_EXCL | _O_RDWR | _O_BINARY,
                         _S_IREAD | _S_IWRITE);
    if (fd >= 0) {
      if (!write_short_path(pattern, path)) {
        _close(fd);
        _unlink(path.c_str());
        return -1;
      }
      return fd;
    }
    if (errno != EEXIST) return -1;
  }
  return -1;
}

int ps5h_setenv(const char* name, const char* value, int overwrite) {
  if (name == nullptr || name[0] == '\0' || std::strchr(name, '=') != nullptr) {
    errno = EINVAL;
    return -1;
  }
  if (!overwrite && std::getenv(name) != nullptr) return 0;
  return _putenv_s(name, value == nullptr ? "" : value);
}

int ps5h_unsetenv(const char* name) {
  if (name == nullptr || name[0] == '\0' || std::strchr(name, '=') != nullptr) {
    errno = EINVAL;
    return -1;
  }
  return _putenv_s(name, "");
}

char* ps5h_realpath(const char* path, char* resolved) {
  if (path == nullptr || resolved == nullptr || path[0] == '\0') {
    errno = EINVAL;
    return nullptr;
  }

  // Resolve components with POSIX semantics. Windows collapses "sub/.."
  // while it opens a path, even when "sub" does not exist, which would let a
  // traversal through canonical_path. Walk the components instead and require
  // each directory removed by ".." to exist.
  std::string input(path);
  for (char& c : input) {
    if (c == '\\') c = '/';
  }
  std::string root;
  std::size_t pos = 0;
  if (input.size() >= 3 && std::isalpha(static_cast<unsigned char>(input[0])) &&
      input[1] == ':' && input[2] == '/') {
    root = input.substr(0, 3);
    pos = 3;
  } else if (input.rfind("//", 0) == 0) {
    const std::size_t server = input.find('/', 2);
    if (server == std::string::npos) {
      errno = ENOENT;
      return nullptr;
    }
    const std::size_t share = input.find('/', server + 1);
    root = input.substr(0, share == std::string::npos ? input.size() : share);
    pos = root.size();
  } else {
    errno = ENOENT;
    return nullptr;
  }

  std::vector<std::string> parts;
  while (pos < input.size()) {
    const std::size_t slash = input.find('/', pos);
    const std::string part =
        input.substr(pos, slash == std::string::npos ? std::string::npos
                                                     : slash - pos);
    pos = slash == std::string::npos ? input.size() : slash + 1;
    if (part.empty() || part == ".") {
      continue;
    }
    if (part == "..") {
      if (parts.empty()) {
        continue;
      }
      std::string check = root;
      for (const auto& component : parts) {
        if (check.back() != '/') check.push_back('/');
        check += component;
      }
      const DWORD attributes = GetFileAttributesA(check.c_str());
      if (attributes == INVALID_FILE_ATTRIBUTES ||
          (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        errno = ENOENT;
        return nullptr;
      }
      parts.pop_back();
      continue;
    }
    parts.push_back(part);
  }

  std::string full = root;
  for (const auto& component : parts) {
    if (full.back() != '/') full.push_back('/');
    full += component;
  }
  if (GetFileAttributesA(full.c_str()) == INVALID_FILE_ATTRIBUTES) {
    errno = ENOENT;
    return nullptr;
  }

  // Prefer the final path: it resolves symlinks and returns the on-disk case.
  HANDLE handle = CreateFileA(full.c_str(), 0,
                              FILE_SHARE_READ | FILE_SHARE_WRITE |
                                  FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING,
                              FILE_FLAG_BACKUP_SEMANTICS, nullptr);
  std::string output = full;
  if (handle != INVALID_HANDLE_VALUE) {
    char final_path[PATH_MAX] = {};
    const DWORD length = GetFinalPathNameByHandleA(
        handle, final_path, static_cast<DWORD>(sizeof final_path), 0);
    CloseHandle(handle);
    if (length > 0 && length < sizeof final_path) {
      output = final_path;
      if (output.rfind("\\\\?\\UNC\\", 0) == 0) {
        output = "//" + output.substr(8);
      } else if (output.rfind("\\\\?\\", 0) == 0) {
        output = output.substr(4);
      }
    }
  }
  for (char& c : output) {
    if (c == '\\') c = '/';
  }
  if (output.size() + 1 > PATH_MAX) {
    errno = ENAMETOOLONG;
    return nullptr;
  }
  std::memcpy(resolved, output.c_str(), output.size() + 1);
  return resolved;
}

int ps5h_statvfs(const char* path, struct statvfs* out) {
  if (path == nullptr || out == nullptr) {
    errno = EINVAL;
    return -1;
  }
  std::string target = path[0] == '\0' ? "." : path;
  if (target == "/") {
    char drive[4] = "C:/";
    char cwd[PATH_MAX] = {};
    if (GetCurrentDirectoryA(PATH_MAX, cwd) != 0 && cwd[1] == ':') {
      drive[0] = cwd[0];
    }
    target = drive;
  }
  ULARGE_INTEGER free_bytes{};
  ULARGE_INTEGER total_bytes{};
  ULARGE_INTEGER total_free{};
  if (!GetDiskFreeSpaceExA(target.c_str(), &free_bytes, &total_bytes,
                           &total_free)) {
    errno = ENOENT;
    return -1;
  }
  std::memset(out, 0, sizeof *out);
  out->f_bsize = 1;
  out->f_frsize = 1;
  out->f_blocks = static_cast<unsigned long long>(total_bytes.QuadPart);
  out->f_bfree = static_cast<unsigned long long>(total_free.QuadPart);
  out->f_bavail = static_cast<unsigned long long>(free_bytes.QuadPart);
  return 0;
}

int ps5h_getrlimit(int resource, struct rlimit* out) {
  if (out == nullptr) {
    errno = EINVAL;
    return -1;
  }
  out->rlim_cur = 0;
  out->rlim_max = 0;
  if (resource == RLIMIT_NOFILE) {
    const int limit = _getmaxstdio();
    if (limit > 0) {
      out->rlim_cur = static_cast<rlim_t>(limit);
      out->rlim_max = out->rlim_cur;
    }
  }
  return 0;
}

int ps5h_setrlimit(int, const struct rlimit*) {
  return 0;
}

int readlink(const char*, char*, std::size_t) {
  errno = EINVAL;
  return -1;
}

int symlink(const char*, const char*) {
  errno = EPERM;
  return -1;
}

int fchmod(int, int) {
  return 0;
}

#endif  // _WIN32
