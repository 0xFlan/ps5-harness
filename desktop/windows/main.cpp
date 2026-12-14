#include "ps5h/desktop_client.h"
#include "ps5h/desktop_sessions.h"

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>

#include <atomic>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

using ps5h::DesktopClient;
using ps5h::DesktopSessionRow;
using ps5h::Json;

constexpr int kSidebarWidth = 218;
constexpr int kInspectorWidth = 330;
constexpr int kIdNewSession = 100;
constexpr int kIdWorkspace = 101;
constexpr int kIdActivity = 102;
constexpr int kIdTools = 103;
constexpr int kIdCompute = 104;
constexpr int kIdModel = 105;
constexpr int kIdSend = 106;
constexpr int kIdRefresh = 107;
constexpr int kIdPeers = 108;
constexpr int kIdUse = 109;
constexpr int kIdStop = 110;
constexpr int kIdReturn = 111;
constexpr int kIdCancelChat = 112;
constexpr int kIdForkSession = 113;
constexpr int kIdCheckpoint = 114;
constexpr int kIdSessions = 115;
constexpr UINT kPollTimer = 1;
constexpr UINT kMsgSnapshot = WM_APP + 1;
constexpr UINT kMsgChatDone = WM_APP + 2;
constexpr UINT kMsgActionDone = WM_APP + 3;
constexpr UINT kMsgChatDelta = WM_APP + 4;
constexpr UINT kMsgSessions = WM_APP + 5;

DesktopClient* g_client = nullptr;
std::unique_ptr<DesktopClient> g_client_owner;
HWND g_window = nullptr;
HWND g_status = nullptr;
HWND g_transcript = nullptr;
HWND g_input = nullptr;
HWND g_send = nullptr;
HWND g_cancel_chat = nullptr;
HWND g_panel = nullptr;
HWND g_sessions = nullptr;
HWND g_history_label = nullptr;
HWND g_peers = nullptr;
HWND g_use = nullptr;
HWND g_stop = nullptr;
HWND g_return = nullptr;
HFONT g_font = nullptr;
HBRUSH g_background = nullptr;
HBRUSH g_panel_brush = nullptr;
HBRUSH g_active_brush = nullptr;
WNDPROC g_input_proc = nullptr;
std::atomic<bool> g_polling{false};
std::atomic<bool> g_chat_running{false};
std::atomic<bool> g_chat_streamed{false};
std::atomic<bool> g_closing{false};
std::atomic<int> g_tab{kIdWorkspace};
std::vector<std::string> g_peer_names;
std::vector<DesktopSessionRow> g_session_rows;
std::string g_approval_prompted;

enum class Action { NewSession, Refresh, UseSelected, StopCompute, ForkSession, Checkpoint };

struct Snapshot {
  int tab = kIdWorkspace;
  std::string status;
  std::string panel;
  std::string transcript;
  std::vector<std::string> peer_names;
  bool show_use = false;
  bool show_stop = false;
  bool show_return = false;
  std::string approval_id;
  std::string approval_summary;
  std::string approval_command;
};

struct ChatDone {
  std::string answer;
  std::string error;
};

struct ActionDone {
  std::string status;
  std::string transcript;
};

std::string text_of(const Json& value, const std::string& fallback = std::string()) {
  return value.is_string() ? value.as_string() : fallback;
}

std::string one_line(std::string value, std::size_t limit) {
  std::string out;
  out.reserve(value.size() < limit ? value.size() : limit);
  for (char c : value) {
    if (out.size() >= limit) break;
    out.push_back(c == '\r' || c == '\n' ? ' ' : c);
  }
  // A byte limit must not split a multi-byte UTF-8 character; wide_text would
  // otherwise drop the whole string. Trim an incomplete trailing sequence.
  if (!out.empty()) {
    std::size_t start = out.size();
    while (start > 0 &&
           (static_cast<unsigned char>(out[start - 1]) & 0xC0) == 0x80) {
      --start;
    }
    if (start > 0) {
      const std::size_t lead = start - 1;
      const unsigned char byte = static_cast<unsigned char>(out[lead]);
      std::size_t need = 0;
      if ((byte & 0xE0) == 0xC0) need = 2;
      else if ((byte & 0xF0) == 0xE0) need = 3;
      else if ((byte & 0xF8) == 0xF0) need = 4;
      else if ((byte & 0x80) == 0) need = 1;
      if (need > 0 && out.size() - lead < need) out.resize(lead);
    }
  }
  return out;
}

std::wstring wide_text(const std::string& value) {
  if (value.empty()) return std::wstring();
  int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                                 static_cast<int>(value.size()), nullptr, 0);
  int flags = MB_ERR_INVALID_CHARS;
  if (size <= 0) {
    // Never drop a whole panel because one byte from a plugin or peer is bad.
    flags = 0;
    size = MultiByteToWideChar(CP_UTF8, flags, value.data(),
                               static_cast<int>(value.size()), nullptr, 0);
  }
  if (size <= 0) return std::wstring();
  std::wstring out(static_cast<std::size_t>(size), L'\0');
  MultiByteToWideChar(CP_UTF8, flags, value.data(),
                      static_cast<int>(value.size()), out.data(), size);
  return out;
}

std::string utf8_text(const std::wstring& value) {
  if (value.empty()) return std::string();
  const int size = WideCharToMultiByte(CP_UTF8, 0, value.data(),
                                       static_cast<int>(value.size()),
                                       nullptr, 0, nullptr, nullptr);
  if (size <= 0) return std::string();
  std::string out(static_cast<std::size_t>(size), '\0');
  WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                      out.data(), size, nullptr, nullptr);
  return out;
}

