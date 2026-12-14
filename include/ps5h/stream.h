#pragma once

#include <functional>
#include <map>
#include <string>

#include "ps5h/json.h"

namespace ps5h {

// Accumulates an OpenAI-compatible streamed chat completion. The provider sends
// server-sent events whose data lines contain choices[0].delta objects. Text is
// emitted as it arrives; tool-call fragments are assembled by their index.
//
// A provider that ignores stream=true and returns one JSON object is handled by
// the caller as a normal response. This class only parses SSE.
class StreamAccumulator {
 public:
  using TextFn = std::function<void(const std::string&)>;

  explicit StreamAccumulator(TextFn on_text = TextFn());

  // Feeds bytes from the HTTP body. A line split across chunks is retained until
  // its newline arrives.
  void feed(const std::string& chunk);

  // Processes the final partial line. Returns false when the stream was not SSE,
  // was malformed, or produced no assistant message.
  bool finish(std::string* error);

  bool saw_sse() const { return saw_sse_; }
  bool saw_done() const { return saw_done_; }
  std::string text() const { return text_; }
  Json message() const;
  Json usage() const { return usage_; }
  std::string finish_reason() const { return finish_reason_; }
  std::string model() const { return model_; }

 private:
  struct ToolCall {
    std::string id;
    std::string name;
    std::string arguments;
  };

  void process_line(const std::string& line);
  void process_event(const std::string& data);
  void apply_delta(const Json& delta);
  void apply_tool_calls(const Json& calls);
  void emit_text(const std::string& delta);

  TextFn on_text_;
  std::string line_;
  bool saw_sse_ = false;
  bool saw_done_ = false;
  bool malformed_ = false;
  std::string error_;
  std::string text_;
  std::string finish_reason_;
  std::string model_;
  Json usage_ = Json();
  std::map<int, ToolCall> calls_;
};

}  // namespace ps5h
