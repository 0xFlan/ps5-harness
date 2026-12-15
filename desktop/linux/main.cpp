#include "ps5h/desktop_client.h"
#include "ps5h/desktop_model.h"
#include "ps5h/desktop_sessions.h"

#include <gtk/gtk.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using ps5h::DesktopClient;
using ps5h::Json;

struct App {
  DesktopClient* client = nullptr;
  std::vector<std::string> extra_args;
  std::string open_id;
  std::atomic<bool> state_busy{false};
  std::atomic<bool> chat_busy{false};
  std::atomic<bool> peer_busy{false};
  bool route_active = false;
  std::string model_name;
  std::string approval_id;
  bool approval_busy = false;

  GtkWidget* window = nullptr;
  GtkWidget* status = nullptr;
  GtkWidget* transcript = nullptr;
  GtkWidget* entry = nullptr;
  GtkWidget* send = nullptr;
  GtkWidget* cancel = nullptr;
  GtkWidget* notebook = nullptr;
  GtkWidget* activity = nullptr;
  GtkWidget* tools = nullptr;
  GtkWidget* compute = nullptr;
  GtkWidget* model = nullptr;
  GtkWidget* peers_box = nullptr;
  GtkWidget* peer_target = nullptr;
  GtkWidget* peer_task = nullptr;
  GtkWidget* peer_send = nullptr;
  GtkWidget* peer_reply = nullptr;
  GtkWidget* compute_text = nullptr;
  GtkWidget* model_text = nullptr;
  GtkWidget* workspace = nullptr;
  GtkWidget* history_box = nullptr;
  GtkWidget* inspector_title = nullptr;
  GtkWidget* model_combo = nullptr;
  GtkWidget* effort_combo = nullptr;
  GtkWidget* reasoning_combo = nullptr;
  GtkWidget* nav_buttons[5] = {nullptr, nullptr, nullptr, nullptr, nullptr};
  int current_page = 0;
  bool updating_pickers = false;
  ps5h::DesktopModelState model_state;
  std::vector<ps5h::DesktopModelChoice> model_choices;
  std::string pickers_key;
};

std::string text(const Json& object, const char* key,
                 const std::string& fallback = std::string()) {
  return object.is_object() ? object[key].as_string(fallback) : fallback;
}

GtkWidget* make_view(bool panel) {
  GtkWidget* view = gtk_text_view_new();
  gtk_text_view_set_editable(GTK_TEXT_VIEW(view), FALSE);
  gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(view), FALSE);
  gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(view), GTK_WRAP_WORD_CHAR);
  gtk_text_view_set_left_margin(GTK_TEXT_VIEW(view), panel ? 20 : 30);
  gtk_text_view_set_right_margin(GTK_TEXT_VIEW(view), panel ? 20 : 30);
  gtk_text_view_set_top_margin(GTK_TEXT_VIEW(view), panel ? 4 : 22);
  gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(view), panel ? 16 : 22);
  if (panel) {
    gtk_style_context_add_class(gtk_widget_get_style_context(view),
                                "panel-text");
  }
  return view;
}

GtkWidget* make_scroll(GtkWidget* child) {
  GtkWidget* scroll = gtk_scrolled_window_new(nullptr, nullptr);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                 GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_container_add(GTK_CONTAINER(scroll), child);
  return scroll;
}

GtkTextTag* panel_tag(GtkTextBuffer* buffer, const std::string& kind) {
  GtkTextTagTable* table = gtk_text_buffer_get_tag_table(buffer);
  const std::string name = "panel-" + kind;
  GtkTextTag* tag = gtk_text_tag_table_lookup(table, name.c_str());
  if (tag != nullptr) return tag;
  if (kind == "section") {
    tag = gtk_text_buffer_create_tag(
        buffer, name.c_str(), "foreground", "#9ea2aa", "weight",
        PANGO_WEIGHT_SEMIBOLD, "size-points", 9.0, "pixels-above-lines", 14,
        "pixels-below-lines", 3, nullptr);
  } else if (kind == "caption") {
    tag = gtk_text_buffer_create_tag(
        buffer, name.c_str(), "foreground", "#686c74", "size-points", 9.0,
        "pixels-above-lines", 8, nullptr);
  } else if (kind == "value") {
    tag = gtk_text_buffer_create_tag(
        buffer, name.c_str(), "foreground", "#eef4ff", "weight",
        PANGO_WEIGHT_SEMIBOLD, "size-points", 13.5,
        "pixels-below-lines", 2, nullptr);
  } else if (kind == "item") {
    tag = gtk_text_buffer_create_tag(
        buffer, name.c_str(), "foreground", "#eef4ff", "weight",
        PANGO_WEIGHT_SEMIBOLD, "size-points", 9.8,
        "pixels-above-lines", 10, "pixels-below-lines", 1, nullptr);
  } else if (kind == "bullet") {
    tag = gtk_text_buffer_create_tag(
        buffer, name.c_str(), "foreground", "#c5c8cf", "size-points", 9.8,
        "pixels-below-lines", 1, nullptr);
  } else {
    tag = gtk_text_buffer_create_tag(
        buffer, name.c_str(), "foreground", "#9ea2aa", "size-points", 9.8,
        "pixels-below-lines", 2, nullptr);
  }
  return tag;
}

struct PanelLine {
  const char* kind;
  std::string text;
};

void set_panel_lines(GtkWidget* view, const std::vector<PanelLine>& lines) {
  GtkTextBuffer* buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
  gtk_text_buffer_set_text(buffer, "", -1);
  bool first = true;
  for (const PanelLine& line : lines) {
    if (line.text.empty()) continue;
    GtkTextIter end{};
    gtk_text_buffer_get_end_iter(buffer, &end);
    if (!first) gtk_text_buffer_insert(buffer, &end, "\n", -1);
    gtk_text_buffer_get_end_iter(buffer, &end);
    gtk_text_buffer_insert_with_tags(buffer, &end, line.text.c_str(), -1,
                                     panel_tag(buffer, line.kind), nullptr);
    first = false;
  }
}

void append_view(GtkWidget* view, const std::string& value) {
  GtkTextBuffer* buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
  GtkTextIter end{};
  gtk_text_buffer_get_end_iter(buffer, &end);
  gtk_text_buffer_insert(buffer, &end, value.c_str(), -1);
  gtk_text_buffer_get_end_iter(buffer, &end);
  GtkTextMark* mark = gtk_text_buffer_create_mark(buffer, "end", &end, FALSE);
  gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(view), mark);
}

void set_status(App* app, const std::string& value, bool error = false) {
  if (app->status == nullptr) return;
  gtk_label_set_text(GTK_LABEL(app->status), value.c_str());
  GtkStyleContext* style = gtk_widget_get_style_context(app->status);
  if (error) {
    gtk_style_context_add_class(style, "error");
  } else {
    gtk_style_context_remove_class(style, "error");
  }
}

void show_error(App* app, const std::string& message) {
  GtkWidget* dialog = gtk_message_dialog_new(
      GTK_WINDOW(app->window), GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR,
      GTK_BUTTONS_CLOSE, "%s", message.c_str());
  gtk_dialog_run(GTK_DIALOG(dialog));
  gtk_widget_destroy(dialog);
}

GtkTextTag* role_tag(GtkTextBuffer* buffer, const std::string& role) {
  const char* name = "role-harness";
  const char* color = "#9ea2aa";
  if (role == "You" || role == "YOU") {
    name = "role-you";
    color = "#eef4ff";
  } else if (role == "Error" || role == "ERROR") {
    name = "role-error";
    color = "#ee8a8a";
  }
  GtkTextTagTable* table = gtk_text_buffer_get_tag_table(buffer);
  GtkTextTag* tag = gtk_text_tag_table_lookup(table, name);
  if (tag == nullptr) {
    tag = gtk_text_buffer_create_tag(buffer, name, "foreground", color,
                                     "weight", PANGO_WEIGHT_SEMIBOLD, nullptr);
  }
  return tag;
}

void insert_role_block(GtkTextBuffer* buffer, const std::string& role,
                       const std::string& message) {
  GtkTextIter end{};
  gtk_text_buffer_get_end_iter(buffer, &end);
  std::string label = "Harness";
  if (role == "You" || role == "YOU") label = "You";
  else if (role == "Error" || role == "ERROR") label = "Error";
  gtk_text_buffer_insert_with_tags(buffer, &end, label.c_str(), -1,
                                   role_tag(buffer, role), nullptr);
  gtk_text_buffer_insert(buffer, &end, "\n", -1);
  if (!message.empty()) {
    gtk_text_buffer_insert(buffer, &end, message.c_str(), -1);
  }
}

void scroll_transcript_end(App* app) {
  if (app->transcript == nullptr) return;
  GtkTextBuffer* buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(app->transcript));
  GtkTextIter end{};
  gtk_text_buffer_get_end_iter(buffer, &end);
  GtkTextMark* mark = gtk_text_buffer_get_mark(buffer, "transcript-end");
  if (mark == nullptr) {
    mark = gtk_text_buffer_create_mark(buffer, "transcript-end", &end, FALSE);
  } else {
    gtk_text_buffer_move_mark(buffer, mark, &end);
  }
  gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(app->transcript), mark);
}

