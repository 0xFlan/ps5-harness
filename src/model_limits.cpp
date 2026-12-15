#include "ps5h/model_limits.h"

namespace ps5h {
namespace {

int resolve_limit(int requested, int model_ceiling, int protocol_ceiling,
                  const char* field_name, std::string* field) {
  if (field != nullptr) field->clear();
  if (requested <= 0) return 0;
  int value = requested;
  if (model_ceiling > 0 && model_ceiling < value) {
    value = model_ceiling;
    if (field != nullptr) *field = field_name;
  }
  if (value > protocol_ceiling) {
    value = protocol_ceiling;
    if (field != nullptr) *field = field_name;
  }
  return value;
}

}  // namespace

int effective_max_output_tokens(int requested, int model_ceiling,
                                std::string* field) {
  return resolve_limit(requested, model_ceiling, kProtocolMaxOutputTokens,
                       "max_output_tokens", field);
}

std::size_t effective_context_chars(std::size_t requested_chars,
                                    int model_context_window,
                                    int model_max_output_tokens,
                                    std::string* field) {
  if (field != nullptr) field->clear();
  if (requested_chars > 0) {
    if (requested_chars > kProtocolContextChars) {
      if (field != nullptr) *field = "context_chars";
      return kProtocolContextChars;
    }
    return requested_chars;
  }
  if (model_context_window <= 0) return 0;
  // Reserve the reply ceiling from the prompt side when the provider publishes
  // one. Without it, the whole window is available for the transcript.
  long long usable = model_context_window;
  const int reply = effective_max_output_tokens(model_max_output_tokens, 0);
  if (reply > 0) usable -= reply;
  if (usable < 1) usable = model_context_window / 2;
  const long long chars = usable * static_cast<long long>(kCharsPerToken);
  if (chars <= 0) return 0;
  if (static_cast<unsigned long long>(chars) >
      static_cast<unsigned long long>(kProtocolContextChars)) {
    if (field != nullptr) *field = "context_chars";
    return kProtocolContextChars;
  }
  return static_cast<std::size_t>(chars);
}

int effective_request_timeout_seconds(int requested, int model_ceiling,
                                      std::string* field) {
  return resolve_limit(requested, model_ceiling,
                       kProtocolRequestTimeoutSeconds,
                       "request_timeout_seconds", field);
}

int effective_max_steps(int requested, int model_ceiling, std::string* field) {
  return resolve_limit(requested, model_ceiling, kProtocolMaxSteps,
                       "max_steps", field);
}

std::size_t effective_tool_output_chars(std::size_t base,
                                        int model_context_window,
                                        int model_max_output_tokens) {
  const std::size_t context =
      effective_context_chars(0, model_context_window, model_max_output_tokens);
  return context > base ? context / 2 : base;
}

bool valid_reasoning_effort(const std::string& value) {
  return value.empty() || value == "none" || value == "minimal" ||
         value == "low" || value == "medium" || value == "high" ||
         value == "xhigh" || value == "max";
}

}  // namespace ps5h
