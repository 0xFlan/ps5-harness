#pragma once

#include <string>
#include <vector>

#include "ps5h/json.h"

namespace ps5h {

// The provider fields both native windows show and change. GET /api/model is
// the source of truth; the /api/state provider object is only a fallback for
// an older backend that has no current object.
struct DesktopModelState {
  bool found = false;
  std::string model;
  std::string base_url;
  std::string api_key_env;
  std::string api_key_file;
  std::string compute_peer;
  int max_tokens = 0;
  // Published model ceilings. Zero means unknown; the pickers then keep the
  // provider default instead of inventing a smaller one.
  int max_output_tokens = 0;
  int context_window = 0;
  int request_timeout_seconds = 0;
  std::string reasoning_effort;
  bool local = false;
};

DesktopModelState desktop_model_state(const Json& model, const Json& state);

// One row in a native model picker. The first row is always the current
// endpoint, then every non-local preset model that is not already selected.
struct DesktopModelChoice {
  std::string label;  // "Current · model" or "Provider · model"
  std::string model;
  std::string base_url;
  std::string api_key_env;
  bool current = false;
};

std::vector<DesktopModelChoice> desktop_model_choices(const Json& model,
                                                      const Json& state);

// Changes only when the picker contents change, so a poll does not close an
// open list or reset the selection.
std::string desktop_model_choice_key(
    const std::vector<DesktopModelChoice>& choices);

// POST /api/model body for one picker row. Endpoint fields are sent only when
// the row moves to a different base URL, so a model change on the same
// endpoint keeps the current key source.
Json desktop_model_choice_body(const DesktopModelChoice& choice,
                               const DesktopModelState& current);

// The five quick reply-budget rows. They stay at indices 0-4 so a picker that
// has not been rebuilt keeps its meaning.
constexpr int kDesktopEffortCount = 5;
extern const int kDesktopEffortTokens[kDesktopEffortCount];
extern const char* const kDesktopEffortLabels[kDesktopEffortCount];

// One reply-budget row for the selected model.
struct DesktopEffortChoice {
  std::string label;
  int max_tokens = 0;
};

// Every row the picker shows for one model. When the model advertises a reply
// ceiling above the top quick row, a "Model max" row follows it. When the
// current value matches no row, a "Current" row follows, so a poll never shows
// a smaller budget than the backend holds and the next pick is never a
// downgrade.
std::vector<DesktopEffortChoice> desktop_effort_choices(
    const DesktopModelState& state);
// Row matching state.max_tokens, or 0 (provider default).
int desktop_effort_index(const DesktopModelState& state);
std::string desktop_effort_label(const DesktopModelState& state, int index);
// Body for one reply-budget row. ok is false for an index out of range.
Json desktop_effort_body(const DesktopModelState& state, int index,
                         bool* ok = nullptr);

// Every effort value current providers accept, plus the provider default.
constexpr int kDesktopReasoningCount = 8;
extern const char* const kDesktopReasoningValues[kDesktopReasoningCount];
extern const char* const kDesktopReasoningLabels[kDesktopReasoningCount];

int desktop_reasoning_index(const std::string& value);
// Label for a stored value, including a provider-specific one not in the list.
std::string desktop_reasoning_label(const std::string& value);
// Body for one reasoning row. An empty value asks for the provider default.
Json desktop_reasoning_body(int index, bool* ok = nullptr);

// "gpt-5.1 · 4,096 tokens · reasoning high" for a status line.
std::string desktop_model_summary(const DesktopModelState& state);

// Picker rows shared by the native windows. Tools lists every configured peer;
// Compute lists "auto" whenever any peer link exists, then every peer that
// shares compute. A disabled Auto row stays visible when all peers are offline.
std::vector<std::string> desktop_peer_names(const Json& peers);
std::vector<std::string> desktop_compute_peer_names(const Json& peers);
bool desktop_compute_peer_ready(const Json& peers);

}  // namespace ps5h
