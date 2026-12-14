#pragma once

#include <condition_variable>
#include <cstddef>
#include <cstdio>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "ps5h/core.h"

namespace ps5h {

// One MCP server from the config. Only the stdio transport is supported: the
// harness starts the command, then speaks newline-delimited JSON-RPC on its
// stdin and stdout. Server stderr goes to the harness log, never to the
// protocol stream.
struct McpServerConfig {
  std::string name;
  std::string command;
  std::vector<std::string> args;
  std::map<std::string, std::string> env;
  // Empty allowed_tools means every discovered tool is available. A name in
  // denied_tools always wins, so a narrow allow list cannot re-enable it.
  std::vector<std::string> allowed_tools;
  std::vector<std::string> denied_tools;
  int startup_timeout_ms = 10000;
  int call_timeout_ms = 30000;
};

struct McpTool {
  std::string name;
  std::string description;
  Json input_schema = Json::object();
};

// Parses the "mcp_servers" array. An empty array is valid and means no MCP
// servers. Any invalid entry rejects the whole list with a clear message.
bool mcp_configs_from_json(const Json& value, std::vector<McpServerConfig>* out,
                           std::string* error);

class McpClient {
 public:
  explicit McpClient(McpServerConfig config);
  ~McpClient();
  McpClient(const McpClient&) = delete;
  McpClient& operator=(const McpClient&) = delete;

  // Starts the child, performs the handshake and loads tools/list. On failure
  // the child is stopped and the error names the failing step.
  bool start(std::string* error);
  void stop();

  const std::string& name() const { return config_.name; }
  const std::vector<McpTool>& tools() const { return tools_; }
  int call_timeout_ms() const { return config_.call_timeout_ms; }

  // Sends tools/call. A protocol failure returns an error; a tool result with
  // isError is returned as a normal tool result (see register_mcp_tools).
  Json call_tool(const std::string& tool, const Json& arguments,
                 std::string* error);

 private:
  bool spawn(std::string* error);
  void stop_process();
  bool request(const std::string& method, const Json& params, int timeout_ms,
               Json* result, std::string* error);
  bool notify(const std::string& method, const Json& params);
  bool write_message(const Json& message, std::string* error);
  void reader_loop();

  McpServerConfig config_;
  std::vector<McpTool> tools_;
  int read_fd_ = -1;
  int write_fd_ = -1;
  FILE* reader_stream_ = nullptr;
  std::thread reader_;
  std::mutex inbox_mutex_;
  std::condition_variable inbox_cv_;
  std::deque<Json> inbox_;
  bool closed_ = false;
  bool started_ = false;
  std::mutex call_mutex_;
  std::mutex write_mutex_;
  long long next_id_ = 1;
#if defined(_WIN32)
  void* process_handle_ = nullptr;
#endif
  long long pid_ = 0;
};

// Starts each configured server only in full mode. In plan mode no child
// process is created at all, so a configured server cannot act while the agent
// is planning. A failed server is logged and skipped. Returns the number of
// servers that started.
std::size_t start_mcp_servers(const std::vector<McpServerConfig>& configs,
                              bool plan_mode,
                              std::vector<std::shared_ptr<McpClient>>* clients,
                              const LogFn& log);

// Adds one namespaced tool per discovered MCP tool, in the form
// mcp_<server>_<tool>. Later duplicates get a numeric suffix.
std::size_t register_mcp_tools(
    ToolRegistry& registry,
    const std::vector<std::shared_ptr<McpClient>>& clients, const LogFn& log);

}  // namespace ps5h