void set_window_text(HWND hwnd, const std::string& value) {
  if (hwnd != nullptr) SetWindowTextW(hwnd, wide_text(value).c_str());
}

std::string window_text(HWND hwnd) {
  if (hwnd == nullptr) return std::string();
  const int length = GetWindowTextLengthW(hwnd);
  if (length <= 0) return std::string();
  std::wstring buffer(static_cast<std::size_t>(length) + 1, L'\0');
  const int copied = GetWindowTextW(hwnd, buffer.data(), length + 1);
  if (copied <= 0) return std::string();
  buffer.resize(static_cast<std::size_t>(copied));
  return utf8_text(buffer);
}

// The harness stores UTF-8. Win32 text APIs take UTF-16, so every boundary
// goes through wide_text/utf8_text instead of the ANSI A-suffixed calls.
void enable_dpi_awareness() {
  // PER_MONITOR_AWARE_V2 is -4. Loading it by name keeps Windows 7/8 working.
  using SetDpiContext = BOOL(WINAPI*)(HANDLE);
  HMODULE user32 = GetModuleHandleW(L"user32.dll");
  if (user32 != nullptr) {
    auto set_context = reinterpret_cast<SetDpiContext>(
        reinterpret_cast<void*>(GetProcAddress(user32, "SetProcessDpiAwarenessContext")));
    if (set_context != nullptr &&
        set_context(reinterpret_cast<HANDLE>(-4))) {
      return;
    }
  }
  SetProcessDPIAware();
}

std::string transcript_from(const Json& history) {
  std::string out;
  const Json& messages = history["messages"];
  if (!messages.is_array()) return out;
  const std::size_t total = messages.items().size();
  const std::size_t begin = total > 40 ? total - 40 : 0;
  for (std::size_t i = begin; i < total; ++i) {
    const Json& message = messages.items()[i];
    const std::string role = text_of(message["role"]);
    const std::string content = text_of(message["content"]);
    if (content.empty() || role == "system") continue;
    out += role == "user" ? "You\n" : "Harness\n";
    out += content;
    out += "\n\n";
  }
  if (out.empty()) {
    out = "Harness workspace\n\nStart a task below. Files and tools stay on this machine.\n";
  }
  return out;
}

std::string render_activity(const Json& state) {
  std::string out = "Activity\n\n";
  const Json& events = state["events"];
  if (!events.is_array() || events.items().empty()) {
    return out + "No activity yet.";
  }
  for (const Json& event : events.items()) {
    if (event.is_string()) out += "• " + one_line(event.as_string(), 180) + "\n";
  }
  return out;
}

std::string render_tools(const Json& state, const Json& peers) {
  std::string out = "Tools\n\n";
  const Json& tools = state["tools"];
  if (tools.is_array()) {
    for (const Json& tool : tools.items()) {
      out += one_line(text_of(tool["name"]), 60) + "\n";
      out += "  " + one_line(text_of(tool["description"]), 150) + "\n\n";
    }
  }
  out += "Peer sessions\n\n";
  const Json& peer_list = peers["peers"];
  if (!peer_list.is_array() || peer_list.items().empty()) {
    return out + "No peers configured. Add them in the config file.";
  }
  for (const Json& peer : peer_list.items()) {
    out += one_line(text_of(peer["name"]), 60) + "  " + one_line(text_of(peer["origin"]), 120) +
           "\n  " + one_line(text_of(peer["platform"]), 40) + " · " +
           one_line(text_of(peer["model"]), 80);
    if (peer["compute"].as_bool(false)) out += " · compute";
    const std::string error = text_of(peer["error"]);
    if (!error.empty()) out += "\n  " + one_line(error, 120);
    out += "\n\n";
  }
  return out;
}

std::string render_compute(const Json& compute, const Json& peers) {
  std::string out = "LAN compute\n\n";
  const bool enabled = compute["enabled"].as_bool(false);
  out += std::string(enabled ? "Sharing this machine" : "Share this machine's local model") + "\n";
  out += "Model: " + text_of(compute["model"], "no local model") + "\n";
  out += "Status: " + std::string(compute["busy"].as_bool(false) ? "busy" : "ready") + "\n";
  const std::string route = text_of(compute["route"]);
  out += "Route: " + (route.empty() ? "configured model" : route) + "\n\n";
  out += "Peer compute\n\n";
  const Json& peer_list = peers["peers"];
  bool found = false;
  if (peer_list.is_array()) {
    for (const Json& peer : peer_list.items()) {
      if (!peer["compute"].as_bool(false)) continue;
      found = true;
      out += one_line(text_of(peer["name"]), 60) + "\n  " +
             one_line(text_of(peer["compute_model"], "on-device model"), 100) + "\n\n";
    }
  }
  if (!found) {
    out += "No peer advertises shared compute yet.\n"
           "Start the other node with --share-compute and --local-model, then refresh.\n";
  } else {
    out += "Select a peer below, then choose Use selected.\n";
  }
  out += "\nOnly the model is shared. Files, tools and session stay local.";
  return out;
}

