// Small stdio MCP server for tests. It speaks newline-delimited JSON-RPC 2.0
// on stdin/stdout and writes a banner on stderr, so a test also proves that
// server stderr cannot corrupt the protocol stream.
//
// Modes:
//   (none)      serve initialize, tools/list and tools/call
//   --die       exit at once
//   --hang      read requests but never answer
//   --sampling  send sampling/createMessage after initialize and require a
//               matching response before the next request is answered

#include <chrono>
#include <cstdio>
#include <iostream>
#include <string>
#include <thread>

#include "ps5h/json.h"

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#endif

using namespace ps5h;

namespace {

const char* kSchema =
    "{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\","
    "\"description\":\"text to echo\"}},\"required\":[\"text\"]}";

Json text_result(const std::string& text, bool is_error) {
  Json result = Json::object();
  Json content = Json::array();
  Json item = Json::object();
  item["type"] = "text";
  item["text"] = text;
  content.push_back(item);
  result["content"] = content;
  result["isError"] = is_error;
  return result;
}

Json tools() {
  Json list = Json::array();
  {
    Json tool = Json::object();
    tool["name"] = "echo";
    tool["description"] = "Echo text back.";
    tool["inputSchema"] = Json::parse(kSchema);
    list.push_back(tool);
  }
  {
    Json tool = Json::object();
    tool["name"] = "fail";
    tool["description"] = "Always returns a tool error.";
    tool["inputSchema"] = Json::parse("{\"type\":\"object\",\"properties\":{}}");
    list.push_back(tool);
  }
  {
    Json tool = Json::object();
    tool["name"] = "slow";
    tool["description"] = "Waits two seconds before it answers.";
    tool["inputSchema"] = Json::parse(kSchema);
    list.push_back(tool);
  }
  return list;
}

}  // namespace

int main(int argc, char** argv) {
  bool die = false;
  bool hang = false;
  bool die_after_init = false;
  bool sampling = false;
  std::string marker;
  std::string sampling_marker;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--die") die = true;
    if (arg == "--hang") hang = true;
    if (arg == "--die-after-init") die_after_init = true;
    if (arg == "--sampling") sampling = true;
    if (arg == "--marker" && i + 1 < argc) marker = argv[++i];
    if (arg == "--sampling-marker" && i + 1 < argc) {
      sampling_marker = argv[++i];
    }
  }
  if (!marker.empty()) {
    FILE* file = std::fopen(marker.c_str(), "wb");
    if (file != nullptr) {
      std::fputs("started\n", file);
      std::fclose(file);
    }
  }
  if (die) return 0;
#if defined(_WIN32)
  _setmode(_fileno(stdin), _O_BINARY);
  _setmode(_fileno(stdout), _O_BINARY);
#endif
  std::fprintf(stderr, "mcp fixture: stderr banner, not protocol data\n");
  std::ios::sync_with_stdio(false);

  std::string line;
  while (std::getline(std::cin, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty()) continue;
    Json request;
    try {
      request = Json::parse(line);
    } catch (const JsonError&) {
      continue;
    }
    const std::string method = request["method"].as_string();
    const bool has_id = request["id"].is_number();
    if (!sampling_marker.empty() && has_id &&
        static_cast<long long>(request["id"].as_number()) == 9001) {
      FILE* file = std::fopen(sampling_marker.c_str(), "wb");
      if (file != nullptr) {
        std::fputs(request.dump().c_str(), file);
        std::fclose(file);
      }
      continue;
    }
    if (method.empty() || !has_id) continue;  // notification
    if (hang) continue;

    Json response = Json::object();
    response["jsonrpc"] = "2.0";
    response["id"] = request["id"];

    if (method == "initialize") {
      Json result = Json::object();
      result["protocolVersion"] = "2024-11-05";
      result["capabilities"]["tools"] = Json::object();
      result["serverInfo"]["name"] = "ps5h-fixture";
      result["serverInfo"]["version"] = "1.0.0";
      response["result"] = result;
    } else if (method == "tools/list") {
      Json result = Json::object();
      result["tools"] = tools();
      response["result"] = result;
    } else if (method == "tools/call") {
      const std::string name = request["params"]["name"].as_string();
      const Json arguments = request["params"]["arguments"];
      if (name == "echo") {
        response["result"] =
            text_result("echo: " + arguments["text"].as_string(), false);
      } else if (name == "fail") {
        response["result"] = text_result("fixture tool error", true);
      } else if (name == "slow") {
        std::this_thread::sleep_for(std::chrono::seconds(2));
        response["result"] =
            text_result("slow: " + arguments["text"].as_string(), false);
      } else {
        response["result"] = text_result("unknown tool: " + name, true);
      }
    } else {
      response["error"]["code"] = -32601;
      response["error"]["message"] = "method not found: " + method;
    }
    std::printf("%s\n", response.dump().c_str());
    std::fflush(stdout);
    if (sampling && method == "initialize") {
      // The server-initiated request is deliberately sent before tools/list.
      // The client must answer it on the same stdio stream.
      Json request = Json::object();
      request["jsonrpc"] = "2.0";
      request["id"] = 9001;
      request["method"] = "sampling/createMessage";
      request["params"]["messages"] = Json::array();
      Json prompt = Json::object();
      prompt["role"] = "user";
      prompt["content"]["type"] = "text";
      prompt["content"]["text"] = "fixture sampling prompt";
      request["params"]["messages"].push_back(prompt);
      request["params"]["maxTokens"] = 32;
      std::printf("%s\n", request.dump().c_str());
      std::fflush(stdout);
    }
    if (die_after_init && method == "tools/list") return 0;
  }
  return 0;
}