void append_message(App* app, const std::string& role,
                    const std::string& message) {
  GtkTextBuffer* buffer =
      gtk_text_view_get_buffer(GTK_TEXT_VIEW(app->transcript));
  GtkTextIter end{};
  gtk_text_buffer_get_end_iter(buffer, &end);
  if (gtk_text_buffer_get_char_count(buffer) > 0) {
    gtk_text_buffer_insert(buffer, &end, "\n\n", -1);
  }
  insert_role_block(buffer, role, message);
  scroll_transcript_end(app);
}

void render_transcript(App* app, const Json& history) {
  GtkTextBuffer* buffer =
      gtk_text_view_get_buffer(GTK_TEXT_VIEW(app->transcript));
  gtk_text_buffer_set_text(buffer, "", -1);
  int blocks = 0;
  if (history.is_object() && history["messages"].is_array()) {
    for (const Json& message : history["messages"].items()) {
      const std::string role = message["role"].as_string();
      if (role == "system") continue;
      const std::string content = message["content"].as_string();
      if (content.empty()) continue;
      GtkTextIter end{};
      gtk_text_buffer_get_end_iter(buffer, &end);
      if (blocks > 0) gtk_text_buffer_insert(buffer, &end, "\n\n", -1);
      insert_role_block(buffer, role == "user" ? "You" : "Harness", content);
      ++blocks;
    }
  }
  if (blocks == 0) {
    insert_role_block(buffer, "Harness",
                      "Local workspace\nStart a task. The harness runs on "
                      "this machine and keeps files and tools here.");
  }
  scroll_transcript_end(app);
}

void clear_children(GtkWidget* container) {
  GList* children = gtk_container_get_children(GTK_CONTAINER(container));
  for (GList* item = children; item != nullptr; item = item->next) {
    gtk_widget_destroy(GTK_WIDGET(item->data));
  }
  g_list_free(children);
}

void maybe_prompt_approval(App* app, const Json& state) {
  const Json& pending = state["approval"];
  if (!pending.is_object()) {
    app->approval_id.clear();
    return;
  }
  const std::string id = text(pending, "id");
  if (id.empty() || app->approval_busy || id == app->approval_id) return;
  app->approval_id = id;
  app->approval_busy = true;
  std::string summary = text(pending, "summary", "The agent needs approval.");
  const std::string command = text(pending, "command");
  if (!command.empty()) summary += "\n\n" + command;
  summary += "\n\nIf you do not answer before the timeout, the action is denied.";
  GtkWidget* dialog = gtk_message_dialog_new(
      GTK_WINDOW(app->window), GTK_DIALOG_MODAL, GTK_MESSAGE_WARNING,
      GTK_BUTTONS_NONE, "%s", "Approve this action?");
  gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s",
                                            summary.c_str());
  gtk_dialog_add_button(GTK_DIALOG(dialog), "Deny", GTK_RESPONSE_NO);
  gtk_dialog_add_button(GTK_DIALOG(dialog), "Approve once", GTK_RESPONSE_YES);
  const int response = gtk_dialog_run(GTK_DIALOG(dialog));
  gtk_widget_destroy(dialog);
  app->approval_busy = false;
  const bool approved = response == GTK_RESPONSE_YES;
  std::thread([app, id, approved]() {
    Json body = Json::object();
    body["id"] = id;
    body["approved"] = approved;
    std::string error;
    app->client->post("/api/approval", body, &error, 15);
    auto* result = new std::pair<App*, std::string>(
        app, error.empty() ? (approved ? "Action approved" : "Action denied")
                           : "Approval failed: " + error);
    g_idle_add(+[](gpointer raw) -> gboolean {
      auto* value = static_cast<std::pair<App*, std::string>*>(raw);
      set_status(value->first, value->second,
                 value->second.rfind("Approval failed", 0) == 0);
      delete value;
      return G_SOURCE_REMOVE;
    }, result);
  }).detach();
}

struct PeerAskResult {
  App* app;
  bool ok;
  std::string peer;
  std::string answer;
  std::string error;
};

gboolean deliver_peer_ask(gpointer raw) {
  auto* result = static_cast<PeerAskResult*>(raw);
  App* app = result->app;
  app->peer_busy.store(false);
  const gchar* peer =
      gtk_combo_box_get_active_id(GTK_COMBO_BOX(app->peer_target));
  gtk_widget_set_sensitive(app->peer_send, peer != nullptr);
  if (result->ok) {
    const std::string line = result->peer + ": " + result->answer;
    gtk_label_set_text(GTK_LABEL(app->peer_reply), line.c_str());
    gtk_entry_set_text(GTK_ENTRY(app->peer_task), "");
    set_status(app, "Reply from " + result->peer);
  } else {
    gtk_label_set_text(GTK_LABEL(app->peer_reply), result->error.c_str());
    set_status(app, "Peer ask failed: " + result->error, true);
  }
  gtk_widget_show(app->peer_reply);
  delete result;
  return G_SOURCE_REMOVE;
}

void send_peer_ask(App* app) {
  if (app == nullptr || app->peer_busy.exchange(true)) return;
  const gchar* active =
      gtk_combo_box_get_active_id(GTK_COMBO_BOX(app->peer_target));
  const char* raw_task = gtk_entry_get_text(GTK_ENTRY(app->peer_task));
  std::string peer = active == nullptr ? std::string() : std::string(active);
  std::string task = raw_task == nullptr ? std::string() : std::string(raw_task);
  const std::size_t first = task.find_first_not_of(" \t\r\n");
  const std::size_t last = task.find_last_not_of(" \t\r\n");
  task = first == std::string::npos ? std::string() : task.substr(first, last - first + 1);
  if (peer.empty() || task.empty()) {
    app->peer_busy.store(false);
    set_status(app, peer.empty() ? "No peer session is selected"
                                 : "Enter a task for the peer", true);
    return;
  }
  gtk_widget_set_sensitive(app->peer_send, FALSE);
  gtk_label_set_text(GTK_LABEL(app->peer_reply),
                     ("Waiting for " + peer + "...").c_str());
  gtk_widget_show(app->peer_reply);
  set_status(app, "Asking " + peer + "...");
  std::thread([app, peer, task]() {
    std::string error;
    Json result = app->client->ask_peer(peer, task, &error, 120);
    if (error.empty() && result.is_object() &&
        !result["ok"].as_bool(false)) {
      error = text(result, "error", "peer ask failed");
    }
    std::string answer = text(result, "answer");
    if (error.empty() && answer.empty()) answer = "(empty answer)";
    g_idle_add(deliver_peer_ask,
               new PeerAskResult{app, error.empty(), peer, answer, error});
  }).detach();
}

void start_poll(App* app);

struct ComputeAction {
  App* app;
  bool ok;
  std::string message;
};

gboolean deliver_compute_action(gpointer raw) {
  auto* result = static_cast<ComputeAction*>(raw);
  if (!result->ok) {
    show_error(result->app, result->message);
  } else {
    set_status(result->app, result->message);
  }
  delete result;
  return G_SOURCE_REMOVE;
}

void start_compute_action(App* app, const std::string& selected) {
  if (app == nullptr || selected.empty() || app->chat_busy.load()) return;
  set_status(app, selected == "auto" ? "Connecting to LAN compute pool..."
                                      : "Connecting to " + selected + "...");
  std::thread([app, selected]() {
    std::string error;
    app->client->use_compute(selected, &error);
    auto* payload = new ComputeAction{
        app, error.empty(),
        error.empty()
            ? (selected == "auto" ? std::string("LAN compute pool route active")
                                   : std::string("Peer compute route active"))
            : error};
    g_idle_add(deliver_compute_action, payload);
  }).detach();
}