std::string render_model(const Json& model, const Json& state) {
  const Json& current = model["current"].is_object() ? model["current"] : state["provider"];
  std::string out = "Model & provider\n\n";
  out += "Model\n" + text_of(current["model"], "unknown") + "\n\n";
  out += "Base URL\n" + text_of(current["base_url"], "unknown") + "\n\n";
  out += "Mode\n" + text_of(state["mode"], "full") + "\n\n";
  const std::string peer = text_of(current["compute_peer"]);
  if (!peer.empty()) {
    out += "This session uses peer compute from " + peer + ".\n\n";
    out += "Files and tools stay on this machine.\n";
  } else {
    out += "This session uses its configured provider.\n";
  }
  return out;
}

bool text_roundtrip() {
  const std::string sample =
      "caf\xC3\xA9 \xE2\x80\x94 \xE4\xBD\xA0\xE5\xA5\xBD \xF0\x9F\x9A\x80";
  const std::wstring converted = wide_text(sample);
  if (converted.empty() || utf8_text(converted) != sample) return false;

  WNDCLASSEXW window_class{};
  window_class.cbSize = sizeof window_class;
  window_class.lpfnWndProc = DefWindowProcW;
  window_class.hInstance = GetModuleHandleW(nullptr);
  window_class.lpszClassName = L"PS5HarnessTextTest";
  if (RegisterClassExW(&window_class) == 0) return false;
  HWND parent = CreateWindowExW(0, window_class.lpszClassName, L"text test",
                                WS_OVERLAPPED, 0, 0, 100, 100, nullptr,
                                nullptr, window_class.hInstance, nullptr);
  if (parent == nullptr) {
    UnregisterClassW(window_class.lpszClassName, window_class.hInstance);
    return false;
  }
  HWND edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD, 0, 0, 10, 10,
                              parent, nullptr, window_class.hInstance, nullptr);
  HWND list = CreateWindowExW(0, L"LISTBOX", L"",
                              WS_CHILD | LBS_STANDARD, 0, 0, 10, 10, parent,
                              nullptr, window_class.hInstance, nullptr);
  bool ok = edit != nullptr && list != nullptr;
  if (ok) {
    SetWindowTextW(edit, converted.c_str());
    ok = window_text(edit) == sample;
  }
  if (ok) {
    SendMessageW(list, LB_ADDSTRING, 0,
                 reinterpret_cast<LPARAM>(converted.c_str()));
    const int length =
        static_cast<int>(SendMessageW(list, LB_GETTEXTLEN, 0, 0));
    ok = length > 0;
    if (ok) {
      std::wstring got(static_cast<std::size_t>(length) + 1, L'\0');
      SendMessageW(list, LB_GETTEXT, 0, reinterpret_cast<LPARAM>(got.data()));
      got.resize(static_cast<std::size_t>(length));
      ok = utf8_text(got) == sample;
    }
  }
  if (edit != nullptr) DestroyWindow(edit);
  if (list != nullptr) DestroyWindow(list);
  DestroyWindow(parent);
  UnregisterClassW(window_class.lpszClassName, window_class.hInstance);
  return ok;
}

std::string status_text(const Json& state, const Json& peers) {
  const std::string sandbox = text_of(state["sandbox"]["label"],
                                      text_of(state["mode"], "full"));
  const std::string policy = text_of(state["sandbox"]["approval_policy"], "never");
  std::string status = "Model: " + text_of(state["model"], "not configured") +
                       "   |   " + sandbox + " · approvals " + policy;
  if (peers["peers"].is_array()) {
    status += "   |   Peers: " + std::to_string(peers["peers"].items().size());
  }
  return status;
}

void set_font(HWND control) {
  if (control != nullptr && g_font != nullptr) {
    SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
  }
}

void append_transcript(const std::string& text) {
  if (g_transcript == nullptr) return;
  const int length = GetWindowTextLengthW(g_transcript);
  SendMessageW(g_transcript, EM_SETSEL, length, length);
  const std::wstring wide = wide_text(text);
  SendMessageW(g_transcript, EM_REPLACESEL, FALSE,
               reinterpret_cast<LPARAM>(wide.c_str()));
  SendMessageW(g_transcript, EM_SCROLLCARET, 0, 0);
}

void post_snapshot(std::unique_ptr<Snapshot> snapshot) {
  if (g_closing.load() || g_window == nullptr) return;
  PostMessageW(g_window, kMsgSnapshot, 0,
               reinterpret_cast<LPARAM>(snapshot.release()));
}

