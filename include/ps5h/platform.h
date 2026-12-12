#pragma once

// Small POSIX-to-Windows layer for the host harness. This header is force
// included on Windows builds, so every translation unit sees the same socket
// type, path helpers and file shims. On macOS, Linux and the PS5 only the
// portable replace helper is visible; the native code paths stay as they were.

#include <string>

// Replace a file atomically. POSIX rename() replaces an existing destination;
// Windows MoveFileEx needs MOVEFILE_REPLACE_EXISTING to do the same.
bool ps5h_replace_file(const char* source, const char* destination);

// Open the desktop workspace URL in a browser app window when a Chromium-based
// browser is available, otherwise in the default browser. Returns false when
// no launcher could be started. The caller supplies the token-bearing loopback
// URL and must not log it.
bool open_desktop_url(const std::string& url);

#ifndef O_BINARY
#define O_BINARY 0
#endif

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <cstdlib>
#include <cstring>
#include <cerrno>
#include <ctime>

#include <direct.h>
#include <fcntl.h>
#include <io.h>
#include <process.h>
#include <sys/stat.h>
#include <sys/types.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif
#ifndef SHUT_RDWR
#define SHUT_RDWR SD_BOTH
#endif
#ifndef S_ISLNK
#define S_ISLNK(mode) 0
#endif
#ifndef S_ISREG
#define S_ISREG(mode) (((mode) & S_IFMT) == S_IFREG)
#endif
#ifndef S_ISDIR
#define S_ISDIR(mode) (((mode) & S_IFMT) == S_IFDIR)
#endif
#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif
#ifndef SIGPIPE
#define SIGPIPE 13
#endif

#ifndef _SSIZE_T_DEFINED
typedef SSIZE_T ssize_t;
#define _SSIZE_T_DEFINED
#endif

struct ps5h_statvfs {
  unsigned long long f_bsize;
  unsigned long long f_frsize;
  unsigned long long f_blocks;
  unsigned long long f_bfree;
  unsigned long long f_bavail;
};

using rlim_t = unsigned long long;
struct rlimit {
  rlim_t rlim_cur;
  rlim_t rlim_max;
};
#ifndef RLIM_INFINITY
#define RLIM_INFINITY 0ULL
#endif
#ifndef RLIMIT_NOFILE
#define RLIMIT_NOFILE 1
#endif
#ifndef RLIMIT_AS
#define RLIMIT_AS 2
#endif
#ifndef RLIMIT_DATA
#define RLIMIT_DATA 3
#endif
#ifndef RLIMIT_FSIZE
#define RLIMIT_FSIZE 4
#endif

// File helpers. MinGW has mkdir(const char*) and chmod(path, mode), but the
// host code calls the two-argument POSIX mkdir. The macro is safe here: every
// call site passes a mode.
char* ps5h_mkdtemp(char* pattern);
int ps5h_mkstemp(char* pattern);
int ps5h_setenv(const char* name, const char* value, int overwrite);
int ps5h_unsetenv(const char* name);
char* ps5h_realpath(const char* path, char* resolved);
int ps5h_statvfs(const char* path, struct statvfs* out);
int ps5h_getrlimit(int resource, struct rlimit* out);
int ps5h_setrlimit(int resource, const struct rlimit* value);

char* realpath(const char* path, char* resolved);
int statvfs(const char* path, struct statvfs* out);
int getrlimit(int resource, struct rlimit* out);
int setrlimit(int resource, const struct rlimit* value);
int readlink(const char* path, char* buffer, std::size_t size);
int symlink(const char* target, const char* link_path);
int fchmod(int fd, int mode);

#define mkdtemp ps5h_mkdtemp
#define mkstemp ps5h_mkstemp
#define setenv ps5h_setenv
#define unsetenv ps5h_unsetenv
#define realpath ps5h_realpath
#define statvfs ps5h_statvfs
#define getrlimit ps5h_getrlimit
#define setrlimit ps5h_setrlimit
#define lstat stat
#ifndef mkdir
#define mkdir(path, mode) _mkdir(path)
#endif

#endif  // _WIN32