void apply_state(App* app, const Json& state, const Json& peers,
                 const Json& compute, const Json& model, const Json& history,
                 const Json& sessions, const std::string& error) {
  if (state.is_object()) {
    app->model_name = text(state, "model", "no model");
    const std::string sandbox = text(state["sandbox"], "label",
                                     text(state, "mode", "full"));
    const std::string policy = text(state["sandbox"], "approval_policy", "never");
    set_status(app, sandbox + " · approvals " + policy + " · " +
                        app->model_name);
    std::vector<PanelLine> activity_lines;
    activity_lines.push_back({"section", "Recent"});
    for (const Json& event : state["events"].items()) {
      if (event.is_string()) {
        activity_lines.push_back({"bullet", event.as_string()});
      }
    }
    if (activity_lines.size() == 1) {
      activity_lines.push_back({"body", "No activity yet."});
    }
    set_panel_lines(app->activity, activity_lines);

    std::vector<PanelLine> tool_lines;
    tool_lines.push_back(
        {"section", std::to_string(static_cast<unsigned long long>(
                            state["tools"].items().size())) +
                        " registered"});
    for (const Json& tool : state["tools"].items()) {
      if (!tool.is_object()) continue;
      tool_lines.push_back({"item", text(tool, "name")});
      const std::string description = text(tool, "description");
      if (!description.empty()) {
        tool_lines.push_back({"body", description});
      }
    }
    if (tool_lines.size() == 1) {
      tool_lines.push_back({"body", "No tools registered."});
    }
    set_panel_lines(app->tools, tool_lines);

    std::vector<PanelLine> summary;
    summary.push_back(
        {"body", "Your workspace is online. The harness runs on this "
                  "machine. Files, tools and session stay local."});
    summary.push_back({"section", "Session"});
    summary.push_back({"caption", "Messages"});
    summary.push_back(
        {"value", std::to_string(static_cast<long long>(
                       state["context"]["messages"].as_number(0)))});
    summary.push_back({"caption", "Context"});
    summary.push_back(
        {"value", std::to_string(static_cast<long long>(
                       state["context"]["chars"].as_number(0))) +
                      " / " +
                      std::to_string(static_cast<long long>(
                          state["context"]["limit"].as_number(0)))});
    summary.push_back({"caption", "Steps"});
    summary.push_back(
        {"value", std::to_string(static_cast<long long>(
                       state["usage"]["steps"].as_number(0)))});
    set_panel_lines(app->workspace, summary);
  } else if (!error.empty()) {
    set_status(app, "Backend error: " + error, true);
  }

  std::vector<PanelLine> compute_lines;
  compute_lines.push_back({"section", "LAN compute"});
  if (compute.is_object()) {
    const std::string route = text(compute, "route");
    app->route_active = !route.empty();
    compute_lines.push_back({"section", "This machine"});
    compute_lines.push_back({"caption", "Local model"});
    compute_lines.push_back(
        {"value", compute["enabled"].as_bool(false)
                       ? "Shared"
                       : "Not shared"});
    compute_lines.push_back(
        {"body", compute["enabled"].as_bool(false)
                     ? "Ready for peer requests · " + text(compute, "model")
                     : "Start this node with --share-compute and "
                       "--local-model"});
    compute_lines.push_back({"caption", "State"});
    compute_lines.push_back(
        {"value", compute["busy"].as_bool(false) ? "Busy" : "Ready"});
    compute_lines.push_back({"section", "Peer compute"});
    compute_lines.push_back(
        {"body", route.empty() ? "Using the configured provider."
                                : "Active route: " + route});
    compute_lines.push_back(
        {"body", "Peer compute uses only the other node's model. Files, "
                  "tools and session content stay on each machine."});
  } else {
    compute_lines.push_back({"body", "Compute status unavailable."});
  }
  set_panel_lines(app->compute_text, compute_lines);

  std::vector<PanelLine> model_lines;
  model_lines.push_back({"section", "Provider"});
  if (model.is_object()) {
    model_lines.push_back({"caption", "Model"});
    model_lines.push_back(
        {"value", text(model["current"], "model", app->model_name)});
    model_lines.push_back({"caption", "Endpoint"});
    model_lines.push_back(
        {"body", text(model["current"], "base_url", "configured provider")});
    model_lines.push_back({"caption", "Route"});
    model_lines.push_back(
        {"value", text(model["current"], "compute_peer").empty()
                      ? "Local provider"
                      : text(model["current"], "compute_peer")});
    if (model["previous"].is_object()) {
      model_lines.push_back({"caption", "Configured provider"});
      model_lines.push_back(
          {"value", text(model["previous"], "model", "unknown")});
    }
  } else {
    model_lines.push_back({"body", "Loading…"});
  }
  model_lines.push_back({"section", "Tips"});
  model_lines.push_back(
      {"body", "Change these in the sidebar pickers. They apply to the "
                "next turn. The endpoint is set in the configuration file. "
                "The native app never sends a provider key to a peer."});
  set_panel_lines(app->model_text, model_lines);

  clear_children(app->peers_box);
  if (peers.is_object() && peers["peers"].is_array()) {
    const bool any = !ps5h::desktop_peer_names(peers).empty();
    const std::vector<std::string> compute_choices =
        ps5h::desktop_compute_peer_names(peers);
    const bool any_compute = compute_choices.size() > 1;
    const bool compute_ready = ps5h::desktop_compute_peer_ready(peers);
    if (!compute_choices.empty()) {
      GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
      GtkWidget* label = gtk_label_new(
          compute_ready
              ? "Auto (LAN pool)\nUse any reachable shared peer; retry another if busy"
              : "Auto (LAN pool)\nNo reachable shared compute peer yet");
      gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
      gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);
      gtk_box_pack_start(GTK_BOX(row), label, TRUE, TRUE, 0);
      GtkWidget* use = gtk_button_new_with_label("Use auto");
      gtk_widget_set_sensitive(use, compute_ready);
      g_signal_connect(use, "clicked",
                       G_CALLBACK(+[](GtkButton*, gpointer data) {
                         start_compute_action(static_cast<App*>(data), "auto");
                       }),
                       app);
      gtk_box_pack_start(GTK_BOX(row), use, FALSE, FALSE, 0);
      gtk_box_pack_start(GTK_BOX(app->peers_box), row, FALSE, FALSE, 2);
    }
    for (const Json& peer : peers["peers"].items()) {
      const std::string name = text(peer, "name", "peer");
      GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
      std::string summary = name + "\n" + text(peer, "origin", "LAN") + " · " +
                            (peer["reachable"].as_bool(false) ? "ready" : "offline");
      if (peer["compute"].as_bool(false)) {
        summary += " · compute";
        if (!text(peer, "compute_model").empty()) {
          summary += " " + text(peer, "compute_model");
        }
      }
      GtkWidget* label = gtk_label_new(summary.c_str());
      gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
      gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);
      gtk_box_pack_start(GTK_BOX(row), label, TRUE, TRUE, 0);
      if (peer["compute"].as_bool(false)) {
        GtkWidget* use = gtk_button_new_with_label("Use");
        gtk_widget_set_sensitive(
            use, compute_ready && peer["reachable"].as_bool(false));
        g_signal_connect(use, "clicked",
                         G_CALLBACK(+[](GtkButton* button, gpointer data) {
                           const char* peer_name =
                               static_cast<const char*>(g_object_get_data(
                                   G_OBJECT(button), "peer-name"));
                           if (peer_name != nullptr) {
                             start_compute_action(static_cast<App*>(data),
                                                  std::string(peer_name));
                           }
                         }),
                         app);
        g_object_set_data_full(G_OBJECT(use), "peer-name",
                               g_strdup(name.c_str()), g_free);
        gtk_box_pack_start(GTK_BOX(row), use, FALSE, FALSE, 0);
      }
      gtk_box_pack_start(GTK_BOX(app->peers_box), row, FALSE, FALSE, 2);
    }
    if (any && !any_compute) {
      GtkWidget* hint = gtk_label_new(
          "No peer advertises shared compute yet. Start the other node with "
          "--share-compute and --local-model, then refresh.");
      gtk_label_set_xalign(GTK_LABEL(hint), 0.0f);
      gtk_label_set_line_wrap(GTK_LABEL(hint), TRUE);
      gtk_box_pack_start(GTK_BOX(app->peers_box), hint, FALSE, FALSE, 2);
    }
    if (!any) {
      gtk_box_pack_start(
          GTK_BOX(app->peers_box),
          gtk_label_new("No peer sessions are configured."), FALSE, FALSE, 2);
    }
  } else {
    gtk_box_pack_start(GTK_BOX(app->peers_box),
                       gtk_label_new("Peer status unavailable."), FALSE, FALSE, 2);
  }
  if (app->history_box != nullptr) {
    clear_children(app->history_box);
    const auto rows = ps5h::desktop_session_rows(sessions);
    if (rows.empty()) {
      GtkWidget* empty = gtk_label_new("No saved conversations");
      gtk_label_set_xalign(GTK_LABEL(empty), 0.0f);
      gtk_widget_set_margin_start(empty, 2);
      gtk_style_context_add_class(gtk_widget_get_style_context(empty),
                                  "dim");
      gtk_box_pack_start(GTK_BOX(app->history_box), empty, FALSE, FALSE, 0);
    } else {
      for (const auto& row : rows) {
        GtkWidget* button = gtk_button_new();
        gtk_style_context_add_class(gtk_widget_get_style_context(button),
                                    "history-row");
        if (row.active) {
          gtk_style_context_add_class(gtk_widget_get_style_context(button),
                                      "active");
        }
        g_object_set_data_full(G_OBJECT(button), "session-id",
                               g_strdup(row.id.c_str()), g_free);
        GtkWidget* lines = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
        GtkWidget* name = gtk_label_new(
            row.title.empty() ? row.id.c_str() : row.title.c_str());
        gtk_label_set_xalign(GTK_LABEL(name), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
        gtk_style_context_add_class(gtk_widget_get_style_context(name),
                                    "history-title");
        gtk_box_pack_start(GTK_BOX(lines), name, FALSE, FALSE, 0);
        GtkWidget* meta = gtk_label_new(
            ps5h::desktop_session_meta(row).c_str());
        gtk_label_set_xalign(GTK_LABEL(meta), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(meta), PANGO_ELLIPSIZE_END);
        gtk_style_context_add_class(gtk_widget_get_style_context(meta),
                                    "history-meta");
        gtk_box_pack_start(GTK_BOX(lines), meta, FALSE, FALSE, 0);
        gtk_container_add(GTK_CONTAINER(button), lines);
        g_signal_connect(button, "clicked",
                         G_CALLBACK(+[](GtkButton* clicked, gpointer data) {
                           App* app = static_cast<App*>(data);
                           const char* id = static_cast<const char*>(
                               g_object_get_data(G_OBJECT(clicked),
                                                 "session-id"));
                           if (app == nullptr || id == nullptr ||
                               app->chat_busy.load()) {
                             return;
                           }
                           const std::string session_id(id);
                           set_status(app, "Opening session…");
                           std::thread([app, session_id]() {
                             std::string error;
                             app->client->open_session(session_id, &error);
                             g_idle_add(+[](gpointer raw) -> gboolean {
                               App* app = static_cast<App*>(raw);
                               set_status(app, "Connected to local harness");
                               start_poll(app);
                               return G_SOURCE_REMOVE;
                             }, app);
                           }).detach();
                         }),
                         app);
        gtk_box_pack_start(GTK_BOX(app->history_box), button, FALSE, FALSE, 0);
      }
    }
    gtk_widget_show_all(app->history_box);
  }
  if (app->model_combo != nullptr && app->effort_combo != nullptr &&
      app->reasoning_combo != nullptr) {
    const ps5h::DesktopModelState current =
        ps5h::desktop_model_state(model, state);
    app->model_state = current;
    const auto choices = ps5h::desktop_model_choices(model, state);
    const auto effort = ps5h::desktop_effort_choices(current);
    int effort_index = ps5h::desktop_effort_index(current);
    if (effort_index < 0 ||
        effort_index >= static_cast<int>(effort.size())) {
      effort_index = 0;
    }
    int reasoning_index = ps5h::desktop_reasoning_index(
        current.reasoning_effort);
    if (reasoning_index < 0 ||
        reasoning_index >= ps5h::kDesktopReasoningCount) {
      reasoning_index = 0;
    }
    const std::string key = ps5h::desktop_model_choice_key(choices) + "|" +
                            current.reasoning_effort + "|" +
                            std::to_string(current.max_tokens);
    if (key != app->pickers_key) {
      app->updating_pickers = true;
      app->model_choices = choices;
      gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(app->model_combo));
      for (const auto& choice : choices) {
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app->model_combo),
                                       choice.label.c_str());
      }
      gtk_combo_box_set_active(GTK_COMBO_BOX(app->model_combo), 0);
      gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(app->effort_combo));
      for (const auto& item : effort) {
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app->effort_combo),
                                       item.label.c_str());
      }
      gtk_combo_box_set_active(GTK_COMBO_BOX(app->effort_combo), effort_index);
      gtk_combo_box_text_remove_all(
          GTK_COMBO_BOX_TEXT(app->reasoning_combo));
      for (int i = 0; i < ps5h::kDesktopReasoningCount; ++i) {
        gtk_combo_box_text_append_text(
            GTK_COMBO_BOX_TEXT(app->reasoning_combo),
            ps5h::kDesktopReasoningLabels[i]);
      }
      gtk_combo_box_set_active(GTK_COMBO_BOX(app->reasoning_combo),
                               reasoning_index);
      app->pickers_key = key;
      app->updating_pickers = false;
    }
  }
  if (history.is_object() && !app->chat_busy.load()) {
    render_transcript(app, history);
  }
  if (app->peer_target != nullptr) {
    bool any_peer = false;
    std::string current;
    const gchar* active =
        gtk_combo_box_get_active_id(GTK_COMBO_BOX(app->peer_target));
    if (active != nullptr) current = active;
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(app->peer_target));
    if (peers.is_object() && peers["peers"].is_array()) {
      for (const Json& peer : peers["peers"].items()) {
        const std::string name = text(peer, "name");
        if (name.empty()) continue;
        const std::string label =
            name + (peer["reachable"].as_bool(false) ? "" : " (offline)");
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(app->peer_target),
                                  name.c_str(), label.c_str());
        any_peer = true;
      }
    }
    if (any_peer) {
      if (!current.empty()) {
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(app->peer_target),
                                    current.c_str());
      }
      if (gtk_combo_box_get_active(GTK_COMBO_BOX(app->peer_target)) < 0) {
        gtk_combo_box_set_active(GTK_COMBO_BOX(app->peer_target), 0);
      }
    }
    gtk_widget_set_sensitive(app->peer_target, any_peer);
    gtk_widget_set_sensitive(app->peer_task, any_peer);
    gtk_widget_set_sensitive(app->peer_send,
                             any_peer && !app->peer_busy.load());
  }
  gtk_widget_show_all(app->peers_box);
  maybe_prompt_approval(app, state);
}