void maybe_prompt_approval(const Snapshot& snapshot) {
  if (g_window == nullptr) return;
  if (snapshot.approval_id.empty()) {
    g_approval_prompted.clear();
    return;
  }
  if (snapshot.approval_id == g_approval_prompted) return;
  g_approval_prompted = snapshot.approval_id;
  std::string details = snapshot.approval_summary;
  if (!snapshot.approval_command.empty()) {
    if (!details.empty()) details += "\n\n";
    details += snapshot.approval_command;
  }
  details += "\n\nIf you do not answer before the timeout, the action is denied.";
  const int answer = MessageBoxW(
      g_window, wide_text(details).c_str(), L"Approve this action?",
      MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
  const bool approved = answer == IDYES;
  const std::string id = snapshot.approval_id;
  std::thread([id, approved] {
    if (g_client == nullptr) return;
    Json body = Json::object();
    body["id"] = id;
    body["approved"] = approved;
    std::string error;
    g_client->post("/api/approval", body, &error, 15);
    auto done = std::make_unique<ActionDone>();
    done->status = error.empty()
                       ? (approved ? "Action approved" : "Action denied")
                       : "Approval failed: " + error;
    if (!g_closing.load() && g_window != nullptr) {
      PostMessageW(g_window, kMsgActionDone, 0,
                   reinterpret_cast<LPARAM>(done.release()));
    }
  }).detach();
}

void poll_state() {
  if (g_polling.exchange(true)) return;
  const int tab = g_tab.load();
  std::thread([tab] {
    auto snapshot = std::make_unique<Snapshot>();
    snapshot->tab = tab;
    std::string error;
    const Json state = g_client->state(&error);
    const Json peers = g_client->peers(&error);
    const Json compute = g_client->compute(&error);
    const Json model = g_client->model(&error);
    if (!error.empty() && state.is_null()) {
      snapshot->status = "Backend error: " + error;
      snapshot->panel = error;
      snapshot->transcript = "Harness workspace\n\n" + error;
      post_snapshot(std::move(snapshot));
      g_polling.store(false);
      return;
    }
          snapshot->status = g_chat_running.load() ? "Harness is working..."
                                                : status_text(state, peers);
    snapshot->transcript = transcript_from(g_client->get("/api/history", &error));
    if (tab == kIdActivity) snapshot->panel = render_activity(state);
    else if (tab == kIdTools) snapshot->panel = render_tools(state, peers);
    else if (tab == kIdCompute) snapshot->panel = render_compute(compute, peers);
    else if (tab == kIdModel) snapshot->panel = render_model(model, state);
    else snapshot->panel = "Workspace\n\nUse the sidebar to inspect activity, tools, peers, compute or the model.";
    if (tab == kIdTools || tab == kIdCompute) {
      const Json& list = peers["peers"];
      if (list.is_array()) {
        for (const Json& peer : list.items()) {
          if (tab == kIdCompute && !peer["compute"].as_bool(false)) continue;
          snapshot->peer_names.push_back(text_of(peer["name"]));
        }
      }
    }
    snapshot->show_use = tab == kIdCompute && !snapshot->peer_names.empty();
    snapshot->show_stop = tab == kIdCompute && !text_of(compute["route"]).empty();
    snapshot->show_return = tab == kIdModel && !text_of(model["current"]["compute_peer"]).empty();
    snapshot->approval_id = text_of(state["approval"]["id"]);
    snapshot->approval_summary = text_of(state["approval"]["summary"]);
    snapshot->approval_command = text_of(state["approval"]["command"]);
    post_snapshot(std::move(snapshot));
    g_polling.store(false);
  }).detach();
}

void start_action(Action action) {
  std::string selected_peer;
  if (action == Action::UseSelected) {
    const int selected =
        static_cast<int>(SendMessageW(g_peers, LB_GETCURSEL, 0, 0));
    if (selected < 0 || static_cast<std::size_t>(selected) >= g_peer_names.size()) {
      set_window_text(g_status, "Select a peer first");
      return;
    }
    selected_peer = g_peer_names[static_cast<std::size_t>(selected)];
  }
  std::thread([action, selected_peer] {
    std::string status;
    std::string error;
    if (action == Action::NewSession) {
      g_client->reset(&error);
      status = error.empty() ? "New session" : "New session failed: " + error;
    } else if (action == Action::UseSelected) {
      g_client->use_compute(selected_peer, &error);
      status = error.empty() ? "Using peer compute" : "Compute switch failed: " + error;
    } else if (action == Action::StopCompute) {
      g_client->stop_compute(&error);
      status = error.empty() ? "Returned to the configured model" : "Stop failed: " + error;
    } else if (action == Action::ForkSession) {
      const Json reply = g_client->fork_session(&error);
      status = error.empty() ? "Forked session " + text_of(reply["id"]) : "Fork failed: " + error;
    } else if (action == Action::Checkpoint) {
      const Json reply = g_client->checkpoint(&error);
      status = error.empty() ? "Checkpoint " + text_of(reply["id"]) : "Checkpoint failed: " + error;
    } else {
      status = "Refreshed";
    }
    auto done = std::make_unique<ActionDone>();
    done->status = status;
    if (!g_closing.load() && g_window != nullptr) {
      PostMessageW(g_window, kMsgActionDone, 0,
                   reinterpret_cast<LPARAM>(done.release()));
    }
  }).detach();
}

void refresh_sessions() {
  if (g_client == nullptr || g_closing.load()) return;
  std::thread([] {
    std::string error;
    const Json reply = g_client->sessions(&error);
    if (!error.empty()) return;
    auto rows = ps5h::desktop_session_rows(reply);
    if (g_closing.load() || g_window == nullptr) return;
    PostMessageW(g_window, kMsgSessions, 0,
                 reinterpret_cast<LPARAM>(
                     new std::vector<DesktopSessionRow>(std::move(rows))));
  }).detach();
}

void open_session(const std::string& id) {
  if (g_chat_running.load()) {
    set_window_text(g_status, "Wait for the running turn");
    return;
  }
  set_window_text(g_status, "Opening saved session...");
  std::thread([id] {
    std::string error;
    const Json reply = g_client->open_session(id, &error);
    auto messages = ps5h::desktop_session_messages(reply);
    const bool ok = error.empty() && reply["ok"].as_bool(false);
    std::string transcript;
    for (const ps5h::DesktopMessage& message : messages) {
      transcript += message.role == "user" ? "You\n" : "Harness\n";
      transcript += message.content;
      transcript += "\n\n";
    }
    auto done = std::make_unique<ActionDone>();
    done->status =
        ok ? "Opened " + id
           : "Open failed: " +
                 (error.empty() ? reply["error"].as_string("open failed")
                                : error);
    if (ok) done->transcript = std::move(transcript);
    if (!g_closing.load() && g_window != nullptr) {
      PostMessageW(g_window, kMsgActionDone, 0,
                   reinterpret_cast<LPARAM>(done.release()));
    }
  }).detach();
}

void draw_session_item(const DRAWITEMSTRUCT& item) {
  if (item.itemID >= g_session_rows.size()) return;
  const DesktopSessionRow& row = g_session_rows[item.itemID];
  const bool selected = (item.itemState & ODS_SELECTED) != 0 || row.active;
  FillRect(item.hDC, &item.rcItem,
           selected ? g_active_brush : g_panel_brush);
  SetBkMode(item.hDC, TRANSPARENT);
  RECT rc = item.rcItem;
  rc.left += 8;
  rc.right -= 6;
  rc.top += 3;
  SetTextColor(item.hDC, RGB(238, 244, 255));
  const std::wstring title = wide_text(one_line(row.title, 80));
  DrawTextW(item.hDC, title.c_str(), -1, &rc,
            DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
  rc.top += 13;
  SetTextColor(item.hDC, RGB(142, 163, 191));
  const std::wstring id = wide_text(row.id);
  DrawTextW(item.hDC, id.c_str(), -1, &rc,
            DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
  rc.top += 13;
  const std::wstring meta = wide_text(ps5h::desktop_session_meta(row));
  DrawTextW(item.hDC, meta.c_str(), -1, &rc,
            DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
  rc.top += 13;
  SetTextColor(item.hDC, RGB(95, 117, 146));
  const std::wstring path = wide_text(ps5h::desktop_session_directory(row));
  DrawTextW(item.hDC, path.c_str(), -1, &rc,
            DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
}

void start_chat() {
  if (g_chat_running.exchange(true)) return;
  std::string message = window_text(g_input);
  if (message.empty()) {
    g_chat_running.store(false);
    return;
  }
  set_window_text(g_input, "");
  append_transcript("You\n" + message + "\n\nHarness\n");
  g_chat_streamed.store(false);
  EnableWindow(g_send, FALSE);
  EnableWindow(g_cancel_chat, TRUE);
  set_window_text(g_status, "Harness is working...");
  std::thread([message] {
    auto done = std::make_unique<ChatDone>();
    const Json result = g_client->chat_stream(
        message,
        [](const std::string& delta) {
          g_chat_streamed.store(true);
          if (!g_closing.load() && g_window != nullptr) {
            PostMessageW(g_window, kMsgChatDelta, 0,
                         reinterpret_cast<LPARAM>(new std::string(delta)));
          }
        },
        &done->error);
    if (done->error.empty()) done->answer = text_of(result["answer"], "(no answer)");
    if (!g_closing.load() && g_window != nullptr) {
      PostMessageW(g_window, kMsgChatDone, 0,
                   reinterpret_cast<LPARAM>(done.release()));
    }
  }).detach();
}

void select_tab(int tab) {
  g_tab.store(tab);
  g_peer_names.clear();
  poll_state();
}

LRESULT CALLBACK input_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  if (message == WM_KEYDOWN && wparam == VK_RETURN) {
    PostMessageW(GetParent(hwnd), WM_COMMAND, MAKEWPARAM(kIdSend, BN_CLICKED), 0);
    return 0;
  }
  return CallWindowProcW(g_input_proc, hwnd, message, wparam, lparam);
}

void layout(HWND hwnd) {
  RECT client{};
  GetClientRect(hwnd, &client);
  const int width = client.right - client.left;
  const int height = client.bottom - client.top;
  const int sidebar = kSidebarWidth;
  const int inspector = kInspectorWidth;
  const int center_width = width - sidebar - inspector;
  if (center_width < 320 || height < 400) return;

  int y = 18;
  MoveWindow(GetDlgItem(hwnd, 2000), 18, y, sidebar - 36, 24, TRUE);
  y += 38;
  MoveWindow(GetDlgItem(hwnd, kIdNewSession), 14, y, sidebar - 28, 34, TRUE);
  y += 48;
  for (int id : {kIdWorkspace, kIdActivity, kIdTools, kIdCompute, kIdModel}) {
    MoveWindow(GetDlgItem(hwnd, id), 14, y, sidebar - 28, 34, TRUE);
    y += 38;
  }
  y += 8;
  MoveWindow(GetDlgItem(hwnd, kIdForkSession), 14, y, sidebar - 28, 32, TRUE);
  y += 36;
  MoveWindow(GetDlgItem(hwnd, kIdCheckpoint), 14, y, sidebar - 28, 32, TRUE);
  y += 40;
  MoveWindow(g_history_label, 16, y, sidebar - 32, 16, TRUE);
  y += 20;
  MoveWindow(g_sessions, 14, y, sidebar - 28, height - y - 14, TRUE);

  const int left = sidebar + 22;
  const int right = width - inspector - 22;
  MoveWindow(g_status, left, 18, right - left, 24, TRUE);
  const int input_height = 40;
  const int send_width = 88;
  const int cancel_width = 78;
  MoveWindow(g_transcript, left, 52, right - left, height - 52 - input_height - 22, TRUE);
  MoveWindow(g_input, left, height - input_height - 14,
             right - left - send_width - cancel_width - 16, input_height, TRUE);
  MoveWindow(g_cancel_chat, right - send_width - cancel_width - 8,
             height - input_height - 14, cancel_width, input_height, TRUE);
  MoveWindow(g_send, right - send_width, height - input_height - 14, send_width, input_height, TRUE);

  const int panel_left = width - inspector + 14;
  const int panel_width = inspector - 28;
  MoveWindow(GetDlgItem(hwnd, 2001), panel_left, 18, panel_width - 72, 24, TRUE);
  MoveWindow(GetDlgItem(hwnd, kIdRefresh), panel_left + panel_width - 68, 14, 68, 28, TRUE);
  MoveWindow(g_panel, panel_left, 48, panel_width, height - 108, TRUE);
  MoveWindow(g_peers, panel_left, height - 118, panel_width, 64, TRUE);
  const int button_y = height - 48;
  MoveWindow(g_use, panel_left, button_y, 100, 30, TRUE);
  MoveWindow(g_stop, panel_left + 106, button_y, 90, 30, TRUE);
  MoveWindow(g_return, panel_left + 202, button_y, 100, 30, TRUE);
}

void show_compute_controls(const Snapshot& snapshot) {
  ShowWindow(g_peers, snapshot.tab == kIdTools || snapshot.tab == kIdCompute ? SW_SHOW : SW_HIDE);
  ShowWindow(g_use, snapshot.show_use ? SW_SHOW : SW_HIDE);
  ShowWindow(g_stop, snapshot.show_stop ? SW_SHOW : SW_HIDE);
  ShowWindow(g_return, snapshot.show_return ? SW_SHOW : SW_HIDE);
  if (!snapshot.show_use) ShowWindow(g_use, SW_HIDE);
}

LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  switch (message) {
    case WM_CREATE: {
      g_window = hwnd;
      g_font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
      g_background = CreateSolidBrush(RGB(7, 11, 18));
      g_panel_brush = CreateSolidBrush(RGB(11, 17, 28));
      g_active_brush = CreateSolidBrush(RGB(16, 35, 60));

      auto make = [&](const wchar_t* type, const wchar_t* text, DWORD style,
                      DWORD exstyle, int id) {
        HWND control = CreateWindowExW(
            exstyle, type, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, hwnd,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
        set_font(control);
        return control;
      };
      make(L"STATIC", L"PS5 HARNESS", SS_LEFT, 0, 2000);
      make(L"STATIC", L"Workspace", SS_LEFT, 0, 2001);
      auto button = [&](const wchar_t* label, int id) {
        return make(L"BUTTON", label, BS_PUSHBUTTON, 0, id);
      };
      button(L"+ New session", kIdNewSession);
      button(L"Fork session", kIdForkSession);
      button(L"Checkpoint", kIdCheckpoint);
      button(L"Workspace", kIdWorkspace);
      button(L"Activity", kIdActivity);
      button(L"Tools", kIdTools);
      button(L"Compute", kIdCompute);
      button(L"Model", kIdModel);
      button(L"Refresh", kIdRefresh);
      button(L"Use selected", kIdUse);
      button(L"Stop", kIdStop);
      button(L"Return to provider", kIdReturn);
      g_status = make(L"STATIC", L"Starting native desktop...", SS_LEFT, 0, 2002);
      g_transcript = make(L"EDIT", L"",
                          WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                          WS_EX_CLIENTEDGE, 2003);
      g_input = make(L"EDIT", L"", ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, 2004);
      g_send = make(L"BUTTON", L"Send", BS_DEFPUSHBUTTON, 0, kIdSend);
      g_cancel_chat = make(L"BUTTON", L"Stop turn", BS_PUSHBUTTON, 0, kIdCancelChat);
      EnableWindow(g_cancel_chat, FALSE);
      g_panel = make(L"EDIT", L"", WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                     WS_EX_CLIENTEDGE, 2005);
      g_peers = make(L"LISTBOX", L"", WS_VSCROLL | LBS_NOTIFY, WS_EX_CLIENTEDGE, kIdPeers);
      g_history_label = make(L"STATIC", L"History", SS_LEFT, 0, 2006);
      g_sessions = make(L"LISTBOX", L"",
                        WS_VSCROLL | LBS_NOTIFY | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS,
                        WS_EX_CLIENTEDGE, kIdSessions);
      SendMessageW(g_sessions, LB_SETITEMHEIGHT, 0, 62);
      g_input_proc = reinterpret_cast<WNDPROC>(
          SetWindowLongPtrW(g_input, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(input_proc)));
      SetTimer(hwnd, kPollTimer, 2000, nullptr);
      layout(hwnd);
      ShowWindow(g_peers, SW_HIDE);
      ShowWindow(g_use, SW_HIDE);
      ShowWindow(g_stop, SW_HIDE);
      ShowWindow(g_return, SW_HIDE);
      poll_state();
      refresh_sessions();
      return 0;
    }
    case WM_SIZE:
      layout(hwnd);
      return 0;
    case WM_GETMINMAXINFO: {
      auto* info = reinterpret_cast<MINMAXINFO*>(lparam);
      info->ptMinTrackSize.x = 980;
      info->ptMinTrackSize.y = 640;
      return 0;
    }
    case WM_TIMER:
      if (wparam == kPollTimer) poll_state();
      return 0;
    case WM_COMMAND: {
      const int id = LOWORD(wparam);
      if (id == kIdSend) start_chat();
      else if (id == kIdCancelChat) {
        std::string error;
        g_client->cancel_chat(&error);
        set_window_text(g_status, error.empty() ? "Cancelling..." : error);
      }
      else if (id == kIdNewSession) start_action(Action::NewSession);
      else if (id == kIdForkSession) start_action(Action::ForkSession);
      else if (id == kIdCheckpoint) start_action(Action::Checkpoint);
      else if (id == kIdSessions && HIWORD(wparam) == LBN_SELCHANGE) {
        const int selected =
            static_cast<int>(SendMessageW(g_sessions, LB_GETCURSEL, 0, 0));
        if (selected >= 0 &&
            static_cast<std::size_t>(selected) < g_session_rows.size() &&
            !g_session_rows[static_cast<std::size_t>(selected)].active) {
          open_session(g_session_rows[static_cast<std::size_t>(selected)].id);
        }
      }
      else if (id == kIdRefresh) poll_state();
      else if (id == kIdWorkspace) select_tab(kIdWorkspace);
      else if (id == kIdActivity) select_tab(kIdActivity);
      else if (id == kIdTools) select_tab(kIdTools);
      else if (id == kIdCompute) select_tab(kIdCompute);
      else if (id == kIdModel) select_tab(kIdModel);
      else if (id == kIdUse) start_action(Action::UseSelected);
      else if (id == kIdStop || id == kIdReturn) start_action(Action::StopCompute);
      return 0;
    }
    case kMsgSnapshot: {
      std::unique_ptr<Snapshot> snapshot(reinterpret_cast<Snapshot*>(lparam));
      if (!snapshot || snapshot->tab != g_tab.load()) return 0;
      if (!snapshot->status.empty()) set_window_text(g_status, snapshot->status);
      if (!snapshot->transcript.empty() && !g_chat_running.load()) {
        const int current = GetWindowTextLengthW(g_transcript);
        if (window_text(g_transcript) != snapshot->transcript) {
          set_window_text(g_transcript, snapshot->transcript);
          SendMessageW(g_transcript, EM_SETSEL, current, current);
          SendMessageW(g_transcript, EM_SCROLLCARET, 0, 0);
        }
      }
      if (!snapshot->panel.empty()) {
        if (window_text(g_panel) != snapshot->panel) {
          set_window_text(g_panel, snapshot->panel);
        }
      }
      int selected =
          static_cast<int>(SendMessageW(g_peers, LB_GETCURSEL, 0, 0));
      std::string selected_name;
      if (selected >= 0 && static_cast<std::size_t>(selected) < g_peer_names.size()) {
        selected_name = g_peer_names[static_cast<std::size_t>(selected)];
      }
      SendMessageW(g_peers, LB_RESETCONTENT, 0, 0);
      g_peer_names = snapshot->peer_names;
      for (std::size_t i = 0; i < g_peer_names.size(); ++i) {
        const std::wstring item = wide_text(g_peer_names[i]);
        SendMessageW(g_peers, LB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(item.c_str()));
        if (g_peer_names[i] == selected_name) {
          SendMessageW(g_peers, LB_SETCURSEL, static_cast<WPARAM>(i), 0);
        }
      }
      show_compute_controls(*snapshot);
      maybe_prompt_approval(*snapshot);
      return 0;
    }
    case kMsgChatDelta: {
      std::unique_ptr<std::string> delta(reinterpret_cast<std::string*>(lparam));
      if (delta) append_transcript(*delta);
      return 0;
    }
    case kMsgSessions: {
      std::unique_ptr<std::vector<DesktopSessionRow>> rows(
          reinterpret_cast<std::vector<DesktopSessionRow>*>(lparam));
      if (!rows) return 0;
      g_session_rows = std::move(*rows);
      SendMessageW(g_sessions, LB_RESETCONTENT, 0, 0);
      for (std::size_t i = 0; i < g_session_rows.size(); ++i) {
        const std::wstring text = wide_text(g_session_rows[i].title);
        SendMessageW(g_sessions, LB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(text.c_str()));
        SendMessageW(g_sessions, LB_SETITEMDATA, static_cast<WPARAM>(i),
                     static_cast<LPARAM>(i));
        if (g_session_rows[i].active) {
          SendMessageW(g_sessions, LB_SETCURSEL, static_cast<WPARAM>(i), 0);
        }
      }
      if (g_session_rows.empty()) {
        SendMessageW(g_sessions, LB_SETCURSEL, static_cast<WPARAM>(-1), 0);
      }
      InvalidateRect(g_sessions, nullptr, TRUE);
      return 0;
    }
    case WM_DRAWITEM: {
      const auto* item = reinterpret_cast<DRAWITEMSTRUCT*>(lparam);
      if (item != nullptr && item->CtlID == kIdSessions) {
        draw_session_item(*item);
        return TRUE;
      }
      return DefWindowProcW(hwnd, message, wparam, lparam);
    }
    case kMsgChatDone: {
      std::unique_ptr<ChatDone> done(reinterpret_cast<ChatDone*>(lparam));
      g_chat_running.store(false);
      EnableWindow(g_send, TRUE);
      EnableWindow(g_cancel_chat, FALSE);
      if (!done) return 0;
      if (done->error.empty()) {
        if (!g_chat_streamed.load()) append_transcript(done->answer + "\n\n");
        else append_transcript("\n\n");
      } else {
        append_transcript("Error\n" + done->error + "\n\n");
      }
      set_window_text(g_status, done->error.empty() ? "Ready" : "Turn failed");
      poll_state();
      refresh_sessions();
      return 0;
    }
    case kMsgActionDone: {
      std::unique_ptr<ActionDone> done(reinterpret_cast<ActionDone*>(lparam));
      if (done) {
        set_window_text(g_status, done->status);
        if (!done->transcript.empty()) {
          set_window_text(g_transcript, done->transcript);
        }
      }
      poll_state();
      refresh_sessions();
      return 0;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX: {
      HDC device = reinterpret_cast<HDC>(wparam);
      SetTextColor(device, RGB(225, 235, 247));
      SetBkColor(device, message == WM_CTLCOLORSTATIC ? RGB(11, 17, 28) : RGB(7, 11, 18));
      return reinterpret_cast<LRESULT>(g_panel_brush);
    }
    case WM_ERASEBKGND: {
      RECT rect{};
      GetClientRect(hwnd, &rect);
      FillRect(reinterpret_cast<HDC>(wparam), &rect, g_background);
      return 1;
    }
    case WM_CLOSE:
      g_closing.store(true);
      KillTimer(hwnd, kPollTimer);
      if (g_client != nullptr) g_client->shutdown();
      DestroyWindow(hwnd);
      return 0;
    case WM_DESTROY:
      PostQuitMessage(0);
      return 0;
    default:
      return DefWindowProcW(hwnd, message, wparam, lparam);
  }
}

}  // namespace

int WINAPI WinMain(HINSTANCE instance, HINSTANCE, LPSTR, int) {
  std::vector<std::string> args;
  int wide_count = 0;
  LPWSTR* wide_args = CommandLineToArgvW(GetCommandLineW(), &wide_count);
  if (wide_args != nullptr) {
    for (int i = 1; i < wide_count; ++i) args.push_back(utf8_text(wide_args[i]));
    LocalFree(wide_args);
  }
  bool smoke = false;
  bool text_test = false;
  std::string open_id;
  std::vector<std::string> backend_args;
  for (std::size_t i = 0; i < args.size(); ++i) {
    const std::string& arg = args[i];
    if (arg == "--smoke") smoke = true;
    else if (arg == "--text-roundtrip") text_test = true;
    else if (arg == "--open" && i + 1 < args.size()) open_id = args[++i];
    else backend_args.push_back(arg);
  }

  enable_dpi_awareness();
  if (text_test) {
    if (!text_roundtrip()) {
      std::printf("windows text roundtrip: failed\n");
      return 1;
    }
    std::printf("windows text roundtrip: ok\n");
    return 0;
  }

  g_client_owner = std::make_unique<DesktopClient>();
  g_client = g_client_owner.get();
  DesktopClient& client = *g_client;
  std::string error;
  if (!client.launch(backend_args, &error)) {
    std::printf("desktop error: %s\n", error.c_str());
    if (!smoke) {
      MessageBoxW(nullptr, wide_text(error).c_str(), L"PS5 Harness",
                  MB_ICONERROR | MB_OK);
    }
    return 1;
  }

  if (smoke) {
    const Json state = client.state(&error);
    const Json node = client.get("/api/node", &error);
    std::printf("desktop smoke: ok node=%s model=%s\n",
                text_of(node["node"], "desktop").c_str(),
                text_of(state["model"], "unknown").c_str());
    OutputDebugStringW(L"desktop smoke: ok\n");
    client.shutdown();
    return error.empty() ? 0 : 1;
  }

  INITCOMMONCONTROLSEX controls{};
  controls.dwSize = sizeof controls;
  controls.dwICC = ICC_STANDARD_CLASSES;
  InitCommonControlsEx(&controls);

  WNDCLASSEXW window_class{};
  window_class.cbSize = sizeof window_class;
  window_class.lpfnWndProc = window_proc;
  window_class.hInstance = instance;
  window_class.hCursor =
      LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
  window_class.hbrBackground = nullptr;
  window_class.lpszClassName = L"PS5HarnessNativeWindow";
  if (RegisterClassExW(&window_class) == 0) {
    client.shutdown();
    return 1;
  }

  HWND window = CreateWindowExW(
      0, window_class.lpszClassName, L"PS5 Harness",
      WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, 1180, 760,
      nullptr, nullptr, instance, nullptr);
  if (window == nullptr) {
    client.shutdown();
    return 1;
  }

  // Ask DWM for a dark title bar on Windows 10/11. Failure is harmless on older
  // Windows and keeps the native system frame.
  if (HMODULE dwm = LoadLibraryW(L"dwmapi.dll")) {
    using SetAttribute = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    auto set_attribute = reinterpret_cast<SetAttribute>(
        reinterpret_cast<void*>(GetProcAddress(dwm, "DwmSetWindowAttribute")));
    if (set_attribute != nullptr) {
      BOOL dark = TRUE;
      if (FAILED(set_attribute(window, 20, &dark, sizeof dark))) {
        set_attribute(window, 19, &dark, sizeof dark);
      }
    }
    FreeLibrary(dwm);
  }

  ShowWindow(window, SW_SHOW);
  UpdateWindow(window);
  if (!open_id.empty()) open_session(open_id);
  MSG message{};
  while (GetMessageW(&message, nullptr, 0, 0) > 0) {
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }

  g_closing.store(true);
  client.shutdown();
  // Detached HTTP workers may still be returning. Keep the client storage
  // until process exit instead of destroying it under their feet.
  g_client_owner.release();
  DeleteObject(g_background);
  DeleteObject(g_panel_brush);
  DeleteObject(g_active_brush);
  return static_cast<int>(message.wParam);
}
