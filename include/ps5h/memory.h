#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "ps5h/core.h"

namespace ps5h {

// Persistent memory for the agent: MEMORY.md (agent notes) and USER.md (what
// the agent knows about the user). The files live in one directory so a note
// survives a new session and a new process. The tool never takes a path, so it
// cannot be used to read or write anywhere else.

// Default location: the first write root plus "/.ps5h/memory". A configured
// directory wins. Returns an empty string when neither is available.
std::string memory_directory(const std::string& configured,
                             const std::vector<std::string>& write_roots);

// Loads both files. Missing files are empty, not an error. Reads are capped so
// a large file cannot grow the prompt without a bound.
bool load_memory(const std::string& directory, std::string* memory,
                 std::string* user, std::string* error);

// A prompt block for the loaded memory. Empty memory returns an empty string.
std::string memory_prompt(const std::string& memory, const std::string& user);

// Builds the "memory" tool. Actions: read, append and replace. Target: memory
// (default) or user. Writes are capped and refuse a symbolic link.
Tool make_memory_tool(std::string directory, std::size_t max_file_bytes = 16384);

}  // namespace ps5h
