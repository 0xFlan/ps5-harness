#include "ps5h/core.h"

#include <cctype>
#include <chrono>
#include <cstdio>
#include <future>
#include <memory>
#include <stdexcept>
#include <thread>

namespace ps5h {
namespace {

bool is_name_char(unsigned char c) {
  return std::isalnum(c) != 0 || c == '_' || c == '-';
}

}  // namespace

void ToolRegistry::add(Tool tool) {
  for (auto& existing : tools_) {
    if (existing.name == tool.name) {
      existing = std::move(tool);
      return;
    }
  }
  tools_.push_back(std::move(tool));
}

const Tool* ToolRegistry::find(const std::string& name) const {
  for (const auto& tool : tools_) {
    if (tool.name == name) {
      return &tool;
    }
  }
  return nullptr;
}

Json ToolRegistry::schema_list() const {
  Json list = Json::array();
  for (const auto& tool : tools_) {
    Json schema = Json::object();
    schema["type"] = "function";
    Json function = Json::object();
    function["name"] = tool.name;
    function["description"] = tool.description;
    function["parameters"] = tool.parameters;
    schema["function"] = function;
    list.push_back(schema);
  }
  return list;
}

bool valid_tool_name(const std::string& name) {
  if (name.empty() || name.size() > 64) {
    return false;
  }
  for (unsigned char c : name) {
    if (!is_name_char(c)) {
      return false;
    }
  }
  return true;
}

bool is_mutating_tool(const std::string& name) {
  return name == "fs_write" || name == "fs_edit" || name == "fs_mkdir" ||
         name == "fs_move" || name == "fs_delete" || name == "shell" ||
         name == "http_get" ||
         name == "download" || name == "screen_press" ||
         name == "screen_type" || name == "screen_flow" ||
         name == "peer_ask" || name == "memory" || name == "skill_save" ||
         name == "save_mount" || name == "save_patch" ||
         name == "save_unmount" || name == "checkpoint_create" ||
         name == "checkpoint_rewind" || name == "session_archive" ||
         name == "subagent_resume" || name == "image_generate" ||
         name == "speech_generate";
}

bool is_mcp_tool_name(const std::string& name) {
  return name.size() > 4 && name.compare(0, 4, "mcp_") == 0;
}

bool is_plan_mode_denied(const std::string& name) {
  return is_mutating_tool(name) || is_mcp_tool_name(name);
}

ToolRegistry read_only_tools(const ToolRegistry& registry) {
  ToolRegistry out;
  for (const Tool& tool : registry.tools()) {
    if (is_plan_mode_denied(tool.name)) continue;
    out.add(tool);
  }
  return out;
}

std::string sanitize_tool_name(const std::string& name) {
  std::string out;
  out.reserve(name.size());
  for (unsigned char c : name) {
    out.push_back(is_name_char(c) ? static_cast<char>(std::tolower(c)) : '_');
  }
  while (!out.empty() && out.front() == '_') {
    out.erase(out.begin());
  }
  if (out.size() > 64) {
    out.resize(64);
  }
  return out;
}

std::string url_encode(const std::string& value) {
  std::string out;
  out.reserve(value.size() * 3);
  for (unsigned char c : value) {
    if (std::isalnum(c) != 0 || c == '-' || c == '_' || c == '.' || c == '~') {
      out.push_back(static_cast<char>(c));
    } else {
      char buffer[4];
      std::snprintf(buffer, sizeof buffer, "%%%02X", c);
      out += buffer;
    }
  }
  return out;
}

std::string clip(const std::string& value, std::size_t limit) {
  if (value.size() <= limit) {
    return value;
  }
  return value.substr(0, limit) + "\n[truncated: " + std::to_string(value.size() - limit) +
         " more bytes]";
}

Json run_with_deadline(const ToolHandler& handler, const Json& arguments, int timeout_ms,
                       std::string* error) {
  if (!handler) {
    if (error != nullptr) *error = "tool has no handler";
    return Json();
  }
  if (timeout_ms <= 0) {
    try {
      return handler(arguments);
    } catch (const std::exception& failure) {
      if (error != nullptr) *error = failure.what();
      return Json();
    }
  }

  // Inputs are copied so an abandoned worker never reads caller-owned state.
  //
  // std::async is wrong here: the future it returns blocks in its destructor, so
  // "timing out" would still wait for the handler to finish and a hung plugin
  // would wedge the loop forever. A detached thread plus a shared promise lets
  // the deadline actually return, and the abandoned worker only touches its own
  // copy of the state.
  auto promise = std::make_shared<std::promise<Json>>();
  auto future = promise->get_future();

  try {
    std::thread([promise, handler, arguments]() {
      try {
        Json value = handler(arguments);
        try {
          promise->set_value(std::move(value));
        } catch (...) {
          // Timed out: the future is gone and nobody is listening.
        }
      } catch (...) {
        try {
          promise->set_exception(std::current_exception());
        } catch (...) {
        }
      }
    }).detach();
  } catch (const std::exception& failure) {
    if (error != nullptr) *error = std::string("cannot start tool thread: ") + failure.what();
    return Json();
  }

  if (future.wait_for(std::chrono::milliseconds(timeout_ms)) != std::future_status::ready) {
    if (error != nullptr) {
      *error = "timed out after " + std::to_string(timeout_ms) + " ms";
    }
    return Json();
  }
  try {
    return future.get();
  } catch (const std::exception& failure) {
    if (error != nullptr) *error = failure.what();
    return Json();
  }
}

}  // namespace ps5h
