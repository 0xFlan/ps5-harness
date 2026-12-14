#include "ps5h/stream.h"

#include <algorithm>
#include <cctype>
#include <string>
#include <utility>

namespace ps5h {
namespace {

int call_index(const Json& value, int fallback) {
  if (!value.is_number()) return fallback;
  const double number = value.as_number(fallback);
  if (number < 0 || number > 1000) return fallback;
  return static_cast<int>(number);
}

void append_content(const Json& content, std::string* out,
                    const std::function<void(const std::string&)>& emit) {
  if (content.is_string()) {
    const std::string text = content.as_string();
    if (!text.empty()) {
      out->append(text);
      emit(text);
    }
    return;
  }
  if (!content.is_array()) return;
  for (const Json& part : content.items()) {
    if (part.is_string()) {
      const std::string text = part.as_string();
      if (!text.empty()) {
        out->append(text);
        emit(text);
      }
      continue;
    }
    if (!part.is_object()) continue;
    if (part["type"].as_string("text") != "text") continue;
    // Some compatible providers use {"type":"text","text":"..."} and others
    // send {"type":"text","content":"..."}; accept both.
    const Json& value = part["text"].is_string() ? part["text"] : part["content"];
    if (!value.is_string() || value.as_string().empty()) continue;
    out->append(value.as_string());
    emit(value.as_string());
  }
}

}  // namespace

StreamAccumulator::StreamAccumulator(TextFn on_text)
    : on_text_(std::move(on_text)) {}

void StreamAccumulator::feed(const std::string& chunk) {
  if (chunk.empty()) return;
  line_.append(chunk);
  std::size_t newline = 0;
  while ((newline = line_.find('\n')) != std::string::npos) {
    std::string line = line_.substr(0, newline);
    line_.erase(0, newline + 1);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    process_line(line);
  }
}

bool StreamAccumulator::finish(std::string* error) {
  if (!line_.empty()) {
    std::string line = std::move(line_);
    line_.clear();
    if (!line.empty() && line.back() == '\r') line.pop_back();
    process_line(line);
  }
  if (!saw_sse_) {
    if (error != nullptr) *error = "response was not an SSE stream";
    return false;
  }
  const bool has_content = !text_.empty();
  const bool has_calls = !calls_.empty();
  const bool has_message = has_content || has_calls;
  if (!has_message) {
    if (error != nullptr) {
      *error = error_.empty() ? "stream contained no assistant content" : error_;
    }
    return false;
  }
  if (error != nullptr) error->clear();
  return true;
}

void StreamAccumulator::process_line(const std::string& line) {
  if (line.empty()) return;
  if (line[0] == ':') return;  // SSE comment / keepalive
  const std::size_t colon = line.find(':');
  if (colon == std::string::npos) return;
  const std::string field = line.substr(0, colon);
  if (field != "data") return;
  std::string data = line.substr(colon + 1);
  while (!data.empty() && (data.front() == ' ' || data.front() == '\t')) {
    data.erase(data.begin());
  }
  if (data.empty()) return;
  saw_sse_ = true;
  if (data == "[DONE]") {
    saw_done_ = true;
    return;
  }
  process_event(data);
}

void StreamAccumulator::process_event(const std::string& data) {
  Json root;
  try {
    root = Json::parse(data);
  } catch (const JsonError& failure) {
    if (error_.empty()) error_ = std::string("invalid SSE data: ") + failure.what();
    malformed_ = true;
    return;
  }
  if (!root.is_object()) return;
  if (root["model"].is_string() && !root["model"].as_string().empty()) {
    model_ = root["model"].as_string();
  }
  if (root["usage"].is_object()) usage_ = root["usage"];
  const Json& choices = root["choices"];
  if (!choices.is_array() || choices.size() == 0) return;
  const Json& choice = choices[0];
  if (!choice.is_object()) return;
  if (choice["finish_reason"].is_string()) {
    finish_reason_ = choice["finish_reason"].as_string();
  }
  if (choice["delta"].is_object()) apply_delta(choice["delta"]);
  // A few compatible gateways send a complete message in an SSE frame instead
  // of deltas. Accept it without emitting the same text twice.
  if (choice["message"].is_object()) {
    const Json& message = choice["message"];
    std::string before = text_;
    std::string full;
    auto emitter = [this](const std::string& part) { emit_text(part); };
    append_content(message["content"], &full, emitter);
    if (text_ == before) text_ = full;
    if (message["tool_calls"].is_array()) apply_tool_calls(message["tool_calls"]);
  }
}

void StreamAccumulator::apply_delta(const Json& delta) {
  if (delta["content"].is_string() || delta["content"].is_array()) {
    auto emitter = [this](const std::string& part) { emit_text(part); };
    append_content(delta["content"], &text_, emitter);
  }
  if (delta["tool_calls"].is_array()) apply_tool_calls(delta["tool_calls"]);
  if (delta["function_call"].is_object()) {
    Json calls = Json::array();
    Json call = delta["function_call"];
    call["index"] = 0;
    calls.push_back(call);
    apply_tool_calls(calls);
  }
}

void StreamAccumulator::apply_tool_calls(const Json& calls) {
  if (!calls.is_array()) return;
  for (std::size_t position = 0; position < calls.size(); ++position) {
    const Json& item = calls[position];
    if (!item.is_object()) continue;
    const int index = call_index(item["index"], static_cast<int>(position));
    ToolCall& target = calls_[index];
    if (item["id"].is_string() && !item["id"].as_string().empty()) {
      target.id = item["id"].as_string();
    }
    const Json& function = item["function"];
    if (function.is_object()) {
      if (function["name"].is_string() && !function["name"].as_string().empty()) {
        target.name = function["name"].as_string();
      }
      if (function["arguments"].is_string()) {
        target.arguments.append(function["arguments"].as_string());
      } else if (function["arguments"].is_object()) {
        target.arguments.append(function["arguments"].dump());
      }
    }
  }
}

void StreamAccumulator::emit_text(const std::string& delta) {
  if (delta.empty()) return;
  // Text is appended by the caller of this function. Keep this callback small
  // and let the agent apply secret redaction before it reaches a surface.
  if (on_text_) on_text_(delta);
}

Json StreamAccumulator::message() const {
  Json message = Json::object();
  message["role"] = "assistant";
  if (!calls_.empty()) {
    Json tools = Json::array();
    for (const auto& entry : calls_) {
      const ToolCall& call = entry.second;
      if (call.name.empty()) continue;
      Json item = Json::object();
      item["id"] = call.id.empty() ? "call_" + std::to_string(entry.first)
                                   : call.id;
      item["type"] = "function";
      item["function"]["name"] = call.name;
      item["function"]["arguments"] =
          call.arguments.empty() ? std::string("{}") : call.arguments;
      tools.push_back(item);
    }
    if (tools.size() > 0) {
      message["tool_calls"] = tools;
      message["content"] = text_.empty() ? Json() : Json(text_);
      return message;
    }
  }
  message["content"] = text_;
  return message;
}

}  // namespace ps5h
