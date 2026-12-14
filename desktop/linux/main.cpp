#include "ps5h/desktop_client.h"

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
  std::atomic<bool> state_busy{false};
  std::atomic<bool> chat_busy{false};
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
  GtkWidget* compute_text = nullptr;
  GtkWidget* model_text = nullptr;
};

std::string text(const Json& object, const char* key,
                 const std::string& fallback = std::string()) {
  return object.is_object() ? object[key].as_string(fallback) : fallback;
}

std::string join(const std::vector<std::string>& lines) {
  std::string out;
  for (const std::string& line : lines) {
    if (!out.empty()) out.push_back('\n');
    out += line;
  }
  return out;
}

GtkWidget* make_view(bool monospace) {
  GtkWidget* view = gtk_text_view_new();
  gtk_text_view_set_editable(GTK_TEXT_VIEW(view), FALSE);
  gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(view), FALSE);
  gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(view), GTK_WRAP_WORD_CHAR);
  gtk_text_view_set_left_margin(GTK_TEXT_VIEW(view), 12);
  gtk_text_view_set_right_margin(GTK_TEXT_VIEW(view), 12);
  gtk_text_view_set_top_margin(GTK_TEXT_VIEW(view), 8);
  if (monospace) gtk_style_context_add_class(
      gtk_widget_get_style_context(view), "panel-text");
  return view;
}

GtkWidget* make_scroll(GtkWidget* child) {
  GtkWidget* scroll = gtk_scrolled_window_new(nullptr, nullptr);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                 GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_container_add(GTK_CONTAINER(scroll), child);
  return scroll;
}

void set_view_text(GtkWidget* view, const std::string& value) {
  gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(view)),
                           value.c_str(), -1);
}

