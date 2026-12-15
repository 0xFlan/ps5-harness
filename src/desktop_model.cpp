#include "ps5h/desktop_model.h"

#include <algorithm>
#include <utility>

namespace ps5h {

const int kDesktopEffortTokens[kDesktopEffortCount] = {0,    1024, 4096,
                                                       8192, 16384};
const char* const kDesktopEffortLabels[kDesktopEffortCount] = {
    "Auto · provider default", "Light · 1,024", "Standard · 4,096",
    "Deep · 8,192", "Max · 16,384"};

const char* const kDesktopReasoningValues[kDesktopReasoningCount] = {
    "", "none", "minimal", "low", "medium", "high", "xhigh", "max"};
const char* const kDesktopReasoningLabels[kDesktopReasoningCount] = {
    "Provider default", "None", "Minimal", "Low",
    "Medium", "High", "Extra high", "Max"};

namespace {

std::string grouped_count(int value) {
  std::string digits = std::to_string(value);
  std::string out;
  int group = 0;
  for (std::size_t i = digits.size(); i-- > 0;) {
    out.push_back(digits[i]);
    if (++group == 3 && i > 0) {
      out.push_back(',');
      group = 0;
    }
  }
  std::reverse(out.begin(), out.end());
  return out;
}

}  // namespace

DesktopModelState desktop_model_state(const Json& model, const Json& state) {
  DesktopModelState out;
  Json current = model["current"];
  if (!current.is_object()) current = state["provider"];
  if (!current.is_object()) return out;
  out.found = true;
  out.model = current["model"].as_string();
  out.base_url = current["base_url"].as_string();
  out.api_key_env = current["api_key_env"].as_string();
  out.api_key_file = current["api_key_file"].as_string();
  out.compute_peer = current["compute_peer"].as_string();
  out.max_tokens = static_cast<int>(current["max_tokens"].as_number(0));
  out.max_output_tokens =
      static_cast<int>(current["max_output_tokens"].as_number(0));
  out.context_window = static_cast<int>(current["context_window"].as_number(0));
  out.request_timeout_seconds =
      static_cast<int>(current["request_timeout_seconds"].as_number(0));
  out.reasoning_effort = current["reasoning_effort"].as_string();
  out.local = current["local"].as_bool(false);
  return out;
}

std::vector<DesktopModelChoice> desktop_model_choices(const Json& model,
                                                      const Json& state) {
  std::vector<DesktopModelChoice> choices;
  const DesktopModelState current = desktop_model_state(model, state);
  if (current.found) {
    DesktopModelChoice row;
    row.label = "Current · " + current.model;
    row.model = current.model;
    row.base_url = current.base_url;
    row.api_key_env = current.api_key_env;
    row.current = true;
    choices.push_back(std::move(row));
  }
  const Json& presets = model["presets"];
  if (!presets.is_array()) return choices;
  for (const Json& preset : presets.items()) {
    if (preset["local"].as_bool(false)) continue;
    const std::string base = preset["base_url"].as_string();
    const std::string label = preset["label"].as_string();
    const std::string key = preset["api_key_env"].as_string();
    for (const Json& choice : preset["models"].items()) {
      if (!choice.is_string()) continue;
      const std::string id = choice.as_string();
      if (id.empty()) continue;
      if (current.found && id == current.model && base == current.base_url) {
        continue;
      }
      DesktopModelChoice row;
      row.label = label + " · " + id;
      row.model = id;
      row.base_url = base;
      row.api_key_env = key;
      choices.push_back(std::move(row));
    }
  }
  return choices;
}

std::string desktop_model_choice_key(
    const std::vector<DesktopModelChoice>& choices) {
  std::string key;
  for (const DesktopModelChoice& choice : choices) {
    key += choice.label;
    key += '\n';
    key += choice.base_url;
    key += '\n';
  }
  return key;
}

Json desktop_model_choice_body(const DesktopModelChoice& choice,
                               const DesktopModelState& current) {
  Json payload = Json::object();
  payload["model"] = choice.model;
  if (choice.base_url != current.base_url) {
    payload["base_url"] = choice.base_url;
    payload["local"] = false;
    payload["api_key_env"] = choice.api_key_env;
    payload["api_key_file"] = "";
  }
  return payload;
}

std::vector<DesktopEffortChoice> desktop_effort_choices(
    const DesktopModelState& state) {
  std::vector<DesktopEffortChoice> rows;
  for (int i = 0; i < kDesktopEffortCount; ++i) {
    DesktopEffortChoice row;
    row.label = kDesktopEffortLabels[i];
    row.max_tokens = kDesktopEffortTokens[i];
    rows.push_back(std::move(row));
  }
  // A model that publishes a larger reply ceiling gets a row that reaches it.
  // The fixed rows above stay as quick choices and never cap the ceiling.
  if (state.max_output_tokens > rows.back().max_tokens) {
    DesktopEffortChoice row;
    row.label = "Model max · " + grouped_count(state.max_output_tokens);
    row.max_tokens = state.max_output_tokens;
    rows.push_back(std::move(row));
  }
  // Never show a smaller value than the backend holds. A value between rows
  // gets its own row so the picker cannot silently downgrade it.
  const int current = state.max_tokens;
  const bool matched = std::any_of(
      rows.begin(), rows.end(),
      [current](const DesktopEffortChoice& row) {
        return row.max_tokens == current;
      });
  if (current > 0 && !matched) {
    DesktopEffortChoice row;
    row.label = "Current · " + grouped_count(current);
    row.max_tokens = current;
    rows.push_back(std::move(row));
  }
  return rows;
}

int desktop_effort_index(const DesktopModelState& state) {
  const std::vector<DesktopEffortChoice> rows = desktop_effort_choices(state);
  for (std::size_t i = 0; i < rows.size(); ++i) {
    if (rows[i].max_tokens == state.max_tokens) {
      return static_cast<int>(i);
    }
  }
  return 0;
}

std::string desktop_effort_label(const DesktopModelState& state, int index) {
  const std::vector<DesktopEffortChoice> rows = desktop_effort_choices(state);
  if (index < 0 || index >= static_cast<int>(rows.size())) {
    return state.max_tokens > 0 ? grouped_count(state.max_tokens) + " tokens"
                                : std::string("provider default budget");
  }
  return rows[static_cast<std::size_t>(index)].label;
}

Json desktop_effort_body(const DesktopModelState& state, int index, bool* ok) {
  const std::vector<DesktopEffortChoice> rows = desktop_effort_choices(state);
  const bool valid = index >= 0 && index < static_cast<int>(rows.size());
  if (ok != nullptr) *ok = valid;
  if (!valid) return Json::object();
  Json payload = Json::object();
  payload["max_tokens"] = rows[static_cast<std::size_t>(index)].max_tokens;
  return payload;
}

int desktop_reasoning_index(const std::string& value) {
  for (int i = 1; i < kDesktopReasoningCount; ++i) {
    if (value == kDesktopReasoningValues[i]) return i;
  }
  return 0;
}

std::string desktop_reasoning_label(const std::string& value) {
  const int index = desktop_reasoning_index(value);
  if (index == 0 && !value.empty()) return value;
  return kDesktopReasoningLabels[index];
}

Json desktop_reasoning_body(int index, bool* ok) {
  const bool valid = index >= 0 && index < kDesktopReasoningCount;
  if (ok != nullptr) *ok = valid;
  if (!valid) return Json::object();
  Json payload = Json::object();
  payload["reasoning_effort"] = std::string(kDesktopReasoningValues[index]);
  return payload;
}

std::string desktop_model_summary(const DesktopModelState& state) {
  std::string out = state.model.empty() ? "model" : state.model;
  out += " · ";
  if (state.max_tokens <= 0) {
    out += "provider default budget";
  } else {
    out += std::to_string(state.max_tokens);
    out += " tokens";
  }
  out += " · reasoning ";
  out += state.reasoning_effort.empty() ? "provider default"
                                       : state.reasoning_effort;
  return out;
}

std::vector<std::string> desktop_peer_names(const Json& peers) {
  std::vector<std::string> names;
  const Json& list = peers["peers"];
  if (!list.is_array()) return names;
  for (const Json& peer : list.items()) {
    std::string name = peer["name"].as_string();
    if (!name.empty()) names.push_back(std::move(name));
  }
  return names;
}

std::vector<std::string> desktop_compute_peer_names(const Json& peers) {
  std::vector<std::string> names;
  const Json& list = peers["peers"];
  if (!list.is_array() || list.items().empty()) return names;
  names.push_back("auto");
  for (const Json& peer : list.items()) {
    if (!peer["compute"].as_bool(false)) continue;
    std::string name = peer["name"].as_string();
    if (!name.empty()) names.push_back(std::move(name));
  }
  return names;
}

bool desktop_compute_peer_ready(const Json& peers) {
  const Json& list = peers["peers"];
  if (!list.is_array()) return false;
  for (const Json& peer : list.items()) {
    if (peer["compute"].as_bool(false) && peer["reachable"].as_bool(false)) {
      return true;
    }
  }
  return false;
}

}  // namespace ps5h