void start_poll(App* app);

struct PollResult {
  App* app;
  Json state;
  Json peers;
  Json compute;
  Json model;
  Json history;
  Json sessions;
  std::string error;
};

gboolean deliver_poll(gpointer raw) {
  auto* result = static_cast<PollResult*>(raw);
  result->app->state_busy.store(false);
  apply_state(result->app, result->state, result->peers, result->compute,
              result->model, result->history, result->sessions, result->error);
  delete result;
  return G_SOURCE_REMOVE;
}

void start_poll(App* app) {
  if (app->state_busy.exchange(true)) return;
  std::thread([app]() {
    auto* result = new PollResult{app, Json(), Json(), Json(), Json(), Json(),
                                  Json(), std::string()};
    std::string first_error;
    std::string part_error;
    result->state = app->client->state(&part_error);
    if (!part_error.empty()) first_error = part_error;
    result->peers = app->client->peers(&part_error);
    if (!part_error.empty() && first_error.empty()) first_error = part_error;
    result->compute = app->client->compute(&part_error);
    if (!part_error.empty() && first_error.empty()) first_error = part_error;
    result->model = app->client->model(&part_error);
    if (!part_error.empty() && first_error.empty()) first_error = part_error;
    result->history = app->client->get("/api/history", &part_error);
    if (!part_error.empty() && first_error.empty()) first_error = part_error;
    result->sessions = app->client->get("/api/sessions", &part_error);
    if (!part_error.empty() && first_error.empty()) first_error = part_error;
    result->error = first_error;
    g_idle_add(deliver_poll, result);
  }).detach();
}

gboolean poll_tick(gpointer data) {
  start_poll(static_cast<App*>(data));
  return G_SOURCE_CONTINUE;
}

struct ChatResult {
  App* app;
  bool ok;
  bool streamed;
  std::string answer;
  std::string error;
};

struct ChatDelta {
  App* app;
  std::string text;
};

gboolean deliver_delta(gpointer raw) {
  auto* delta = static_cast<ChatDelta*>(raw);
  append_view(delta->app->transcript, delta->text);
  delete delta;
  return G_SOURCE_REMOVE;
}

gboolean deliver_chat(gpointer raw) {
  auto* result = static_cast<ChatResult*>(raw);
  App* app = result->app;
  if (result->ok) {
    if (!result->streamed) append_view(app->transcript, result->answer);
    set_status(app, "Connected to local harness");
  } else {
    if (!result->streamed) {
      GtkTextBuffer* buffer =
          gtk_text_view_get_buffer(GTK_TEXT_VIEW(app->transcript));
      GtkTextIter end{};
      gtk_text_buffer_get_end_iter(buffer, &end);
      GtkTextIter start = end;
      if (gtk_text_buffer_get_char_count(buffer) >= 8) {
        gtk_text_iter_backward_chars(&start, 8);
        char* tail = gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
        const bool is_harness = tail != nullptr &&
                                std::strcmp(tail, "Harness\n") == 0;
        g_free(tail);
        if (is_harness) gtk_text_buffer_delete(buffer, &start, &end);
      }
    }
    append_message(app, "Error", result->error);
    set_status(app, "Turn failed: " + result->error, true);
  }
  app->chat_busy.store(false);
  gtk_widget_set_sensitive(app->send, TRUE);
  gtk_widget_set_sensitive(app->cancel, FALSE);
  gtk_widget_set_sensitive(app->entry, TRUE);
  start_poll(app);
  delete result;
  return G_SOURCE_REMOVE;
}

