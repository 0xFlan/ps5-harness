#include "ps5h/desktop_client.h"
#include "ps5h/desktop_access.h"
#include "ps5h/desktop_model.h"
#include "ps5h/desktop_sessions.h"
#include "ps5h/json.h"
#include "ps5h/paths.h"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

using namespace ps5h;

namespace {

void access_require(bool condition, const std::string& message) {
  if (condition) return;
  std::fprintf(stderr, "desktop access: FAILED: %s\n", message.c_str());
  assert(condition);
}

// A reintroduced fixed clamp fails here and names the field it cut.
void require_model_capability(bool condition, const char* field) {
  if (condition) return;
  std::fprintf(stderr,
               "model capability clamp: %s was lowered or dropped\n", field);
  assert(condition);
}

void set_env(const std::string& name, const std::string& value) {
#if defined(_WIN32)
  assert(_putenv_s(name.c_str(), value.c_str()) == 0);
#else
  assert(::setenv(name.c_str(), value.c_str(), 1) == 0);
#endif
}

}  // namespace

int main() {
  // Both native pickers build their rows and payloads here. The current
  // endpoint is always row zero; preset models on other endpoints carry their
  // own base URL and key source.
  const Json model = Json::parse(R"({
    "ok": true,
    "current": {"model":"alpha","base_url":"https://one/v1",
                "api_key_env":"ONE_KEY","max_tokens":1024,
                "reasoning_effort":"low","local":false},
    "presets": [
      {"id":"one","label":"One","base_url":"https://one/v1",
       "api_key_env":"ONE_KEY","models":["alpha","alpha-2"]},
      {"id":"two","label":"Two","base_url":"https://two/v1",
       "api_key_env":"TWO_KEY","models":["beta"]},
      {"id":"local","label":"Local","local":true,"models":["local-only"]}
    ]
  })");
  const Json state = Json::parse(
      R"({"provider":{"model":"alpha","base_url":"https://one/v1",
                       "max_tokens":1024,"reasoning_effort":"low"}})");

  // Native window peer/compute pickers share these lists. Auto stays visible
  // while any peer link is configured, even when all compute peers are down.
  const Json no_peers = Json::parse("{\"peers\":[]}");
  assert(desktop_peer_names(no_peers).empty());
  assert(desktop_compute_peer_names(no_peers).empty());
  assert(!desktop_compute_peer_ready(no_peers));
  const Json peer_rows = Json::parse(R"({
    "peers": [
      {"name":"alpha","reachable":false,"compute":true},
      {"name":"beta","reachable":true,"compute":false}
    ]
  })");
  const std::vector<std::string> names = desktop_peer_names(peer_rows);
  assert(names.size() == 2 && names[0] == "alpha" && names[1] == "beta");
  const std::vector<std::string> compute_names =
      desktop_compute_peer_names(peer_rows);
  assert(compute_names.size() == 2 && compute_names[0] == "auto" &&
         compute_names[1] == "alpha");
  assert(!desktop_compute_peer_ready(peer_rows));
  const Json only_named = Json::parse(
      "{\"peers\":[{\"name\":\"beta\",\"reachable\":true,"
      "\"compute\":false}]}");
  const std::vector<std::string> named_only =
      desktop_compute_peer_names(only_named);
  assert(named_only.size() == 1 && named_only[0] == "auto");
  const Json ready_peers = Json::parse(
      "{\"peers\":[{\"name\":\"alpha\",\"reachable\":true,"
      "\"compute\":true}]}");
  assert(desktop_compute_peer_ready(ready_peers));

  const DesktopModelState current = desktop_model_state(model, state);
  assert(current.found);
  assert(current.model == "alpha");
  assert(current.base_url == "https://one/v1");
  assert(current.max_tokens == 1024);
  assert(current.reasoning_effort == "low");
  // A reply with no current object falls back to the state provider.
  assert(desktop_model_state(Json::object(), state).model == "alpha");

  const std::vector<DesktopModelChoice> choices =
      desktop_model_choices(model, state);
  assert(choices.size() == 3);
  assert(choices[0].label == "Current · alpha" && choices[0].current);
  assert(choices[1].label == "One · alpha-2" && !choices[1].current);
  assert(choices[2].label == "Two · beta");
  assert(choices[2].base_url == "https://two/v1");
  assert(choices[2].api_key_env == "TWO_KEY");
  assert(desktop_model_choice_key(choices) ==
         desktop_model_choice_key(desktop_model_choices(model, state)));

  // A model change on the same endpoint keeps the current key source; a
  // different endpoint sends its base URL and key variable.
  const Json same = desktop_model_choice_body(choices[1], current);
  assert(same["model"].as_string() == "alpha-2");
  assert(!same["base_url"].is_string());
  const Json moved = desktop_model_choice_body(choices[2], current);
  assert(moved["model"].as_string() == "beta");
  assert(moved["base_url"].as_string() == "https://two/v1");
  assert(moved["api_key_env"].as_string() == "TWO_KEY");
  assert(moved["api_key_file"].as_string().empty());
  assert(!moved["local"].as_bool(true));

  // Reply-budget rows follow the model. The five quick rows stay; a larger
  // advertised ceiling adds a row that reaches it, and an unmatched stored
  // value gets its own row instead of being rounded down to a smaller one.
  bool ok = false;
  require_model_capability(desktop_effort_choices(current).size() == 5,
                           "max_output_tokens");
  require_model_capability(desktop_effort_index(current) == 1, "max_tokens");
  require_model_capability(
      desktop_effort_body(current, desktop_effort_index(current), &ok)
              ["max_tokens"].as_number() == 1024,
      "max_tokens");
  assert(ok);

  DesktopModelState large = current;
  large.model = "large-model";
  large.max_tokens = 65536;
  large.max_output_tokens = 65536;
  large.context_window = 1048576;
  large.request_timeout_seconds = 3600;
  large.reasoning_effort = "xhigh";
  const std::vector<DesktopEffortChoice> large_rows =
      desktop_effort_choices(large);
  require_model_capability(large_rows.size() == 6, "max_output_tokens");
  require_model_capability(large_rows.back().max_tokens == 65536,
                           "max_output_tokens");
  require_model_capability(
      large_rows.back().label.find("65,536") != std::string::npos,
      "max_output_tokens");
  require_model_capability(desktop_effort_index(large) == 5, "max_tokens");
  require_model_capability(
      desktop_effort_body(large, desktop_effort_index(large), &ok)
              ["max_tokens"].as_number() == 65536,
      "max_tokens");
  assert(ok);

  // With the budget left on auto, the model's own ceiling must still get a
  // row of its own. Without it the picker can never ask for that ceiling.
  DesktopModelState large_auto = large;
  large_auto.max_tokens = 0;
  const std::vector<DesktopEffortChoice> auto_rows =
      desktop_effort_choices(large_auto);
  require_model_capability(auto_rows.size() == 6, "max_output_tokens");
  require_model_capability(auto_rows.back().label.rfind("Model max", 0) == 0,
                           "max_output_tokens");
  require_model_capability(auto_rows.back().max_tokens == 65536,
                           "max_output_tokens");

  DesktopModelState between = current;
  between.max_tokens = 20000;
  require_model_capability(desktop_effort_choices(between).back().max_tokens ==
                               20000,
                           "max_tokens");
  require_model_capability(
      desktop_effort_body(between, desktop_effort_index(between), &ok)
              ["max_tokens"].as_number() == 20000,
      "max_tokens");
  assert(ok);
  desktop_effort_body(between, 9, &ok);
  assert(!ok);

  assert(desktop_reasoning_index("") == 0);
  assert(desktop_reasoning_index("none") == 1);
  assert(desktop_reasoning_index("minimal") == 2);
  assert(desktop_reasoning_index("low") == 3);
  assert(desktop_reasoning_index("medium") == 4);
  assert(desktop_reasoning_index("high") == 5);
  assert(desktop_reasoning_index("xhigh") == 6);
  assert(desktop_reasoning_index("max") == 7);
  assert(desktop_reasoning_index("maximum") == 0);
  require_model_capability(
      desktop_reasoning_body(desktop_reasoning_index("xhigh"), &ok)
              ["reasoning_effort"].as_string() == "xhigh",
      "reasoning_effort");
  assert(ok);
  require_model_capability(
      desktop_reasoning_body(desktop_reasoning_index("max"), &ok)
              ["reasoning_effort"].as_string() == "max",
      "reasoning_effort");
  assert(ok);
  assert(desktop_reasoning_body(0, &ok)["reasoning_effort"].as_string().empty());
  assert(ok);
  desktop_reasoning_body(8, &ok);
  assert(!ok);
  assert(desktop_model_summary(current).find("4,096") == std::string::npos);
  DesktopModelState deep = current;
  deep.max_tokens = 4096;
  deep.reasoning_effort = "high";
  assert(desktop_model_summary(deep).find("4096 tokens") != std::string::npos);
  assert(desktop_model_summary(deep).find("reasoning high") !=
         std::string::npos);

  // The Access window state machine. The first Apply on a change to full
  // access only shows the warning; the next Apply emits the confirmed body.
  const std::vector<DesktopAccessOption>& access_modes = desktop_access_modes();
  const std::vector<DesktopAccessOption>& access_approvals =
      desktop_access_approvals();
  assert(access_modes.size() == 3 && access_approvals.size() == 3);
  assert(access_modes[0].id == "read-only" &&
         access_modes[1].id == "workspace-write" &&
         access_modes[2].id == "full-access");
  assert(access_approvals[0].id == "never" &&
         access_approvals[1].id == "smart" &&
         access_approvals[2].id == "manual");
  DesktopAccessState access_ui = desktop_access_state("workspace-write", "never");
  assert(!access_ui.full_confirm_pending && !access_ui.show_warning);
  assert(access_ui.apply_label == "Apply access");
  access_ui = desktop_access_select_sandbox(access_ui, "full-access");
  access_ui = desktop_access_select_approvals(access_ui, "manual");
  const DesktopAccessApply access_warn =
      desktop_access_apply(access_ui, "workspace-write");
  access_require(!access_warn.send && access_warn.warning,
                 "first Apply on full-access must show the warning and send "
                 "no request");
  assert(access_warn.state.full_confirm_pending);
  assert(access_warn.state.apply_label == "Allow full access");
  assert(access_warn.state.show_warning);
  assert(!access_warn.payload.is_object());
  DesktopAccessState access_changed =
      desktop_access_select_sandbox(access_warn.state, "read-only");
  assert(!access_changed.full_confirm_pending &&
         !access_changed.show_warning &&
         access_changed.apply_label == "Apply access");
  access_changed =
      desktop_access_select_sandbox(access_changed, "full-access");
  const DesktopAccessApply access_warn_again =
      desktop_access_apply(access_changed, "workspace-write");
  assert(!access_warn_again.send && access_warn_again.warning);
  const DesktopAccessApply access_send =
      desktop_access_apply(access_warn_again.state, "workspace-write");
  access_require(access_send.send && !access_send.warning,
                 "second Apply must send after the warning");
  access_require(access_send.payload["sandbox"].as_string() == "full-access" &&
                     access_send.payload["approvals"].as_string() == "manual" &&
                     access_send.payload["confirm"].as_bool(false),
                 "second Apply body must be full-access/manual with "
                 "confirm:true");
  assert(!access_send.state.full_confirm_pending &&
         access_send.state.apply_label == "Apply access");

  // The same helpers against a live backend: this is the path both windows
  // take when a picker changes.
  const std::string unique =
      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
  const std::filesystem::path root =
      std::filesystem::temp_directory_path() / ("ps5h-desktop-model-" + unique);
  const std::filesystem::path workspace = root / "ws";
  std::error_code ignored;
  std::filesystem::create_directories(workspace, ignored);
  std::filesystem::create_directories(root / "home", ignored);
  assert(!ignored);