std::string view_text(GtkWidget* view) {
  GtkTextBuffer* buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
  GtkTextIter start{};
  GtkTextIter end{};
  gtk_text_buffer_get_bounds(buffer, &start, &end);
  char* value = gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
  std::string out = value == nullptr ? std::string() : std::string(value);
  g_free(value);
  return out;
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

void append_message(App* app, const std::string& role,
                    const std::string& message) {
  append_view(app->transcript, role + "\n" + message + "\n\n");
}

void render_transcript(App* app, const Json& history) {
  std::vector<std::string> lines;
  if (history.is_object() && history["messages"].is_array()) {
    for (const Json& message : history["messages"].items()) {
      const std::string role = message["role"].as_string();
      if (role == "system") continue;
      const std::string content = message["content"].as_string();
      if (content.empty()) continue;
      lines.push_back((role == "user" ? "You" : "Harness") + std::string("\n") +
                      content + "\n");
    }
  }
  if (lines.empty()) {
    set_view_text(app->transcript,
                  "Ready.\nAsk the harness to inspect this machine, find "
                  "files, plan a task, or use a local tool.\n\n"
                  "Nothing leaves this machine unless you configure a "
                  "provider or peer.");
    return;
  }
  set_view_text(app->transcript, join(lines));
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

void apply_state(App* app, const Json& state, const Json& peers,
                 const Json& compute, const Json& model, const Json& history,
                 const std::string& error) {
  if (state.is_object()) {
    app->model_name = text(state, "model", "no model");
    const std::string sandbox = text(state["sandbox"], "label",
                                     text(state, "mode", "full"));
    const std::string policy = text(state["sandbox"], "approval_policy", "never");
    set_status(app, std::string("Connected to workspace  ·  ") +
                        app->model_name + "  ·  " + sandbox +
                        " · approvals " + policy);
    std::vector<std::string> events;
    for (const Json& event : state["events"].items()) {
      if (event.is_string()) events.push_back(event.as_string());
    }
    set_view_text(app->activity, events.empty() ? "No activity yet." : join(events));
    std::vector<std::string> tools;
    for (const Json& tool : state["tools"].items()) {
      if (!tool.is_object()) continue;
      const std::string name = text(tool, "name");
      const std::string description = text(tool, "description");
      tools.push_back("• " + name + (description.empty() ? "" : "\n  " + description));
    }
    set_view_text(app->tools, tools.empty() ? "No tools registered." : join(tools));
  } else if (!error.empty()) {
    set_status(app, "Backend error: " + error, true);
  }

  std::vector<std::string> compute_lines;
  compute_lines.push_back("LAN COMPUTE");
  if (compute.is_object()) {
    const std::string route = text(compute, "route");
    app->route_active = !route.empty();
    compute_lines.push_back(
        std::string("This machine: ") +
        (compute["enabled"].as_bool(false) ? "sharing " + text(compute, "model")
                                           : "not sharing a local model"));
    compute_lines.push_back(std::string("State: ") +
                            (compute["busy"].as_bool(false) ? "busy" : "ready"));
    compute_lines.push_back(route.empty() ? "Peer route: configured model"
                                          : "Peer route: " + route);
    compute_lines.push_back(
        "Peer compute uses only the other node's model. Files, tools and "
        "session content stay on each machine.");
  } else {
    compute_lines.push_back("Compute status unavailable.");
  }
  set_view_text(app->compute_text, join(compute_lines));

  set_view_text(app->model_text,
                model.is_object()
                    ? "MODEL & PROVIDER\n\nCurrent: " +
                          text(model["current"], "model", app->model_name) +
                          "\nEndpoint: " +
                          text(model["current"], "base_url", "configured provider") +
                          "\nRoute: " +
                          (text(model["current"], "compute_peer").empty()
                               ? "local provider"
                               : text(model["current"], "compute_peer")) +
                          (model["previous"].is_object()
                               ? "\n\nConfigured provider: " +
                                     text(model["previous"], "model", "unknown")
                               : "") +
                          "\n\nChanging the endpoint is available in the "
                          "configuration file. The native app never sends a "
                          "provider key to a peer."
                    : "MODEL & PROVIDER\n\nLoading...");

  clear_children(app->peers_box);
  if (peers.is_object() && peers["peers"].is_array()) {
    bool any = false;
    for (const Json& peer : peers["peers"].items()) {
      any = true;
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
        g_signal_connect(use, "clicked",
                         G_CALLBACK(+[](GtkButton* button, gpointer data) {
                                App* app = static_cast<App*>(data);
                                const char* peer_name =
                                    static_cast<const char*>(g_object_get_data(
                                        G_OBJECT(button), "peer-name"));
                                if (app == nullptr || peer_name == nullptr ||
                                    app->chat_busy.load()) {
                                  return;
                                }
                                std::string selected(peer_name);
                                set_status(app, "Connecting to " + selected + "...");
                                std::thread([app, selected]() {
                                  std::string error;
                                  Json result = app->client->use_compute(selected, &error);
                                  struct ActionResult {
                                    App* app;
                                    bool ok;
                                    std::string message;
                                  }* payload = new ActionResult{app, error.empty(), error};
                                  g_idle_add(+[](gpointer raw) -> gboolean {
                                    auto* result =
                                        static_cast<ActionResult*>(raw);
                                    if (!result->ok) {
                                      show_error(result->app, result->message);
                                    } else {
                                      set_status(result->app,
                                                 "Peer compute route active");
                                    }
                                    delete result;
                                    return G_SOURCE_REMOVE;
                                  }, payload);
                                }).detach();
                         }),
                         app);
        g_object_set_data_full(G_OBJECT(use), "peer-name",
                               g_strdup(name.c_str()), g_free);
        gtk_box_pack_start(GTK_BOX(row), use, FALSE, FALSE, 0);
      }
      gtk_box_pack_start(GTK_BOX(app->peers_box), row, FALSE, FALSE, 2);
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
  if (!app->route_active) {
    set_view_text(app->model_text,
                  view_text(app->model_text) +
                      "\n\nThis session uses the configured model.");
  }
  if (history.is_object()) render_transcript(app, history);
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
  std::string error;
};

gboolean deliver_poll(gpointer raw) {
  auto* result = static_cast<PollResult*>(raw);
  result->app->state_busy.store(false);
  apply_state(result->app, result->state, result->peers, result->compute,
              result->model, result->history, result->error);
  delete result;
  return G_SOURCE_REMOVE;
}

void start_poll(App* app) {
  if (app->state_busy.exchange(true)) return;
  std::thread([app]() {
    auto* result = new PollResult{app, Json(), Json(), Json(), Json(), Json(),
                                  std::string()};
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
    if (result->streamed) append_view(app->transcript, "\n\n");
    else append_message(app, "Harness", result->answer);
    set_status(app, std::string("Connected to workspace  ·  ") + app->model_name);
  } else {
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
  append_message(app, "You", message);
  append_message(app, "Harness", "");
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
        set_view_text(value->app->transcript,
                      "New session.\nAsk the harness what to do next.");
        set_status(value->app, "Connected to workspace");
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
  gtk_widget_set_size_request(item, -1, 34);
  return item;
}

void select_panel(App* app, int page) {
  gtk_notebook_set_current_page(GTK_NOTEBOOK(app->notebook), page);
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

void build_ui(App* app) {
  app->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
  gtk_window_set_title(GTK_WINDOW(app->window), "PS5 Harness");
  gtk_window_set_default_size(GTK_WINDOW(app->window), 1180, 760);
  gtk_window_set_position(GTK_WINDOW(app->window), GTK_WIN_POS_CENTER);
  gtk_window_set_wmclass(GTK_WINDOW(app->window), "ps5h-desktop",
                         "ps5h-desktop");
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

  GtkWidget* sidebar = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_set_name(sidebar, "sidebar");
  gtk_widget_set_size_request(sidebar, 218, -1);
  gtk_box_pack_start(GTK_BOX(root), sidebar, FALSE, FALSE, 0);

  GtkWidget* brand = gtk_label_new("PS5 HARNESS");
  gtk_label_set_xalign(GTK_LABEL(brand), 0.0f);
  gtk_style_context_add_class(gtk_widget_get_style_context(brand), "brand");
  gtk_box_pack_start(GTK_BOX(sidebar), brand, FALSE, FALSE, 16);
  GtkWidget* sub = gtk_label_new("Native desktop");
  gtk_label_set_xalign(GTK_LABEL(sub), 0.0f);
  gtk_style_context_add_class(gtk_widget_get_style_context(sub), "dim");
  gtk_box_pack_start(GTK_BOX(sidebar), sub, FALSE, FALSE, 0);

  GtkWidget* new_session = gtk_button_new_with_label("+  New session");
  gtk_widget_set_name(new_session, "new-session");
  g_signal_connect(new_session, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
    run_reset(static_cast<App*>(data));
  }), app);
  gtk_box_pack_start(GTK_BOX(sidebar), new_session, FALSE, FALSE, 16);

  GtkWidget* fork = button("Fork session");
  g_signal_connect(fork, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
    run_fork(static_cast<App*>(data));
  }), app);
  gtk_box_pack_start(GTK_BOX(sidebar), fork, FALSE, FALSE, 0);

  GtkWidget* checkpoint = button("Checkpoint");
  g_signal_connect(checkpoint, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
    run_checkpoint(static_cast<App*>(data));
  }), app);
  gtk_box_pack_start(GTK_BOX(sidebar), checkpoint, FALSE, FALSE, 0);

  GtkWidget* workspace = button("Workspace");
  g_signal_connect(workspace, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
    gtk_widget_grab_focus(static_cast<App*>(data)->entry);
  }), app);
  gtk_box_pack_start(GTK_BOX(sidebar), workspace, FALSE, FALSE, 0);

  struct Nav {
    const char* label;
    int page;
  };
  const Nav nav[] = {{"Activity", 0}, {"Tools", 1}, {"Compute", 2}, {"Model", 3}};
  for (const Nav& item : nav) {
    GtkWidget* nav_button = button(item.label);
    g_signal_connect(nav_button, "clicked",
                     G_CALLBACK(+[](GtkButton* button, gpointer data) {
                       App* app = static_cast<App*>(data);
                       const int page = GPOINTER_TO_INT(g_object_get_data(
                           G_OBJECT(button), "page"));
                       select_panel(app, page);
                     }),
                     app);
    g_object_set_data(G_OBJECT(nav_button), "page",
                      GINT_TO_POINTER(item.page));
    gtk_box_pack_start(GTK_BOX(sidebar), nav_button, FALSE, FALSE, 0);
  }

  GtkWidget* foot = gtk_label_new("Runs on this machine.\nNo browser.");
  gtk_label_set_xalign(GTK_LABEL(foot), 0.0f);
  gtk_style_context_add_class(gtk_widget_get_style_context(foot), "dim");
  gtk_box_pack_end(GTK_BOX(sidebar), foot, FALSE, FALSE, 16);

  GtkWidget* center = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_pack_start(GTK_BOX(root), center, TRUE, TRUE, 0);

  GtkWidget* header = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
  gtk_widget_set_name(header, "header");
  gtk_box_pack_start(GTK_BOX(center), header, FALSE, FALSE, 0);
  GtkWidget* crumb = gtk_label_new("PS5 HARNESS / WORKSPACE");
  gtk_label_set_xalign(GTK_LABEL(crumb), 0.0f);
  gtk_style_context_add_class(gtk_widget_get_style_context(crumb), "crumb");
  gtk_box_pack_start(GTK_BOX(header), crumb, FALSE, FALSE, 0);
  GtkWidget* title_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_box_pack_start(GTK_BOX(header), title_row, FALSE, FALSE, 0);
  GtkWidget* title = gtk_label_new("Harness workspace");
  gtk_label_set_xalign(GTK_LABEL(title), 0.0f);
  gtk_style_context_add_class(gtk_widget_get_style_context(title), "title");
  gtk_box_pack_start(GTK_BOX(title_row), title, FALSE, FALSE, 0);
  app->status = gtk_label_new("Starting...");
  gtk_label_set_xalign(GTK_LABEL(app->status), 1.0f);
  gtk_style_context_add_class(gtk_widget_get_style_context(app->status), "status");
  gtk_box_pack_end(GTK_BOX(title_row), app->status, TRUE, TRUE, 0);

  app->transcript = make_view(false);
  gtk_widget_set_name(app->transcript, "transcript");
  gtk_box_pack_start(GTK_BOX(center), make_scroll(app->transcript), TRUE, TRUE, 0);

  GtkWidget* composer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_name(composer, "composer");
  gtk_box_pack_start(GTK_BOX(center), composer, FALSE, FALSE, 0);
  app->entry = gtk_entry_new();
  gtk_entry_set_placeholder_text(GTK_ENTRY(app->entry),
                                 "Send a message to the harness...");
  gtk_widget_set_size_request(app->entry, -1, 42);
  gtk_box_pack_start(GTK_BOX(composer), app->entry, TRUE, TRUE, 0);
  app->send = gtk_button_new_with_label("Send");
  gtk_widget_set_name(app->send, "send");
  gtk_widget_set_size_request(app->send, 84, 42);
  gtk_widget_set_can_default(app->send, TRUE);
  gtk_widget_grab_default(app->send);
  g_signal_connect(app->send, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
    send_message(static_cast<App*>(data));
  }), app);
  gtk_entry_set_activates_default(GTK_ENTRY(app->entry), TRUE);
  gtk_box_pack_start(GTK_BOX(composer), app->send, FALSE, FALSE, 0);
  app->cancel = gtk_button_new_with_label("Stop turn");
  gtk_widget_set_size_request(app->cancel, 92, 42);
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

  GtkWidget* inspector = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_name(inspector, "inspector");
  gtk_widget_set_size_request(inspector, 330, -1);
  gtk_box_pack_start(GTK_BOX(root), inspector, FALSE, FALSE, 0);
  app->notebook = gtk_notebook_new();
  gtk_notebook_set_tab_pos(GTK_NOTEBOOK(app->notebook), GTK_POS_TOP);
  gtk_box_pack_start(GTK_BOX(inspector), app->notebook, TRUE, TRUE, 0);

  app->activity = make_view(true);
  app->tools = make_view(true);
  app->compute = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
  app->model = make_view(true);
  GtkWidget* model_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
  gtk_box_pack_start(GTK_BOX(model_box), app->model, TRUE, TRUE, 0);
  GtkWidget* return_button = gtk_button_new_with_label("Return to configured provider");
  g_signal_connect(return_button, "clicked",
                   G_CALLBACK(+[](GtkButton*, gpointer data) {
                     run_stop_compute(static_cast<App*>(data));
                   }),
                   app);
  gtk_box_pack_start(GTK_BOX(model_box), return_button, FALSE, FALSE, 0);
  gtk_notebook_append_page(GTK_NOTEBOOK(app->notebook), make_scroll(app->activity),
                           gtk_label_new("Activity"));
  gtk_notebook_append_page(GTK_NOTEBOOK(app->notebook), make_scroll(app->tools),
                           gtk_label_new("Tools"));
  gtk_notebook_append_page(GTK_NOTEBOOK(app->notebook), make_scroll(app->compute),
                           gtk_label_new("Compute"));
  gtk_notebook_append_page(GTK_NOTEBOOK(app->notebook), make_scroll(model_box),
                           gtk_label_new("Model"));

  app->compute_text = make_view(true);
  gtk_box_pack_start(GTK_BOX(app->compute), app->compute_text, FALSE, FALSE, 0);
  GtkWidget* peer_title = gtk_label_new("PEER COMPUTE");
  gtk_label_set_xalign(GTK_LABEL(peer_title), 0.0f);
  gtk_style_context_add_class(gtk_widget_get_style_context(peer_title), "crumb");
  gtk_box_pack_start(GTK_BOX(app->compute), peer_title, FALSE, FALSE, 0);
  app->peers_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
  gtk_box_pack_start(GTK_BOX(app->compute), app->peers_box, FALSE, FALSE, 0);
  GtkWidget* stop = gtk_button_new_with_label("Stop peer compute");
  g_signal_connect(stop, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
    run_stop_compute(static_cast<App*>(data));
  }), app);
  gtk_box_pack_start(GTK_BOX(app->compute), stop, FALSE, FALSE, 6);
  app->model_text = app->model;

  GtkWidget* bottom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
  GtkWidget* refresh = gtk_button_new_with_label("Refresh");
  g_signal_connect(refresh, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
    start_poll(static_cast<App*>(data));
  }), app);
  gtk_box_pack_end(GTK_BOX(bottom), refresh, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(inspector), bottom, FALSE, FALSE, 8);

  GtkCssProvider* css = gtk_css_provider_new();
  const char* style =
      "* { font-family: -apple-system, 'Segoe UI', Cantarell, sans-serif; "
      "background-color: #05080e; color: #eef4ff; }\n"
      "window { background-color: #05080e; }\n"
      "#sidebar { background-color: #080e18; border-right: 1px solid #1a2940; "
      "padding: 16px 12px; }\n"
      "#header { padding: 18px 22px 12px 22px; border-bottom: 1px solid #1a2940; }\n"
      "#inspector { background-color: #080e18; border-left: 1px solid #1a2940; }\n"
      "#composer { padding: 12px 20px 18px 20px; }\n"
      "#transcript { padding: 16px 20px; font-size: 14px; }\n"
      "#new-session { background: #eef4ff; color: #07111f; border-radius: 8px; "
      "border: 0; font-weight: 700; padding: 10px; }\n"
      "#sidebar button { background: transparent; border: 0; color: #8ea3bf; "
      "text-align: left; padding: 9px 10px; border-radius: 7px; }\n"
      "#sidebar button:hover { background: #101d2f; color: #eef4ff; }\n"
      "#send { background: #2f8cff; color: white; border: 0; border-radius: 8px; "
      "font-weight: 700; }\n"
      "#send:disabled { opacity: 0.45; }\n"
      "entry { background: #0b1727; border: 1px solid #27476d; border-radius: 9px; "
      "padding: 8px 11px; color: #eef4ff; }\n"
      "notebook tab { background: #0a101b; color: #8ea3bf; padding: 8px 10px; }\n"
      "notebook tab:checked { color: #eef4ff; border-bottom: 2px solid #2f8cff; }\n"
      "button { background: #10233c; border: 1px solid #27476d; color: #dcecff; "
      "border-radius: 7px; padding: 6px 9px; }\n"
      "label.brand { font-size: 16px; font-weight: 800; letter-spacing: 2px; }\n"
      "label.title { font-size: 22px; font-weight: 600; }\n"
      "label.crumb { font-size: 10px; color: #5f7592; letter-spacing: 1px; }\n"
      "label.dim { color: #5f7592; font-size: 11px; }\n"
      "label.status { color: #9fdcc0; font-size: 11px; }\n"
      "label.error { color: #ff9b9b; }\n"
      "textview { background: #05080e; color: #dbe8f8; }\n"
      "textview.panel-text { font-family: monospace; font-size: 11px; }\n"
      "scrolledwindow { border: 0; }\n";
  GError* css_error = nullptr;
  gtk_css_provider_load_from_data(css, style, -1, &css_error);
  if (css_error != nullptr) g_error_free(css_error);
  gtk_style_context_add_provider_for_screen(
      gdk_screen_get_default(), GTK_STYLE_PROVIDER(css),
      GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  g_object_unref(css);

  gtk_widget_show_all(app->window);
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
  set_status(result->app,
             "Connected to workspace  ·  " + result->model + "  ·  full");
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
    result->error = error;
    if (result->ok) {
      std::string state_error;
      Json state = app->client->state(&state_error);
      result->node = text(state, "node", "harness");
      result->model = text(state, "model", "no model");
    }
    g_idle_add(deliver_launch, result);
  }).detach();
}

}  // namespace

int main(int argc, char** argv) {
  bool smoke = false;
  std::vector<std::string> extra;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--smoke") {
      smoke = true;
    } else if (arg == "--help" || arg == "-h") {
      std::printf("ps5-harness-desktop [--smoke] [harness options]\n");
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
  build_ui(app);
  start_launch(app);
  gtk_main();
  delete app;
  return 0;
}