void send_message(App* app) {
  if (app->chat_busy.exchange(true)) return;
  const std::string message =
      gtk_entry_get_text(GTK_ENTRY(app->entry)) == nullptr
          ? std::string()
          : std::string(gtk_entry_get_text(GTK_ENTRY(app->entry)));
  if (message.empty()) {
    app->chat_busy.store(false);
    return;
  }
  gtk_entry_set_text(GTK_ENTRY(app->entry), "");
  gtk_widget_set_sensitive(app->send, FALSE);
  gtk_widget_set_sensitive(app->cancel, TRUE);
  gtk_widget_set_sensitive(app->entry, FALSE);
  GtkTextBuffer* transcript_buffer =
      gtk_text_view_get_buffer(GTK_TEXT_VIEW(app->transcript));
  GtkTextIter transcript_end{};
  gtk_text_buffer_get_end_iter(transcript_buffer, &transcript_end);
  if (gtk_text_buffer_get_char_count(transcript_buffer) > 0) {
    gtk_text_buffer_insert(transcript_buffer, &transcript_end, "\n\n", -1);
  }
  insert_role_block(transcript_buffer, "You", message);
  gtk_text_buffer_get_end_iter(transcript_buffer, &transcript_end);
  gtk_text_buffer_insert(transcript_buffer, &transcript_end, "\n\n", -1);
  insert_role_block(transcript_buffer, "Harness", "");
  scroll_transcript_end(app);
  set_status(app, "Harness is working...");
  auto streamed = std::make_shared<std::atomic<bool>>(false);
  std::thread([app, message, streamed]() {
    std::string error;
    Json response = app->client->chat_stream(
        message,
        [app, streamed](const std::string& delta) {
          streamed->store(true);
          g_idle_add(deliver_delta, new ChatDelta{app, delta});
        },
        &error);
    auto* result = new ChatResult{app, error.empty() && response["ok"].as_bool(false),
                                  streamed->load(), response["answer"].as_string(), error};
    if (!result->ok && result->error.empty()) {
      result->error = response["error"].as_string("the turn did not complete");
    }
    g_idle_add(deliver_chat, result);
  }).detach();
}

struct ActionResult {
  App* app;
  bool ok;
  std::string message;
};

gboolean deliver_action(gpointer raw) {
  auto* result = static_cast<ActionResult*>(raw);
  if (!result->ok) show_error(result->app, result->message);
  start_poll(result->app);
  delete result;
  return G_SOURCE_REMOVE;
}

void run_reset(App* app) {
  if (app->chat_busy.exchange(true)) return;
  set_status(app, "Starting a new session...");
  std::thread([app]() {
    std::string error;
    app->client->reset(&error);
    auto* result = new ActionResult{app, error.empty(),
                                    error.empty() ? "Session cleared" : error};
    if (result->ok) {
      g_idle_add(+[](gpointer raw) -> gboolean {
        auto* value = static_cast<ActionResult*>(raw);
        GtkTextBuffer* buffer = gtk_text_view_get_buffer(
            GTK_TEXT_VIEW(value->app->transcript));
        gtk_text_buffer_set_text(buffer, "", -1);
        insert_role_block(buffer, "Harness",
                          "New session. The workspace is ready.");
        scroll_transcript_end(value->app);
        set_status(value->app, "Connected to local harness");
        value->app->chat_busy.store(false);
        gtk_widget_set_sensitive(value->app->send, TRUE);
        gtk_widget_set_sensitive(value->app->entry, TRUE);
        start_poll(value->app);
        delete value;
        return G_SOURCE_REMOVE;
      }, result);
    } else {
      g_idle_add(+[](gpointer raw) -> gboolean {
        auto* value = static_cast<ActionResult*>(raw);
        show_error(value->app, value->message);
        value->app->chat_busy.store(false);
        gtk_widget_set_sensitive(value->app->send, TRUE);
        gtk_widget_set_sensitive(value->app->entry, TRUE);
        delete value;
        return G_SOURCE_REMOVE;
      }, result);
    }
  }).detach();
}

void run_fork(App* app) {
  set_status(app, "Forking the session...");
  std::thread([app]() {
    std::string error;
    const Json reply = app->client->fork_session(&error);
    auto* result = new ActionResult{
        app, error.empty(),
        error.empty() ? "Forked session " + text(reply, "id") : error};
    g_idle_add(deliver_action, result);
  }).detach();
}

void run_checkpoint(App* app) {
  set_status(app, "Saving a checkpoint...");
  std::thread([app]() {
    std::string error;
    const Json reply = app->client->checkpoint(&error);
    auto* result = new ActionResult{
        app, error.empty(),
        error.empty() ? "Checkpoint " + text(reply, "id") : error};
    g_idle_add(deliver_action, result);
  }).detach();
}

void run_stop_compute(App* app) {
  set_status(app, "Returning to the configured provider...");
  std::thread([app]() {
    std::string error;
    app->client->stop_compute(&error);
    auto* result = new ActionResult{app, error.empty(), error};
    g_idle_add(deliver_action, result);
  }).detach();
}

GtkWidget* button(const char* label) {
  GtkWidget* item = gtk_button_new_with_label(label);
  gtk_widget_set_size_request(item, -1, 30);
  gtk_style_context_add_class(gtk_widget_get_style_context(item), "ghost");
  return item;
}

void select_panel(App* app, int page) {
  if (page < 0 || page > 4) return;
  app->current_page = page;
  if (app->notebook != nullptr) {
    gtk_notebook_set_current_page(GTK_NOTEBOOK(app->notebook), page);
  }
  const char* titles[] = {"Workspace", "Activity", "Tools", "LAN compute",
                          "Model"};
  if (app->inspector_title != nullptr) {
    gtk_label_set_text(GTK_LABEL(app->inspector_title), titles[page]);
  }
  for (int i = 0; i < 5; ++i) {
    if (app->nav_buttons[i] == nullptr) continue;
    GtkStyleContext* context =
        gtk_widget_get_style_context(app->nav_buttons[i]);
    if (i == page) {
      gtk_style_context_add_class(context, "active");
    } else {
      gtk_style_context_remove_class(context, "active");
    }
  }
}

std::string executable_dir() {
  char* resolved = g_file_read_link("/proc/self/exe", nullptr);
  if (resolved == nullptr) return std::string();
  std::string path(resolved);
  g_free(resolved);
  const std::size_t slash = path.find_last_of('/');
  return slash == std::string::npos ? std::string() : path.substr(0, slash);
}

void add_accelerators(App* app) {
  GtkAccelGroup* accel = gtk_accel_group_new();
  gtk_accel_group_connect(
      accel, GDK_KEY_Return, GDK_CONTROL_MASK, GTK_ACCEL_VISIBLE,
      g_cclosure_new(G_CALLBACK(+[](GtkAccelGroup*, GObject*, guint,
                                    GdkModifierType, gpointer data) -> gboolean {
                        send_message(static_cast<App*>(data));
                        return TRUE;
                      }), app, nullptr));
  gtk_accel_group_connect(
      accel, GDK_KEY_n, GDK_CONTROL_MASK, GTK_ACCEL_VISIBLE,
      g_cclosure_new(G_CALLBACK(+[](GtkAccelGroup*, GObject*, guint,
                                    GdkModifierType, gpointer data) -> gboolean {
                        run_reset(static_cast<App*>(data));
                        return TRUE;
                      }), app, nullptr));
  gtk_accel_group_connect(
      accel, GDK_KEY_r, GDK_CONTROL_MASK, GTK_ACCEL_VISIBLE,
      g_cclosure_new(G_CALLBACK(+[](GtkAccelGroup*, GObject*, guint,
                                    GdkModifierType, gpointer data) -> gboolean {
                        start_poll(static_cast<App*>(data));
                        return TRUE;
                      }), app, nullptr));
  gtk_accel_group_connect(
      accel, GDK_KEY_q, GDK_CONTROL_MASK, GTK_ACCEL_VISIBLE,
      g_cclosure_new(G_CALLBACK(+[](GtkAccelGroup*, GObject*, guint,
                                    GdkModifierType, gpointer data) -> gboolean {
                        gtk_widget_destroy(static_cast<App*>(data)->window);
                        return TRUE;
                      }), app, nullptr));
  gtk_window_add_accel_group(GTK_WINDOW(app->window), accel);
  g_object_unref(accel);
}

struct ModelApplyResult {
  App* app;
  bool ok;
  std::string message;
};

gboolean deliver_model_apply(gpointer raw) {
  auto* result = static_cast<ModelApplyResult*>(raw);
  if (!result->ok) {
    set_status(result->app, result->message, true);
  } else {
    set_status(result->app, "Connected to local harness");
    start_poll(result->app);
  }
  delete result;
  return G_SOURCE_REMOVE;
}

void apply_model_fields(App* app, const Json& body) {
  set_status(app, "Updating model…");
  std::thread([app, body]() {
    std::string error;
    const Json reply = app->client->apply_model(body, &error);
    auto* result = new ModelApplyResult{
        app, error.empty() && reply["ok"].as_bool(true),
        error.empty() ? reply["error"].as_string("the model did not change")
                      : error};
    g_idle_add(deliver_model_apply, result);
  }).detach();
}

