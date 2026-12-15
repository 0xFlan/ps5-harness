#pragma once

#include <cstddef>
#include <string>

namespace ps5h {

// Wire ceilings, not model policy. Each value is the largest number the
// request field can carry. A model's own published limit is the only lower
// ceiling, and zero metadata means "unknown", which leaves the provider
// default in place instead of inventing a smaller one.
constexpr int kProtocolMaxOutputTokens = 2147483647;
constexpr int kProtocolContextWindow = 2147483647;
constexpr int kProtocolRequestTimeoutSeconds = 2147483647;
constexpr int kProtocolMaxSteps = 1000000;
constexpr std::size_t kProtocolContextChars = 2147483647;
// Used only when neither the user nor the model metadata names a transcript
// budget. It is a fallback, never a cap on a known larger model window.
constexpr int kDefaultContextChars = 120000;
constexpr int kCharsPerToken = 4;

// The reply limit sent to the provider. Zero means unset. `field` receives the
// name of the limited value when model metadata or the wire ceiling lowers the
// request; it stays empty when the request passes through unchanged.
int effective_max_output_tokens(int requested, int model_ceiling,
                                std::string* field = nullptr);

// Transcript budget in characters. Zero means "no explicit user budget": the
// model window then wins. A positive requested value is the user's explicit
// choice and is honored up to the wire ceiling.
std::size_t effective_context_chars(std::size_t requested_chars,
                                    int model_context_window,
                                    int model_max_output_tokens,
                                    std::string* field = nullptr);

// Total request timeout in seconds. Zero means no fixed total: the transport
// keeps a stall detector so a dead socket still ends.
int effective_request_timeout_seconds(int requested, int model_ceiling,
                                      std::string* field = nullptr);

// Tool-call steps in one turn. Zero keeps the caller's own default.
int effective_max_steps(int requested, int model_ceiling,
                        std::string* field = nullptr);

// Characters of one tool result sent back to the model. `base` is the measured
// budget floor; a larger model window raises it, because a tool result is
// prompt material like any other.
std::size_t effective_tool_output_chars(std::size_t base,
                                        int model_context_window,
                                        int model_max_output_tokens);

// True for every effort value current OpenAI-compatible providers accept. The
// harness forwards the exact string and never lowers the effort.
bool valid_reasoning_effort(const std::string& value);

}  // namespace ps5h