#if defined(_WIN32)
  const std::filesystem::path backend =
      std::filesystem::current_path() / "build" / "harness.exe";
#else
  const std::filesystem::path backend =
      std::filesystem::current_path() / "build" / "harness";
#endif
  assert(std::filesystem::is_regular_file(backend));
  set_env("PS5H_DESKTOP_BACKEND", backend.string());
  set_env("PS5H_HOME", (root / "home").string());

  DesktopClient client;
  std::string error;
  if (!client.launch({"--workspace", workspace.string(), "--sandbox",
                      "workspace-write"},
                     &error)) {
    std::fprintf(stderr, "desktop model: launch failed: %s\n", error.c_str());
    return 1;
  }

  const Json live_model = client.model(&error);
  const Json live_state = client.state(&error);
  assert(error.empty());
  const std::vector<DesktopModelChoice> live_choices =
      desktop_model_choices(live_model, live_state);
  assert(live_choices.size() >= 2);
  const DesktopModelState live_current =
      desktop_model_state(live_model, live_state);
  assert(live_current.found && !live_current.model.empty());

  const Json model_body =
      desktop_model_choice_body(live_choices[1], live_current);
  const Json applied = client.apply_model(model_body, &error);
  assert(error.empty());
  assert(applied["ok"].as_bool(false));
  assert(applied["current"]["model"].as_string() == live_choices[1].model);
  assert(desktop_model_state(applied, Json::object()).model ==
         live_choices[1].model);

  const Json budget =
      client.apply_model(desktop_effort_body(current, 2, &ok), &error);
  assert(ok && error.empty() && budget["ok"].as_bool(false));
  assert(budget["current"]["max_tokens"].as_number() == 4096);
  const Json reasoning = client.apply_model(
      desktop_reasoning_body(desktop_reasoning_index("high"), &ok), &error);
  assert(ok && error.empty() && reasoning["ok"].as_bool(false));
  assert(reasoning["current"]["reasoning_effort"].as_string() == "high");

  Json after = client.state(&error);
  assert(error.empty());
  assert(after["provider"]["model"].as_string() == live_choices[1].model);
  assert(after["provider"]["max_tokens"].as_number() == 4096);
  assert(after["provider"]["reasoning_effort"].as_string() == "high");

  // The macOS Custom endpoint sheet sends this fuller form. The PS5 Model
  // panel sends the same fields, and both must reach the running provider.
  Json custom = Json::object();
  custom["base_url"] = "https://api.groq.com/openai/v1";
  custom["model"] = "custom-model";
  custom["local"] = false;
  custom["api_key_env"] = "CUSTOM_KEY";
  custom["api_key_file"] = "";
  custom["temperature"] = 0.1;
  custom["max_tokens"] = 2048.0;
  const Json custom_reply = client.apply_model(custom, &error);
  if (!error.empty()) {
    std::fprintf(stderr, "desktop model: custom apply failed: %s\n",
                 error.c_str());
  }
  assert(error.empty());
  assert(custom_reply["ok"].as_bool(false));
  assert(custom_reply["current"]["model"].as_string() == "custom-model");
  assert(custom_reply["current"]["base_url"].as_string() ==
         "https://api.groq.com/openai/v1");
  assert(custom_reply["current"]["api_key_env"].as_string() == "CUSTOM_KEY");
  assert(custom_reply["current"]["temperature"].as_number() == 0.1);
  assert(custom_reply["current"]["max_tokens"].as_number() == 2048);
  after = client.state(&error);
  assert(error.empty());
  assert(after["provider"]["model"].as_string() == "custom-model");
  assert(after["provider"]["max_tokens"].as_number() == 2048);

  // A model that publishes a large context, a large reply ceiling and a high
  // reasoning effort must see its own values through the same API both native
  // windows use. A fixed clamp anywhere on this path fails and names the field.
  Json metadata = Json::object();
  metadata["max_tokens"] = 65536.0;
  metadata["max_output_tokens"] = 65536.0;
  metadata["context_window"] = 1048576.0;
  metadata["request_timeout_seconds"] = 3600.0;
  metadata["reasoning_effort"] = "xhigh";
  const Json metadata_reply = client.apply_model(metadata, &error);
  if (!error.empty()) {
    std::fprintf(stderr, "model capability clamp: max_tokens rejected: %s\n",
                 error.c_str());
  }
  assert(error.empty());
  assert(metadata_reply["ok"].as_bool(false));
  require_model_capability(
      metadata_reply["current"]["max_tokens"].as_number() == 65536,
      "max_tokens");
  require_model_capability(
      metadata_reply["current"]["max_output_tokens"].as_number() == 65536,
      "max_output_tokens");
  require_model_capability(
      metadata_reply["current"]["context_window"].as_number() == 1048576,
      "context_window");
  require_model_capability(
      metadata_reply["current"]["request_timeout_seconds"].as_number() == 3600,
      "request_timeout_seconds");
  require_model_capability(
      metadata_reply["current"]["reasoning_effort"].as_string() == "xhigh",
      "reasoning_effort");
  const DesktopModelState published =
      desktop_model_state(metadata_reply, Json::object());
  require_model_capability(published.max_output_tokens == 65536,
                           "max_output_tokens");
  require_model_capability(published.context_window == 1048576,
                           "context_window");
  require_model_capability(published.reasoning_effort == "xhigh",
                           "reasoning_effort");
  require_model_capability(desktop_effort_index(published) == 5,
                           "max_tokens");
  const Json metadata_state = client.state(&error);
  assert(error.empty());
  require_model_capability(
      metadata_state["context"]["limit"].as_number() ==
          static_cast<double>((1048576 - 65536) * 4),
      "context_chars");

  // The same window also carries a smaller model's own smaller values.
  Json smaller = Json::object();
  smaller["max_tokens"] = 1024.0;
  smaller["max_output_tokens"] = 1024.0;
  smaller["context_window"] = 32768.0;
  smaller["reasoning_effort"] = "low";
  const Json smaller_reply = client.apply_model(smaller, &error);
  assert(error.empty());
  assert(smaller_reply["ok"].as_bool(false));
  require_model_capability(
      smaller_reply["current"]["max_tokens"].as_number() == 1024,
      "max_tokens");
  require_model_capability(
      smaller_reply["current"]["max_output_tokens"].as_number() == 1024,
      "max_output_tokens");
  require_model_capability(
      smaller_reply["current"]["context_window"].as_number() == 32768,
      "context_window");
  require_model_capability(
      smaller_reply["current"]["reasoning_effort"].as_string() == "low",
      "reasoning_effort");
  const Json smaller_state = client.state(&error);
  assert(error.empty());
  require_model_capability(
      smaller_state["context"]["limit"].as_number() ==
          static_cast<double>((32768 - 1024) * 4),
      "context_chars");

  // The Windows Access window uses these helpers for its two-step full-access
  // confirmation and for the /api/access body. First Apply must not reach the
  // server. The second sends confirm=true; the restore sends no confirm.
  const Json access_before = client.get("/api/access", &error);
  assert(error.empty() && access_before["ok"].as_bool(false));
  const std::string access_sandbox =
      access_before["status"]["mode"].as_string();
  const std::string access_policy =
      access_before["status"]["approval_policy"].as_string();
  assert(access_sandbox == "workspace-write" && access_policy == "never");
  DesktopAccessState live_access =
      desktop_access_state(access_sandbox, access_policy);
  live_access = desktop_access_select_sandbox(live_access, "full-access");
  live_access = desktop_access_select_approvals(live_access, "manual");
  const DesktopAccessApply live_warn =
      desktop_access_apply(live_access, access_sandbox);
  access_require(!live_warn.send && live_warn.warning,
                 "live first Apply must show the warning and send no "
                 "/api/access request");
  access_require(live_warn.state.apply_label == "Allow full access",
                 "live first Apply must change the button to Allow full access");
  const Json access_unchanged = client.get("/api/access", &error);
  assert(error.empty());
  assert(access_unchanged["status"]["mode"].as_string() == "workspace-write");
  assert(access_unchanged["status"]["approval_policy"].as_string() == "never");
  const DesktopAccessApply live_send =
      desktop_access_apply(live_warn.state, access_sandbox);
  access_require(live_send.send && live_send.payload["confirm"].as_bool(false),
                 "live second Apply must send confirm:true");
  const Json access_landed = client.apply_access(live_send.payload, &error);
  assert(error.empty() && access_landed["ok"].as_bool(false));
  assert(access_landed["status"]["mode"].as_string() == "full-access");
  assert(access_landed["status"]["approval_policy"].as_string() == "manual");
  const Json access_observed = client.get("/api/access", &error);
  assert(error.empty());
  assert(access_observed["status"]["mode"].as_string() == "full-access");
  assert(access_observed["status"]["approval_policy"].as_string() == "manual");
  DesktopAccessState live_restore =
      desktop_access_select_sandbox(live_send.state, "workspace-write");
  live_restore = desktop_access_select_approvals(live_restore, "never");
  const DesktopAccessApply live_restore_apply =
      desktop_access_apply(live_restore, "full-access");
  access_require(live_restore_apply.send,
                 "restore Apply must send a request");
  access_require(live_restore_apply.payload["sandbox"].as_string() ==
                         "workspace-write" &&
                     live_restore_apply.payload["approvals"].as_string() ==
                         "never" &&
                     !live_restore_apply.payload["confirm"].is_bool(),
                 "restore Apply body must be workspace-write/never without "
                 "confirm");
  const Json access_restored =
      client.apply_access(live_restore_apply.payload, &error);
  assert(error.empty() && access_restored["ok"].as_bool(false));
  assert(access_restored["status"]["mode"].as_string() == "workspace-write");
  assert(access_restored["status"]["approval_policy"].as_string() ==
         "never");
  const Json access_restored_observed = client.get("/api/access", &error);
  assert(error.empty());
  access_require(access_restored_observed["status"]["mode"].as_string() ==
                         "workspace-write" &&
                     access_restored_observed["status"]["approval_policy"]
                             .as_string() == "never",
                 "/api/access must show workspace-write/never after restore");
  std::printf(
      "desktop access: ok first=warning second=confirm:true "
      "state=full-access restore=workspace-write/never\n");

  // The Open folder control rebuilds the launch arguments and restarts the
  // backend. A missing folder fails; the previous arguments still start.
  const std::filesystem::path workspace2 = root / "ws2";
  std::filesystem::create_directories(workspace2, ignored);
  const std::vector<std::string> base_args = {"--workspace",
                                              workspace.string(),
                                              "--sandbox", "workspace-write"};
  const std::vector<std::string> second =
      desktop_workspace_args(base_args, workspace2.string());
  client.shutdown();
  assert(client.launch(second, &error));
  const Json second_state = client.state(&error);
  assert(error.empty() && second_state.is_object());
  client.shutdown();
  const std::vector<std::string> missing =
      desktop_workspace_args(base_args, (root / "missing").string());
  assert(!client.launch(missing, &error));
  assert(!error.empty());
  assert(client.launch(second, &error));

  client.shutdown();
  std::filesystem::remove_all(root, ignored);
  std::printf(
      "desktop model: ok choices=%zu model=%s budget=4096 reasoning=high "
      "custom=custom-model rollback=1 access=full\n",
      live_choices.size(), live_choices[1].model.c_str());
  return 0;
}