void build_ui(App* app) {
  app->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
  gtk_window_set_title(GTK_WINDOW(app->window), "PS5 Harness");
  gtk_window_set_default_size(GTK_WINDOW(app->window), 1280, 800);
  gtk_window_set_position(GTK_WINDOW(app->window), GTK_WIN_POS_CENTER);
  G_GNUC_BEGIN_IGNORE_DEPRECATIONS
  gtk_window_set_wmclass(GTK_WINDOW(app->window), "ps5h-desktop",
                         "ps5h-desktop");
  G_GNUC_END_IGNORE_DEPRECATIONS
  const std::string app_dir = executable_dir();
  if (!app_dir.empty()) {
    const std::string icon = app_dir + "/ps5h-desktop.svg";
    if (g_file_test(icon.c_str(), G_FILE_TEST_EXISTS)) {
      gtk_window_set_icon_from_file(GTK_WINDOW(app->window), icon.c_str(),
                                    nullptr);
    }
  }
  g_signal_connect(app->window, "destroy", G_CALLBACK(+[](GtkWidget*, gpointer data) {
    App* app = static_cast<App*>(data);
    app->client->shutdown();
    gtk_main_quit();
  }), app);

  GtkWidget* root = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_container_add(GTK_CONTAINER(app->window), root);

  GtkWidget* sidebar = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
  gtk_widget_set_name(sidebar, "sidebar");
  gtk_widget_set_size_request(sidebar, 236, -1);
  gtk_box_pack_start(GTK_BOX(root), sidebar, FALSE, FALSE, 0);

  GtkWidget* brand_text = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
  GtkWidget* brand = gtk_label_new("PS5 Harness");
  gtk_label_set_xalign(GTK_LABEL(brand), 0.0f);
  gtk_style_context_add_class(gtk_widget_get_style_context(brand), "brand");
  gtk_box_pack_start(GTK_BOX(brand_text), brand, FALSE, FALSE, 0);
  GtkWidget* sub = gtk_label_new("Desktop workspace");
  gtk_label_set_xalign(GTK_LABEL(sub), 0.0f);
  gtk_style_context_add_class(gtk_widget_get_style_context(sub), "dim");
  gtk_box_pack_start(GTK_BOX(brand_text), sub, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(sidebar), brand_text, FALSE, FALSE, 0);

  GtkWidget* new_session = gtk_button_new_with_label("New session");
  gtk_widget_set_name(new_session, "new-session");
  gtk_widget_set_margin_top(new_session, 18);
  g_signal_connect(new_session, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
    run_reset(static_cast<App*>(data));
  }), app);
  gtk_box_pack_start(GTK_BOX(sidebar), new_session, FALSE, FALSE, 0);

  GtkWidget* section = gtk_label_new("History");
  gtk_label_set_xalign(GTK_LABEL(section), 0.0f);
  gtk_widget_set_margin_top(section, 22);
  gtk_widget_set_margin_start(section, 2);
  gtk_widget_set_margin_bottom(section, 2);
  gtk_style_context_add_class(gtk_widget_get_style_context(section),
                              "section");
  gtk_box_pack_start(GTK_BOX(sidebar), section, FALSE, FALSE, 0);

  app->history_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_name(app->history_box, "history-list");
  gtk_box_pack_start(GTK_BOX(sidebar), app->history_box, FALSE, FALSE, 0);

  GtkWidget* nav_section = gtk_label_new("Inspector");
  gtk_label_set_xalign(GTK_LABEL(nav_section), 0.0f);
  gtk_widget_set_margin_top(nav_section, 16);
  gtk_widget_set_margin_start(nav_section, 2);
  gtk_widget_set_margin_bottom(nav_section, 2);
  gtk_style_context_add_class(gtk_widget_get_style_context(nav_section),
                              "section");
  gtk_box_pack_start(GTK_BOX(sidebar), nav_section, FALSE, FALSE, 0);

  const char* nav_labels[] = {"Workspace", "Activity", "Tools", "Compute",
                              "Model"};
  for (int i = 0; i < 5; ++i) {
    GtkWidget* nav_button = gtk_button_new_with_label(nav_labels[i]);
    GtkWidget* nav_label = gtk_bin_get_child(GTK_BIN(nav_button));
    if (GTK_IS_LABEL(nav_label)) {
      gtk_label_set_xalign(GTK_LABEL(nav_label), 0.0f);
      gtk_widget_set_hexpand(nav_label, TRUE);
    }
    gtk_style_context_add_class(gtk_widget_get_style_context(nav_button),
                                "nav");
    gtk_widget_set_size_request(nav_button, -1, 34);
    g_object_set_data(G_OBJECT(nav_button), "page", GINT_TO_POINTER(i));
    g_signal_connect(nav_button, "clicked",
                     G_CALLBACK(+[](GtkButton* clicked, gpointer data) {
                       App* app = static_cast<App*>(data);
                       const int page = GPOINTER_TO_INT(g_object_get_data(
                           G_OBJECT(clicked), "page"));
                       select_panel(app, page);
                     }),
                     app);
    app->nav_buttons[i] = nav_button;
    gtk_box_pack_start(GTK_BOX(sidebar), nav_button, FALSE, FALSE, 0);
  }

  auto add_picker = [&](const char* caption, GtkWidget* combo,
                        int top_margin) {
    GtkWidget* label = gtk_label_new(caption);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_widget_set_margin_top(label, top_margin);
    gtk_widget_set_margin_start(label, 2);
    gtk_style_context_add_class(gtk_widget_get_style_context(label),
                                "picker-label");
    gtk_box_pack_start(GTK_BOX(sidebar), label, FALSE, FALSE, 0);
    gtk_widget_set_size_request(combo, -1, 32);
    gtk_box_pack_start(GTK_BOX(sidebar), combo, FALSE, FALSE, 0);
  };
  app->model_combo = gtk_combo_box_text_new();
  add_picker("Model", app->model_combo, 16);
  g_signal_connect(app->model_combo, "changed",
                   G_CALLBACK(+[](GtkComboBox* box, gpointer data) {
                     App* app = static_cast<App*>(data);
                     if (app->updating_pickers) return;
                     const int index = gtk_combo_box_get_active(box);
                     if (index < 0 ||
                         index >= static_cast<int>(app->model_choices.size())) {
                       return;
                     }
                     apply_model_fields(
                         app, ps5h::desktop_model_choice_body(
                                  app->model_choices[index], app->model_state));
                   }),
                   app);
  app->effort_combo = gtk_combo_box_text_new();
  add_picker("Effort", app->effort_combo, 10);
  g_signal_connect(app->effort_combo, "changed",
                   G_CALLBACK(+[](GtkComboBox* box, gpointer data) {
                     App* app = static_cast<App*>(data);
                     if (app->updating_pickers) return;
                     bool ok = false;
                     const Json body = ps5h::desktop_effort_body(
                         app->model_state, gtk_combo_box_get_active(box), &ok);
                     if (ok) apply_model_fields(app, body);
                   }),
                   app);
  app->reasoning_combo = gtk_combo_box_text_new();
  add_picker("Reasoning", app->reasoning_combo, 10);
  g_signal_connect(app->reasoning_combo, "changed",
                   G_CALLBACK(+[](GtkComboBox* box, gpointer data) {
                     App* app = static_cast<App*>(data);
                     if (app->updating_pickers) return;
                     bool ok = false;
                     const Json body = ps5h::desktop_reasoning_body(
                         gtk_combo_box_get_active(box), &ok);
                     if (ok) apply_model_fields(app, body);
                   }),
                   app);

  GtkWidget* foot = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_set_margin_top(foot, 8);
  GtkWidget* dot = gtk_label_new("●");
  gtk_style_context_add_class(gtk_widget_get_style_context(dot), "dot");
  gtk_box_pack_start(GTK_BOX(foot), dot, FALSE, FALSE, 0);
  GtkWidget* foot_label = gtk_label_new("Local harness");
  gtk_label_set_xalign(GTK_LABEL(foot_label), 0.0f);
  gtk_style_context_add_class(gtk_widget_get_style_context(foot_label),
                              "dim");
  gtk_box_pack_start(GTK_BOX(foot), foot_label, FALSE, FALSE, 0);
  gtk_box_pack_end(GTK_BOX(sidebar), foot, FALSE, FALSE, 0);

  GtkWidget* center = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_pack_start(GTK_BOX(root), center, TRUE, TRUE, 0);

  GtkWidget* header = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_name(header, "header");
  gtk_box_pack_start(GTK_BOX(center), header, FALSE, FALSE, 0);
  GtkWidget* title_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
  gtk_box_pack_start(GTK_BOX(header), title_row, FALSE, FALSE, 0);
  GtkWidget* title = gtk_label_new("Harness");
  gtk_label_set_xalign(GTK_LABEL(title), 0.0f);
  gtk_style_context_add_class(gtk_widget_get_style_context(title), "title");
  gtk_box_pack_start(GTK_BOX(title_row), title, FALSE, FALSE, 0);
  app->status = gtk_label_new("Starting...");
  gtk_label_set_xalign(GTK_LABEL(app->status), 1.0f);
  gtk_label_set_ellipsize(GTK_LABEL(app->status), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars(GTK_LABEL(app->status), 64);
  gtk_style_context_add_class(gtk_widget_get_style_context(app->status), "status");
  gtk_box_pack_end(GTK_BOX(title_row), app->status, FALSE, FALSE, 0);

  app->transcript = make_view(false);
  gtk_widget_set_name(app->transcript, "transcript");
  gtk_box_pack_start(GTK_BOX(center), make_scroll(app->transcript),
                     TRUE, TRUE, 0);

  GtkWidget* composer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_name(composer, "composer");
  gtk_box_pack_start(GTK_BOX(center), composer, FALSE, FALSE, 0);
  app->entry = gtk_entry_new();
  gtk_entry_set_placeholder_text(GTK_ENTRY(app->entry), "Send a message…");
  gtk_widget_set_size_request(app->entry, -1, 38);
  gtk_box_pack_start(GTK_BOX(composer), app->entry, TRUE, TRUE, 0);
  app->cancel = gtk_button_new_with_label("Stop");
  gtk_widget_set_name(app->cancel, "stop-turn");
  gtk_widget_set_size_request(app->cancel, 58, 36);
  gtk_widget_set_sensitive(app->cancel, FALSE);
  g_signal_connect(app->cancel, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
    auto* app = static_cast<App*>(data);
    std::thread([app]() {
      std::string error;
      app->client->cancel_chat(&error);
      if (!error.empty()) {
        struct CancelError { App* app; std::string message; };
        g_idle_add(+[](gpointer raw) -> gboolean {
          auto* failure = static_cast<CancelError*>(raw);
          set_status(failure->app, failure->message, true);
          delete failure;
          return G_SOURCE_REMOVE;
        }, new CancelError{app, error});
      }
    }).detach();
  }), app);
  gtk_box_pack_start(GTK_BOX(composer), app->cancel, FALSE, FALSE, 0);
  app->send = gtk_button_new_with_label("Send");
  gtk_widget_set_name(app->send, "send");
  gtk_widget_set_size_request(app->send, 74, 36);
  gtk_widget_set_can_default(app->send, TRUE);
  g_signal_connect(app->send, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
    send_message(static_cast<App*>(data));
  }), app);
  gtk_entry_set_activates_default(GTK_ENTRY(app->entry), TRUE);
  gtk_box_pack_start(GTK_BOX(composer), app->send, FALSE, FALSE, 0);

  GtkWidget* inspector = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_name(inspector, "inspector");
  gtk_widget_set_size_request(inspector, 312, -1);
  gtk_box_pack_start(GTK_BOX(root), inspector, FALSE, FALSE, 0);

  GtkWidget* inspector_header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_name(inspector_header, "inspector-header");
  app->inspector_title = gtk_label_new("Workspace");
  gtk_label_set_xalign(GTK_LABEL(app->inspector_title), 0.0f);
  gtk_widget_set_name(app->inspector_title, "inspector-title");
  gtk_box_pack_start(GTK_BOX(inspector_header), app->inspector_title, TRUE, TRUE,
                     0);
  GtkWidget* refresh = gtk_button_new_with_label("Refresh");
  gtk_widget_set_size_request(refresh, 66, 28);
  gtk_style_context_add_class(gtk_widget_get_style_context(refresh), "ghost");
  g_signal_connect(refresh, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
    start_poll(static_cast<App*>(data));
  }), app);
  gtk_box_pack_end(GTK_BOX(inspector_header), refresh, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(inspector), inspector_header, FALSE, FALSE, 0);

  app->notebook = gtk_notebook_new();
  gtk_notebook_set_show_tabs(GTK_NOTEBOOK(app->notebook), FALSE);
  gtk_notebook_set_show_border(GTK_NOTEBOOK(app->notebook), FALSE);
  gtk_notebook_set_scrollable(GTK_NOTEBOOK(app->notebook), FALSE);
  gtk_box_pack_start(GTK_BOX(inspector), app->notebook, TRUE, TRUE, 0);

  app->workspace = make_view(true);
  app->activity = make_view(true);
  app->tools = make_view(true);
  app->compute = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_set_name(app->compute, "compute-box");
  app->model = make_view(true);
  GtkWidget* model_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_set_name(model_box, "model-box");
  gtk_box_pack_start(GTK_BOX(model_box), app->model, TRUE, TRUE, 0);
  GtkWidget* return_button = gtk_button_new_with_label("Return to provider");
  g_signal_connect(return_button, "clicked",
                   G_CALLBACK(+[](GtkButton*, gpointer data) {
                     run_stop_compute(static_cast<App*>(data));
                   }),
                   app);
  gtk_box_pack_start(GTK_BOX(model_box), return_button, FALSE, FALSE, 0);

  app->compute_text = make_view(true);
  gtk_box_pack_start(GTK_BOX(app->compute), app->compute_text, FALSE, FALSE, 0);
  GtkWidget* ask_title = gtk_label_new("Peer sessions");
  gtk_label_set_xalign(GTK_LABEL(ask_title), 0.0f);
  gtk_style_context_add_class(gtk_widget_get_style_context(ask_title), "section");
  gtk_box_pack_start(GTK_BOX(app->compute), ask_title, FALSE, FALSE, 0);
  GtkWidget* ask_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  app->peer_target = gtk_combo_box_text_new();
  gtk_widget_set_size_request(app->peer_target, 104, -1);
  app->peer_task = gtk_entry_new();
  gtk_entry_set_placeholder_text(GTK_ENTRY(app->peer_task),
                                 "Task for this peer session");
  gtk_widget_set_hexpand(app->peer_task, TRUE);
  app->peer_send = gtk_button_new_with_label("Ask");
  g_signal_connect(app->peer_send, "clicked",
                   G_CALLBACK(+[](GtkButton*, gpointer data) {
                     send_peer_ask(static_cast<App*>(data));
                   }),
                   app);
  g_signal_connect(app->peer_task, "activate",
                   G_CALLBACK(+[](GtkEntry*, gpointer data) {
                     send_peer_ask(static_cast<App*>(data));
                   }),
                   app);
  gtk_box_pack_start(GTK_BOX(ask_row), app->peer_target, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(ask_row), app->peer_task, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(ask_row), app->peer_send, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(app->compute), ask_row, FALSE, FALSE, 0);
  app->peer_reply = gtk_label_new("");
  gtk_label_set_xalign(GTK_LABEL(app->peer_reply), 0.0f);
  gtk_label_set_line_wrap(GTK_LABEL(app->peer_reply), TRUE);
  gtk_label_set_selectable(GTK_LABEL(app->peer_reply), TRUE);
  gtk_box_pack_start(GTK_BOX(app->compute), app->peer_reply, FALSE, FALSE, 0);
  GtkWidget* peer_title = gtk_label_new("Peer compute");
  gtk_label_set_xalign(GTK_LABEL(peer_title), 0.0f);
  gtk_style_context_add_class(gtk_widget_get_style_context(peer_title), "section");
  gtk_box_pack_start(GTK_BOX(app->compute), peer_title, FALSE, FALSE, 0);
  app->peers_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
  gtk_box_pack_start(GTK_BOX(app->compute), app->peers_box, FALSE, FALSE, 0);
  GtkWidget* stop = gtk_button_new_with_label("Stop compute");
  g_signal_connect(stop, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
    run_stop_compute(static_cast<App*>(data));
  }), app);
  gtk_box_pack_start(GTK_BOX(app->compute), stop, FALSE, FALSE, 6);
  app->model_text = app->model;

  auto page_scroll = [](GtkWidget* child) {
    GtkWidget* scroll = make_scroll(child);
    gtk_widget_set_name(scroll, "panel-card");
    return scroll;
  };
  gtk_notebook_append_page(GTK_NOTEBOOK(app->notebook),
                           page_scroll(app->workspace),
                           gtk_label_new("Workspace"));
  gtk_notebook_append_page(GTK_NOTEBOOK(app->notebook),
                           page_scroll(app->activity),
                           gtk_label_new("Activity"));
  gtk_notebook_append_page(GTK_NOTEBOOK(app->notebook),
                           page_scroll(app->tools), gtk_label_new("Tools"));
  gtk_notebook_append_page(GTK_NOTEBOOK(app->notebook),
                           page_scroll(app->compute),
                           gtk_label_new("Compute"));
  gtk_notebook_append_page(GTK_NOTEBOOK(app->notebook),
                           page_scroll(model_box), gtk_label_new("Model"));

  GtkWidget* footer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_name(footer, "inspector-footer");
  GtkWidget* fork = button("Fork");
  g_signal_connect(fork, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
    run_fork(static_cast<App*>(data));
  }), app);
  gtk_box_pack_start(GTK_BOX(footer), fork, TRUE, TRUE, 0);
  GtkWidget* checkpoint = button("Checkpoint");
  g_signal_connect(checkpoint, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
    run_checkpoint(static_cast<App*>(data));
  }), app);
  gtk_box_pack_start(GTK_BOX(footer), checkpoint, TRUE, TRUE, 0);
  gtk_box_pack_end(GTK_BOX(inspector), footer, FALSE, FALSE, 0);

  GtkCssProvider* css = gtk_css_provider_new();
  const char* style =
      "* { font-family: -apple-system, 'Segoe UI', Cantarell, 'Noto Sans', sans-serif; }\n"
      "window { background-color: #060607; color: #eef4ff; }\n"
      "#sidebar { background-color: #09090a; border-right: 1px solid #18181a; "
      "padding: 22px 16px 16px 16px; }\n"
      "#header { padding: 20px 30px 16px 30px; border-bottom: 1px solid #18181a; }\n"
      "#inspector { background-color: #09090a; border-left: 1px solid #18181a; }\n"
      "#inspector-header { padding: 20px 20px 10px 20px; }\n"
      "#inspector-title { font-size: 17px; font-weight: 600; color: #eef4ff; }\n"
      "#panel-card { margin: 0; background-color: transparent; "
      "border: none; border-radius: 0; }\n"
      "#panel-card scrolledwindow, #panel-card textview, #panel-card viewport "
      "{ background-color: transparent; }\n"
      "#model-box { padding: 4px 0 2px 0; }\n"
      "#compute-box { padding: 8px 0 2px 0; }\n"
      "#inspector-footer { padding: 10px 20px 18px 20px; "
      "border-top: 1px solid #18181a; }\n"
      "notebook, notebook stack { background-color: transparent; }\n"
      "button { background-color: transparent; background-image: none; "
      "border: 1px solid transparent; border-radius: 6px; color: #9ea2aa; "
      "font-weight: 500; padding: 5px 10px; min-height: 26px; box-shadow: none; }\n"
      "button:hover { background-color: #161618; border-color: transparent; "
      "color: #eef4ff; }\n"
      "button:active { background-color: #101012; }\n"
      "button:disabled { background-color: transparent; border-color: transparent; "
      "color: #686c74; }\n"
      "button.ghost { background-color: transparent; border-color: transparent; "
      "color: #9ea2aa; }\n"
      "button.ghost:hover { background-color: #161618; color: #eef4ff; }\n"
      "#new-session { background-color: #eef4ff; border: none; color: #060607; "
      "font-weight: 600; min-height: 36px; padding: 5px 12px; border-radius: 6px; }\n"
      "#new-session:hover { background-color: #ffffff; color: #060607; }\n"
      "#sidebar button.nav { background-color: transparent; border: none; "
      "border-left: 2px solid transparent; color: #9ea2aa; "
      "padding: 7px 10px 7px 12px; border-radius: 5px; font-weight: 500; }\n"
      "#sidebar button.nav:hover { background-color: #121214; color: #eef4ff; }\n"
      "#sidebar button.nav.active { background-color: #10233c; "
      "border-left: 2px solid #eef4ff; color: #eef4ff; font-weight: 600; }\n"
      "button.history-row { background-color: transparent; border: none; "
      "border-radius: 5px; padding: 8px 9px; min-height: 0; }\n"
      "button.history-row:hover { background-color: #121214; }\n"
      "button.history-row.active { background-color: #10233c; }\n"
      "label.history-title { font-size: 12px; font-weight: 600; color: #eef4ff; }\n"
      "label.history-meta { font-size: 10px; color: #686c74; }\n"
      "label.brand { font-size: 15px; font-weight: 600; color: #eef4ff; }\n"
      "label.title { font-size: 22px; font-weight: 600; color: #eef4ff; }\n"
      "label.section { font-size: 11px; font-weight: 600; color: #9ea2aa; }\n"
      "label.picker-label { font-size: 10px; color: #686c74; }\n"
      "#sidebar combobox button { background-color: #0f0f10; "
      "background-image: none; border: 1px solid #242427; border-radius: 6px; "
      "box-shadow: none; color: #eef4ff; padding: 5px 10px; min-height: 20px; }\n"
      "#sidebar combobox button:hover { border-color: #34363b; }\n"
      "#sidebar combobox arrow { color: #9ea2aa; min-width: 12px; min-height: 12px; }\n"
      "#sidebar combobox cellview { color: #eef4ff; font-size: 12px; }\n"
      "label.dim { color: #686c74; font-size: 11px; }\n"
      "label.dot { color: #686c74; font-size: 9px; }\n"
      "label.status { color: #686c74; font-size: 11px; }\n"
      "label.status.error { color: #ee8a8a; }\n"
      "#transcript, #transcript text { background-color: #060607; "
      "color: #eef4ff; font-size: 14px; }\n"
      ".panel-text, .panel-text text { background-color: transparent; }\n"
      ".panel-text { font-size: 12px; color: #9ea2aa; }\n"
      "#composer { background-color: transparent; border: none; "
      "border-top: 1px solid #18181a; border-radius: 0; "
      "margin: 0 30px 20px 30px; padding: 14px 0 0 0; }\n"
      "#composer entry { background-color: #0f0f10; background-image: none; "
      "border: 1px solid #242427; border-radius: 6px; color: #eef4ff; "
      "padding: 8px 12px; min-height: 22px; box-shadow: none; }\n"
      "#composer entry:focus { border-color: #4a4d54; }\n"
      "#send { background-color: #eef4ff; border: 1px solid #eef4ff; "
      "color: #060607; font-weight: 600; min-height: 34px; padding: 5px 16px; "
      "border-radius: 6px; }\n"
      "#send:hover { background-color: #ffffff; border-color: #ffffff; "
      "color: #060607; }\n"
      "#send:disabled { background-color: #141416; border-color: #1c1c1f; "
      "color: #686c74; }\n"
      "#stop-turn { background-color: transparent; border: 1px solid transparent; "
      "color: #9ea2aa; min-height: 34px; padding: 0 12px; "
      "box-shadow: none; border-radius: 6px; }\n"
      "#stop-turn:hover { background-color: #161618; color: #eef4ff; }\n"
      "#stop-turn:disabled { background-color: transparent; color: #686c74; }\n"
      "scrolledwindow { border: 0; }\n"
      "scrollbar { background-color: transparent; border: none; }\n"
      "scrollbar slider { background-color: #2a2c31; border-radius: 4px; "
      "min-width: 5px; min-height: 5px; }\n";
  GError* css_error = nullptr;
  gtk_css_provider_load_from_data(css, style, -1, &css_error);
  if (css_error != nullptr) {
    std::fprintf(stderr, "gtk css: %s\n", css_error->message);
    g_error_free(css_error);
  }
  gtk_style_context_add_provider_for_screen(
      gdk_screen_get_default(), GTK_STYLE_PROVIDER(css),
      GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  g_object_unref(css);

  gtk_widget_show_all(app->window);
  gtk_widget_grab_default(app->send);
  select_panel(app, 0);
  add_accelerators(app);
  gtk_widget_set_sensitive(app->send, FALSE);
  gtk_widget_set_sensitive(app->entry, FALSE);
}

struct LaunchResult {
  App* app;
  bool ok;
  std::string error;
  std::string node;
  std::string model;
};

gboolean deliver_launch(gpointer raw) {
  auto* result = static_cast<LaunchResult*>(raw);
  if (!result->ok) {
    set_status(result->app, "Backend failed to start", true);
    show_error(result->app, result->error);
    gtk_widget_destroy(result->app->window);
    delete result;
    return G_SOURCE_REMOVE;
  }
  set_status(result->app, "Connected to local harness");
  gtk_widget_set_sensitive(result->app->send, TRUE);
  gtk_widget_set_sensitive(result->app->entry, TRUE);
  start_poll(result->app);
  g_timeout_add(2000, poll_tick, result->app);
  delete result;
  return G_SOURCE_REMOVE;
}

void start_launch(App* app) {
  std::thread([app]() {
    std::string error;
    auto* result = new LaunchResult{app, false, std::string(), std::string(),
                                    std::string()};
    result->ok = app->client->launch(app->extra_args, &error);
    if (result->ok && !app->open_id.empty()) {
      std::string open_error;
      app->client->open_session(app->open_id, &open_error);
      if (!open_error.empty()) error = open_error;
    }
    if (result->ok && error.empty()) {
      std::string state_error;
      Json state = app->client->state(&state_error);
      result->node = text(state, "node", "harness");
      result->model = text(state, "model", "no model");
    } else if (!error.empty()) {
      result->ok = false;
    }
    result->error = error;
    g_idle_add(deliver_launch, result);
  }).detach();
}

}  // namespace

int main(int argc, char** argv) {
  bool smoke = false;
  std::string open_id;
  std::vector<std::string> extra;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--smoke") {
      smoke = true;
    } else if (arg == "--open" && i + 1 < argc) {
      open_id = argv[++i];
    } else if (arg == "--help" || arg == "-h") {
      std::printf("ps5-harness-desktop [--smoke] [--open SESSION] "
                  "[harness options]\n");
      return 0;
    } else {
      extra.push_back(arg);
    }
  }

  if (smoke) {
    DesktopClient client;
    std::string error;
    if (!client.launch(extra, &error)) {
      std::fprintf(stderr, "desktop smoke: %s\n", error.c_str());
      return 1;
    }
    Json state = client.state(&error);
    const std::string node = text(state, "node", "harness");
    const std::string model = text(state, "model", "no model");
    std::printf("desktop smoke: ok node=%s model=%s\n", node.c_str(),
                model.c_str());
    client.shutdown();
    return 0;
  }

  gtk_init(&argc, &argv);
  GtkSettings* settings = gtk_settings_get_default();
  g_object_set(settings, "gtk-application-prefer-dark-theme", TRUE, nullptr);

  DesktopClient client;
  App* app = new App();
  app->client = &client;
  app->extra_args = extra;
  app->open_id = open_id;
  build_ui(app);
  start_launch(app);
  gtk_main();
  delete app;
  return 0;
}
