#include "ps5h/desktop_client.h"
#include "ps5h/desktop_access.h"
#include "ps5h/desktop_model.h"
#include "ps5h/desktop_sessions.h"
#include "history_flow.h"
#include "history_panel.h"

#include <windows.h>
#include <commctrl.h>
#include <objbase.h>
#include <richedit.h>
#include <shellapi.h>
#include <shlobj.h>

#include <atomic>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#if defined(PS5H_TEST_HOOKS)
#include "ps5h/paths.h"
#include "../../tests/peer_fixture.h"

#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#endif

namespace {

using ps5h::DesktopClient;
using ps5h::DesktopSessionRow;
using ps5h::Json;
using ps5h::win32::HistoryPanel;
using ps5h::win32::OpenResult;

constexpr int kSidebarWidth = 236;
constexpr int kInspectorWidth = 312;
constexpr COLORREF kBgColor = RGB(6, 6, 7);
constexpr COLORREF kPanelColor = RGB(9, 9, 10);
constexpr COLORREF kSurfaceColor = RGB(15, 15, 16);
constexpr COLORREF kRaisedColor = RGB(22, 22, 24);
constexpr COLORREF kActiveColor = RGB(16, 35, 60);
constexpr COLORREF kActiveLine = RGB(34, 55, 86);
constexpr COLORREF kHoverColor = RGB(26, 26, 28);
constexpr COLORREF kLineColor = RGB(36, 36, 39);
constexpr COLORREF kLineSoft = RGB(24, 24, 26);
constexpr COLORREF kInkColor = RGB(238, 244, 255);
constexpr COLORREF kMutedColor = RGB(158, 162, 170);
constexpr COLORREF kDimColor = RGB(104, 108, 116);
constexpr COLORREF kAccentColor = RGB(238, 244, 255);
constexpr COLORREF kGoodColor = RGB(130, 200, 160);
constexpr COLORREF kBadColor = RGB(238, 138, 138);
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
constexpr int kIdSessions = HistoryPanel::kControlId;
constexpr int kIdModelCombo = 116;
constexpr int kIdEffortCombo = 117;
constexpr int kIdReasoningCombo = 118;
constexpr int kIdOpenFolder = 119;
constexpr int kIdAccessButton = 120;
constexpr int kIdAccessMode = 121;
constexpr int kIdAccessPolicy = 122;
constexpr int kIdAccessApply = 123;
constexpr int kIdAccessCancel = 124;
constexpr int kIdPeerTask = 125;
constexpr int kIdAskPeer = 126;
constexpr int kIdPeerReply = 127;
constexpr int kIdAccessTitle = 2010;
constexpr int kIdAccessHelp = 2011;
constexpr int kIdAccessWarning = 2012;
constexpr int kIdAccessError = 2013;
constexpr int kIdModelLabel = 2007;
constexpr int kIdEffortLabel = 2008;
constexpr int kIdReasoningLabel = 2009;
constexpr int kIdBrandSub = 2014;
constexpr int kIdCrumb = 2015;
constexpr int kIdCenterTitle = 2016;
constexpr UINT kPollTimer = 1;
constexpr UINT kControlTimer = 2;
constexpr UINT kMsgSnapshot = WM_APP + 1;
constexpr UINT kMsgChatDone = WM_APP + 2;
constexpr UINT kMsgActionDone = WM_APP + 3;
constexpr UINT kMsgChatDelta = WM_APP + 4;
constexpr UINT kMsgSessions = WM_APP + 5;
constexpr UINT kMsgModelDone = WM_APP + 6;
constexpr UINT kMsgWorkspaceDone = WM_APP + 7;
constexpr UINT kMsgAccessDone = WM_APP + 8;
constexpr UINT kMsgPeerDone = WM_APP + 9;

DesktopClient* g_client = nullptr;
std::unique_ptr<DesktopClient> g_client_owner;
HWND g_window = nullptr;
HWND g_status = nullptr;
HWND g_transcript = nullptr;
HWND g_input = nullptr;
HWND g_send = nullptr;
HWND g_cancel_chat = nullptr;
HWND g_panel = nullptr;
HWND g_history_label = nullptr;
HistoryPanel g_history;
HWND g_peers = nullptr;
HWND g_peer_task = nullptr;
HWND g_ask_peer = nullptr;
HWND g_peer_reply = nullptr;
std::atomic<bool> g_peer_ask_running{false};
WNDPROC g_peer_task_proc = nullptr;
HWND g_use = nullptr;
HWND g_stop = nullptr;
HWND g_return = nullptr;
HWND g_open_folder = nullptr;
HWND g_access_button = nullptr;
HWND g_access_window = nullptr;
HWND g_access_mode = nullptr;
HWND g_access_policy = nullptr;
HWND g_access_apply = nullptr;
HWND g_access_warning = nullptr;
HWND g_access_error = nullptr;
ps5h::DesktopAccessState g_access_state;
HWND g_model_combo = nullptr;
HWND g_effort_combo = nullptr;
HWND g_reasoning_combo = nullptr;
std::vector<ps5h::DesktopModelChoice> g_model_choices;
ps5h::DesktopModelState g_model_state;
std::string g_model_choice_key;
std::vector<ps5h::DesktopEffortChoice> g_effort_choices;
std::string g_effort_choice_key;
bool g_syncing_model = false;
std::vector<std::string> g_launch_args;
Json g_last_state;
std::atomic<bool> g_ready{false};
std::atomic<bool> g_applying_model{false};
std::atomic<bool> g_switching_workspace{false};
HFONT g_font = nullptr;
HFONT g_font_medium = nullptr;
HFONT g_font_small = nullptr;
HFONT g_font_semibold = nullptr;
HFONT g_font_title = nullptr;
HFONT g_font_tiny = nullptr;
HFONT g_font_brand = nullptr;
HFONT g_font_inspector = nullptr;
HFONT g_font_input = nullptr;
HBRUSH g_background = nullptr;
HBRUSH g_panel_brush = nullptr;
HBRUSH g_surface_brush = nullptr;
HBRUSH g_raised_brush = nullptr;
int g_dpi = 96;
bool g_transcript_rich = false;
bool g_panel_rich = false;
std::string g_panel_markup;
std::unordered_set<HWND> g_hover_buttons;
WNDPROC g_input_proc = nullptr;
std::atomic<bool> g_polling{false};
std::atomic<bool> g_chat_running{false};
std::atomic<bool> g_chat_streamed{false};
std::atomic<bool> g_closing{false};
std::atomic<int> g_tab{kIdWorkspace};
std::vector<std::string> g_peer_names;
std::string g_approval_prompted;
void select_tab(int tab);

#if defined(PS5H_TEST_HOOKS)
std::unique_ptr<ps5h_test::PeerServer> g_control_peer;
#endif

#if defined(PS5H_TEST_HOOKS)
constexpr int kControlLargeMaxTokens = 65536;
constexpr int kControlLargeMaxOutputTokens = 65536;
constexpr int kControlLargeContextWindow = 1048576;
constexpr int kControlLargeTimeoutSeconds = 3600;
constexpr int kControlSmallMaxTokens = 1024;
constexpr int kControlSmallMaxOutputTokens = 1024;
constexpr int kControlSmallContextWindow = 32768;
constexpr int kControlSmallTimeoutSeconds = 45;
bool g_controls_test = false;
int g_control_step = 0;
DWORD g_control_deadline = 0;
std::string g_control_root;
std::string g_control_expected_model;
std::string g_control_test_folder;
bool g_control_rollback_seen = false;
bool g_control_restored_text_seen = false;
std::atomic<int> g_control_access_posts{0};
Json g_control_last_access_payload;
#endif

enum class Action { NewSession, Refresh, UseSelected, StopCompute, ForkSession, Checkpoint };

struct Snapshot {
  int tab = kIdWorkspace;
  bool have_state = false;
  Json state;
  ps5h::DesktopModelState model_state;
  std::vector<ps5h::DesktopModelChoice> model_choices;
  std::string model_key;
  std::string status;
  std::string panel;
  std::string transcript;
  std::vector<std::string> peer_names;
  bool use_enabled = false;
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

struct PeerAskDone {
  bool ok = false;
  std::string message;
};

struct ModelDone {
  bool ok = false;
  std::string message;
};

struct AccessDone {
  bool ok = false;
  std::string error;
};

struct WorkspaceDone {
  bool ok = false;
  bool restored = false;
  std::string path;
  std::string error;
  std::vector<std::string> args;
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
    out = "Harness\nStart a task below. Files and tools stay on this machine.\n";
  }
  return out;
}

std::string panel_line(char tag, const std::string& text) {
  return std::string(1, tag) + text + "\n";
}

bool panel_tag(char c) {
  return c == '#' || c == ':' || c == '=' || c == '!' || c == '-' || c == '~';
}

std::string group_number(long long value) {
  const bool negative = value < 0;
  std::string digits = std::to_string(negative ? -value : value);
  std::string out;
  for (std::size_t i = 0; i < digits.size(); ++i) {
    if (i > 0 && (digits.size() - i) % 3 == 0) out.push_back(',');
    out.push_back(digits[i]);
  }
  if (negative) out.insert(out.begin(), '-');
  return out;
}

std::string strip_panel_markup(const std::string& markup) {
  std::string out;
  std::size_t pos = 0;
  while (pos < markup.size()) {
    std::size_t end = markup.find('\n', pos);
    if (end == std::string::npos) end = markup.size();
    std::string line = markup.substr(pos, end - pos);
    if (!line.empty() && panel_tag(line[0])) line.erase(0, 1);
    out += line;
    if (end < markup.size()) out += '\n';
    pos = end + 1;
  }
  return out;
}

std::string render_workspace(const Json& state) {
  std::string out;
  out += panel_line('-',
                    "Your workspace is online. The harness runs on this "
                    "machine. Files, tools and session stay local.");
  out += panel_line('#', "Session");
  out += panel_line(':', "Messages");
  out += panel_line('=', group_number(static_cast<long long>(
                          state["context"]["messages"].as_number(0))));
  out += panel_line(':', "Context");
  out += panel_line('=',
                    group_number(static_cast<long long>(
                        state["context"]["chars"].as_number(0))) +
                        " / " +
                        group_number(static_cast<long long>(
                            state["context"]["limit"].as_number(0))));
  out += panel_line(':', "Steps");
  out += panel_line('=', group_number(static_cast<long long>(
                          state["usage"]["steps"].as_number(0))));
  return out;
}

std::string render_activity(const Json& state) {
  std::string out = panel_line('#', "Recent");
  const Json& events = state["events"];
  if (!events.is_array() || events.items().empty()) {
    return out + panel_line('-', "No activity yet.");
  }
  for (const Json& event : events.items()) {
    if (event.is_string()) {
      out += panel_line('~', "•  " + one_line(event.as_string(), 180));
    }
  }
  return out;
}

std::string render_tools(const Json& state, const Json& peers) {
  std::string out = panel_line('#', "Tools");
  const Json& tools = state["tools"];
  bool any_tool = false;
  if (tools.is_array()) {
    for (const Json& tool : tools.items()) {
      any_tool = true;
      out += panel_line('!', one_line(text_of(tool["name"]), 60));
      const std::string description =
          one_line(text_of(tool["description"]), 180);
      if (!description.empty()) out += panel_line('-', description);
    }
  }
  if (!any_tool) out += panel_line('-', "No tools registered.");
  out += panel_line('#', "Peers");
  const Json& peer_list = peers["peers"];
  if (!peer_list.is_array() || peer_list.items().empty()) {
    return out + panel_line('-', "No peers configured. Add them in the config file.");
  }
  for (const Json& peer : peer_list.items()) {
    out += panel_line('!', one_line(text_of(peer["name"]), 60) + " · " +
                               one_line(text_of(peer["platform"]), 40));
    std::string detail = one_line(text_of(peer["model"]), 80);
    if (detail.empty()) detail = one_line(text_of(peer["origin"]), 120);
    const std::string error = text_of(peer["error"]);
    if (!error.empty()) detail = one_line(error, 160);
    if (!detail.empty()) out += panel_line('-', detail);
  }
  return out;
}

std::string render_compute(const Json& compute, const Json& peers) {
  std::string out = panel_line('#', "LAN compute");
  const bool enabled = compute["enabled"].as_bool(false);
  out += panel_line('#', "This machine");
  out += panel_line(':', "Local model");
  out += panel_line('=', enabled ? "Shared" : "Not shared");
  out += panel_line('-', enabled
                            ? "Ready for peer requests · " +
                                  one_line(text_of(compute["model"], ""), 100)
                            : "Start this node with --share-compute and --local-model");
  out += panel_line(':', "Model");
  out += panel_line('=', one_line(text_of(compute["model"], "no local model"), 100));
  const std::string route = text_of(compute["route"]);
  out += panel_line(':', "Route");
  out += panel_line('=', one_line(route.empty() ? "configured provider" : route, 120));
  if (compute["busy"].as_bool(false)) {
    out += panel_line('~', "Busy with a peer request.");
  }
  out += panel_line('#', "Peer compute");
  const Json& peer_list = peers["peers"];
  const std::vector<std::string> choices =
      ps5h::desktop_compute_peer_names(peers);
  bool found = false;
  if (!choices.empty()) {
    out += panel_line('!', "Auto (LAN pool)");
    out += panel_line('=', "Any reachable shared peer; retries another if busy");
  }
  if (peer_list.is_array()) {
    for (const Json& peer : peer_list.items()) {
      if (!peer["compute"].as_bool(false)) continue;
      found = true;
      out += panel_line('!', one_line(text_of(peer["name"]), 60));
      out += panel_line('=', one_line(
                               text_of(peer["compute_model"], "on-device model"), 100));
    }
  }
  if (!found) {
    out += panel_line('-',
                      choices.empty()
                          ? "No peer sessions are configured. Add them in the config file."
                          : "No peer advertises shared compute yet. Start the other "
                            "node with --share-compute and --local-model, then refresh.");
  } else {
    out += panel_line('-', "Select Auto (LAN pool) or a peer, then choose Use selected.");
  }
  out += panel_line('-', "Only the model is shared. Files, tools and session stay local.");
  return out;
}

std::string render_model(const Json& model, const Json& state) {
  const ps5h::DesktopModelState current =
      ps5h::desktop_model_state(model, state);
  std::string out = panel_line('#', "Provider");
  out += panel_line(':', "Model");
  out += panel_line('=', current.model.empty() ? std::string("unknown")
                                                : current.model);
  out += panel_line(':', "Base URL");
  out += panel_line('=', current.base_url.empty() ? std::string("unknown")
                                                   : current.base_url);
  out += panel_line(':', "Mode");
  out += panel_line('=', text_of(state["mode"], "full"));
  out += panel_line(':', "Reply budget");
  out += panel_line('=', ps5h::desktop_effort_label(
                            current, ps5h::desktop_effort_index(current)));
  out += panel_line(':', "Reasoning effort");
  out += panel_line('=', ps5h::desktop_reasoning_label(current.reasoning_effort));
  if (!current.compute_peer.empty()) {
    out += panel_line('~', "This session uses peer compute from " +
                               current.compute_peer + ".");
    out += panel_line('-', "Files and tools stay on this machine.");
  } else {
    out += panel_line('~', "This session uses its configured provider.");
  }
  const std::vector<ps5h::DesktopModelChoice> choices =
      ps5h::desktop_model_choices(model, state);
  if (choices.size() > 1) {
    out += panel_line('#', "More models");
    const std::size_t limit = choices.size() < 13 ? choices.size() : 13;
    for (std::size_t i = 1; i < limit; ++i) {
      out += panel_line('-', "• " + choices[i].label);
    }
  }
  out += panel_line('-', "Change Model, Effort and Reasoning in the "
                        "sidebar pickers. They apply to the next turn and stay "
                        "after a restart.");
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
  (void)peers;
  const std::string sandbox = text_of(state["sandbox"]["label"],
                                      text_of(state["mode"], "full"));
  const std::string policy = text_of(state["sandbox"]["approval_policy"], "never");
  return sandbox + " · approvals " + policy + " · " +
         text_of(state["model"], "not configured");
}

int S(int value) { return MulDiv(value, g_dpi, 96); }

void fill_rect_color(HDC dc, const RECT& rc, COLORREF color) {
  if (rc.right <= rc.left || rc.bottom <= rc.top) return;
  const HBRUSH brush = CreateSolidBrush(color);
  FillRect(dc, &rc, brush);
  DeleteObject(brush);
}

void adjust_window_rect(RECT* rc, DWORD style) {
  if (HMODULE user = GetModuleHandleW(L"user32.dll")) {
    using ForDpi = BOOL(WINAPI*)(LPRECT, DWORD, BOOL, DWORD, UINT);
    auto for_dpi = reinterpret_cast<ForDpi>(reinterpret_cast<void*>(
        GetProcAddress(user, "AdjustWindowRectExForDpi")));
    if (for_dpi != nullptr &&
        for_dpi(rc, style, FALSE, 0, static_cast<UINT>(g_dpi))) {
      return;
    }
  }
  AdjustWindowRectEx(rc, style, FALSE, 0);
}

HFONT make_ui_font(int pixels, int weight) {
  return CreateFontW(-pixels, 0, 0, 0, weight, FALSE, FALSE, FALSE,
                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                     CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
}

void fill_rounded(HDC dc, const RECT& rc, int radius, COLORREF fill,
                  bool border, COLORREF border_color) {
  if (rc.right <= rc.left || rc.bottom <= rc.top) return;
  const HBRUSH brush = CreateSolidBrush(fill);
  const HPEN pen = CreatePen(PS_SOLID, 1, border ? border_color : fill);
  const HGDIOBJ old_brush = SelectObject(dc, brush);
  const HGDIOBJ old_pen = SelectObject(dc, pen);
  RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, radius * 2, radius * 2);
  SelectObject(dc, old_pen);
  SelectObject(dc, old_brush);
  DeleteObject(pen);
  DeleteObject(brush);
}

void draw_label(HDC dc, const std::wstring& text, const RECT& rc, HFONT font,
                COLORREF color, UINT flags) {
  if (font == nullptr) return;
  const HGDIOBJ old = SelectObject(dc, font);
  SetBkMode(dc, TRANSPARENT);
  SetTextColor(dc, color);
  RECT box = rc;
  DrawTextW(dc, text.c_str(), -1, &box, flags | DT_NOPREFIX);
  SelectObject(dc, old);
}

void apply_dark_titlebar(HWND window) {
  if (HMODULE dwm = LoadLibraryW(L"dwmapi.dll")) {
    using SetAttribute = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    auto set_attribute = reinterpret_cast<SetAttribute>(
        reinterpret_cast<void*>(GetProcAddress(dwm, "DwmSetWindowAttribute")));
    if (set_attribute != nullptr) {
      BOOL dark = TRUE;
      if (FAILED(set_attribute(window, 20, &dark, sizeof dark))) {
        set_attribute(window, 19, &dark, sizeof dark);
      }
      DWORD corners = 2;
      set_attribute(window, 33, &corners, sizeof corners);
    }
    FreeLibrary(dwm);
  }
}

void set_control_theme(HWND control, const wchar_t* theme) {
  if (control == nullptr) return;
  if (HMODULE ux = LoadLibraryW(L"uxtheme.dll")) {
    using SetTheme = HRESULT(WINAPI*)(HWND, LPCWSTR, LPCWSTR);
    auto apply = reinterpret_cast<SetTheme>(
        reinterpret_cast<void*>(GetProcAddress(ux, "SetWindowTheme")));
    if (apply != nullptr) apply(control, theme, nullptr);
    FreeLibrary(ux);
  }
}

enum class ButtonKind { Primary, Secondary, Ghost, Nav };

ButtonKind button_kind(int id, bool dialog) {
  if (id == kIdNewSession || id == kIdSend || id == kIdAccessApply) {
    return ButtonKind::Primary;
  }
  if (dialog) return ButtonKind::Secondary;
  if (id == kIdWorkspace || id == kIdActivity || id == kIdTools ||
      id == kIdCompute || id == kIdModel) {
    return ButtonKind::Nav;
  }
  if (id == kIdCancelChat || id == kIdRefresh || id == kIdForkSession ||
      id == kIdCheckpoint || id == kIdUse || id == kIdStop ||
      id == kIdReturn || id == kIdOpenFolder || id == kIdAccessButton ||
      id == kIdAskPeer) {
    return ButtonKind::Ghost;
  }
  return ButtonKind::Secondary;
}

void draw_owner_button(const DRAWITEMSTRUCT& item, bool dialog) {
  const int id = static_cast<int>(item.CtlID);
  const ButtonKind kind = button_kind(id, dialog);
  const bool disabled = (item.itemState & ODS_DISABLED) != 0;
  const bool pressed = (item.itemState & ODS_SELECTED) != 0;
  const bool hover = g_hover_buttons.count(item.hwndItem) != 0;
  const bool active = kind == ButtonKind::Nav && g_tab.load() == id;
  RECT rc = item.rcItem;
  COLORREF fill = kBgColor;
  COLORREF border = kLineColor;
  COLORREF text = kInkColor;
  bool draw_border = false;
  const bool in_panel = dialog || id == kIdRefresh || id == kIdForkSession ||
                        id == kIdCheckpoint || id == kIdUse ||
                        id == kIdStop || id == kIdReturn || id == kIdAskPeer;
  const COLORREF parent_bg = in_panel ? kPanelColor : kBgColor;
  if (kind == ButtonKind::Primary) {
    if (disabled) {
      fill = kRaisedColor;
      text = kDimColor;
    } else if (pressed) {
      fill = RGB(207, 215, 228);
      text = kBgColor;
    } else if (hover) {
      fill = RGB(255, 255, 255);
      text = kBgColor;
    } else {
      fill = kInkColor;
      text = kBgColor;
    }
  } else if (kind == ButtonKind::Secondary) {
    draw_border = true;
    if (disabled) {
      fill = parent_bg;
      border = kLineSoft;
      text = kDimColor;
    } else if (pressed) {
      fill = kSurfaceColor;
      border = kLineColor;
      text = kInkColor;
    } else if (hover) {
      fill = kHoverColor;
      border = kLineColor;
      text = kInkColor;
    } else {
      fill = parent_bg;
      border = kLineColor;
      text = kMutedColor;
    }
  } else if (kind == ButtonKind::Nav) {
    if (active) {
      fill = kActiveColor;
      text = kInkColor;
    } else if (hover || pressed) {
      fill = kHoverColor;
      text = kInkColor;
    } else {
      fill = parent_bg;
      text = kMutedColor;
    }
  } else {
    fill = parent_bg;
    if (disabled) text = kDimColor;
    else if (hover || pressed) {
      fill = kHoverColor;
      text = kInkColor;
    } else {
      text = kMutedColor;
    }
  }
  fill_rect_color(item.hDC, rc, parent_bg);
  const int radius = kind == ButtonKind::Nav ? S(5) : S(6);
  fill_rounded(item.hDC, rc, radius, fill, draw_border, border);
  if (active) {
    RECT bar{rc.left, rc.top + S(8), rc.left + S(2), rc.bottom - S(8)};
    fill_rect_color(item.hDC, bar, kAccentColor);
  }
  wchar_t title[512]{};
  GetWindowTextW(item.hwndItem, title, 511);
  RECT text_rect = rc;
  UINT flags = DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS;
  const bool quick_action = id == kIdOpenFolder || id == kIdAccessButton;
  if (kind == ButtonKind::Nav) {
    text_rect.left += S(14);
    text_rect.right -= S(8);
    flags |= DT_LEFT;
  } else if (kind == ButtonKind::Ghost && quick_action) {
    text_rect.left += S(6);
    text_rect.right -= S(4);
    flags |= DT_LEFT;
  } else {
    text_rect.left += S(4);
    text_rect.right -= S(4);
    flags |= DT_CENTER;
  }
  HFONT font = (kind == ButtonKind::Primary || active)
                   ? g_font_semibold
                   : g_font_medium;
  draw_label(item.hDC, title, text_rect, font, text, flags);
}

void draw_owner_combo(const DRAWITEMSTRUCT& item) {
  wchar_t buffer[512]{};
  const bool closed = item.itemID == static_cast<UINT>(-1);
  const int index = closed
                        ? static_cast<int>(SendMessageW(item.hwndItem, CB_GETCURSEL, 0, 0))
                        : static_cast<int>(item.itemID);
  if (index >= 0) {
    SendMessageW(item.hwndItem, CB_GETLBTEXT, static_cast<WPARAM>(index),
                 reinterpret_cast<LPARAM>(buffer));
  }
  RECT rc = item.rcItem;
  if (closed) {
    fill_rect_color(item.hDC, rc, kBgColor);
    fill_rounded(item.hDC, rc, S(6), kSurfaceColor, true, kLineColor);
    RECT text_rect = rc;
    text_rect.left += S(10);
    text_rect.right -= S(26);
    draw_label(item.hDC, buffer, text_rect, g_font_medium, kInkColor,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    const HPEN pen = CreatePen(PS_SOLID, 1, kMutedColor);
    const HGDIOBJ old = SelectObject(item.hDC, pen);
    const int cx = rc.right - S(16);
    const int cy = (rc.top + rc.bottom) / 2;
    MoveToEx(item.hDC, cx - S(4), cy - S(2), nullptr);
    LineTo(item.hDC, cx, cy + S(2));
    LineTo(item.hDC, cx + S(4), cy - S(2));
    SelectObject(item.hDC, old);
    DeleteObject(pen);
  } else {
    const bool selected = (item.itemState & ODS_SELECTED) != 0;
    const HBRUSH brush = CreateSolidBrush(selected ? kActiveColor : kSurfaceColor);
    FillRect(item.hDC, &rc, brush);
    DeleteObject(brush);
    RECT text_rect = rc;
    text_rect.left += S(10);
    text_rect.right -= S(8);
    draw_label(item.hDC, buffer, text_rect, g_font,
               selected ? kInkColor : kMutedColor,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
  }
}

LRESULT CALLBACK button_subclass(HWND hwnd, UINT message, WPARAM wparam,
                                 LPARAM lparam, UINT_PTR id, DWORD_PTR) {
  switch (message) {
    case WM_MOUSEMOVE:
      if (g_hover_buttons.insert(hwnd).second) {
        TRACKMOUSEEVENT track{};
        track.cbSize = sizeof track;
        track.dwFlags = TME_LEAVE;
        track.hwndTrack = hwnd;
        TrackMouseEvent(&track);
        InvalidateRect(hwnd, nullptr, TRUE);
      }
      break;
    case WM_MOUSELEAVE:
      g_hover_buttons.erase(hwnd);
      InvalidateRect(hwnd, nullptr, TRUE);
      break;
    case WM_NCDESTROY:
      g_hover_buttons.erase(hwnd);
      RemoveWindowSubclass(hwnd, button_subclass, id);
      break;
    default:
      break;
  }
  return DefSubclassProc(hwnd, message, wparam, lparam);
}

void attach_button(HWND button) {
  if (button != nullptr) {
    SetWindowSubclass(button, button_subclass, 1, 0);
  }
}

// Ownerdraw comboboxes still get a themed dropdown button from the system.
// Paint the whole closed control so the arrow button matches the dark card
// on every Windows version and under Wine.
LRESULT CALLBACK combo_subclass(HWND hwnd, UINT message, WPARAM wparam,
                                LPARAM lparam, UINT_PTR id, DWORD_PTR) {
  switch (message) {
    case WM_ERASEBKGND:
      return 1;
    case WM_PAINT: {
      PAINTSTRUCT paint{};
      HDC dc = BeginPaint(hwnd, &paint);
      RECT rc{};
      GetClientRect(hwnd, &rc);
      fill_rect_color(dc, rc, kBgColor);
      fill_rounded(dc, rc, S(6), kSurfaceColor, true, kLineColor);
      const int index = static_cast<int>(
          SendMessageW(hwnd, CB_GETCURSEL, 0, 0));
      wchar_t buffer[512]{};
      if (index >= 0) {
        SendMessageW(hwnd, CB_GETLBTEXT, static_cast<WPARAM>(index),
                     reinterpret_cast<LPARAM>(buffer));
      }
      RECT text_rect = rc;
      text_rect.left += S(10);
      text_rect.right -= S(26);
      const bool enabled = IsWindowEnabled(hwnd) != FALSE;
      draw_label(dc, buffer, text_rect, g_font_medium,
                 enabled ? kInkColor : kDimColor,
                 DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
      const HPEN pen = CreatePen(PS_SOLID, 1, enabled ? kMutedColor : kDimColor);
      const HGDIOBJ old = SelectObject(dc, pen);
      const int cx = rc.right - S(16);
      const int cy = (rc.top + rc.bottom) / 2;
      MoveToEx(dc, cx - S(4), cy - S(2), nullptr);
      LineTo(dc, cx, cy + S(2));
      LineTo(dc, cx + S(4), cy - S(2));
      SelectObject(dc, old);
      DeleteObject(pen);
      EndPaint(hwnd, &paint);
      return 0;
    }
    case WM_NCDESTROY:
      RemoveWindowSubclass(hwnd, combo_subclass, id);
      break;
    default:
      break;
  }
  return DefSubclassProc(hwnd, message, wparam, lparam);
}

void attach_combo(HWND combo) {
  if (combo != nullptr) {
    SetWindowSubclass(combo, combo_subclass, 2, 0);
  }
}

// Native EDIT, RichEdit and LISTBOX scrollbars ignore the dark window theme
// on Windows 10 and under Wine. Paint a slim dark scrollbar over the native
// non-client strip; hit testing and automation messages stay standard.
void paint_dark_scrollbar(HWND hwnd) {
  if (hwnd == nullptr ||
      (GetWindowLongW(hwnd, GWL_STYLE) & WS_VSCROLL) == 0) {
    return;
  }
  RECT wr{};
  RECT cr{};
  if (!GetWindowRect(hwnd, &wr) || !GetClientRect(hwnd, &cr)) return;
  POINT org{0, 0};
  ClientToScreen(hwnd, &org);
  const int left = org.x - wr.left + cr.right;
  const int right = wr.right - wr.left;
  const int top = org.y - wr.top;
  const int bottom = org.y - wr.top + cr.bottom;
  const int width = right - left;
  if (width <= 0 || bottom <= top) return;
  HDC dc = GetWindowDC(hwnd);
  if (dc == nullptr) return;
  const COLORREF track_color =
      (hwnd == g_panel || hwnd == g_peers) ? kPanelColor : kBgColor;
  const RECT strip{left, top, right, bottom};
  fill_rect_color(dc, strip, track_color);
  fill_rect_color(dc, RECT{left, top, left + 1, bottom}, kLineSoft);
  const int arrow = width < S(16) ? width : S(16);
  SCROLLINFO info{};
  info.cbSize = sizeof info;
  info.fMask = SIF_ALL;
  GetScrollInfo(hwnd, SB_VERT, &info);
  const int span = info.nMax - info.nMin + 1;
  const bool scrollable =
      info.nPage > 0 && span > static_cast<int>(info.nPage);
  const RECT track{left + 1, top + arrow, right, bottom - arrow};
  fill_rect_color(dc, track, track_color);
  if (scrollable && track.bottom > track.top) {
    const int track_len = track.bottom - track.top;
    const int range = span - static_cast<int>(info.nPage);
    int thumb_len = static_cast<int>(
        static_cast<long long>(track_len) * info.nPage / span);
    if (thumb_len < S(20)) thumb_len = S(20);
    if (thumb_len > track_len) thumb_len = track_len;
    const int pos = info.nPos - info.nMin;
    int offset = range > 0 ? (track_len - thumb_len) * pos / range : 0;
    if (offset < 0) offset = 0;
    if (offset > track_len - thumb_len) offset = track_len - thumb_len;
    RECT thumb{left + 2, track.top + offset, right - 2,
               track.top + offset + thumb_len};
    fill_rounded(dc, thumb, S(3), RGB(45, 47, 52), false, RGB(45, 47, 52));
  }
  const HPEN pen =
      CreatePen(PS_SOLID, 1, scrollable ? kMutedColor : kDimColor);
  const HGDIOBJ old = SelectObject(dc, pen);
  const int cx = (left + right) / 2;
  int cy = top + arrow / 2;
  MoveToEx(dc, cx - S(3), cy + S(1), nullptr);
  LineTo(dc, cx, cy - S(2));
  LineTo(dc, cx + S(3), cy + S(1));
  cy = bottom - arrow / 2;
  MoveToEx(dc, cx - S(3), cy - S(1), nullptr);
  LineTo(dc, cx, cy + S(2));
  LineTo(dc, cx + S(3), cy - S(1));
  SelectObject(dc, old);
  DeleteObject(pen);
  ReleaseDC(hwnd, dc);
}

LRESULT CALLBACK scroll_subclass(HWND hwnd, UINT message, WPARAM wparam,
                                 LPARAM lparam, UINT_PTR id, DWORD_PTR) {
  if (message == WM_NCDESTROY) {
    RemoveWindowSubclass(hwnd, scroll_subclass, id);
    return DefSubclassProc(hwnd, message, wparam, lparam);
  }
  const LRESULT result = DefSubclassProc(hwnd, message, wparam, lparam);
  if (message == WM_PAINT || message == WM_NCPAINT ||
      message == WM_VSCROLL || message == WM_SIZE) {
    paint_dark_scrollbar(hwnd);
  }
  return result;
}

void attach_scrollbar(HWND control) {
  if (control != nullptr) {
    SetWindowSubclass(control, scroll_subclass, 3, 0);
  }
}

void apply_transcript_theme() {
  if (g_transcript == nullptr || !g_transcript_rich) return;
  const std::wstring raw = wide_text(window_text(g_transcript));
  std::wstring text;
  text.reserve(raw.size());
  for (wchar_t ch : raw) {
    if (ch != L'\r') text.push_back(ch);
  }
  CHARRANGE saved{};
  SendMessageW(g_transcript, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&saved));
  CHARFORMAT2W format{};
  format.cbSize = sizeof format;
  format.dwMask = CFM_FACE | CFM_SIZE | CFM_COLOR | CFM_WEIGHT | CFM_BOLD;
  format.yHeight = MulDiv(14, 1440, 96);
  format.crTextColor = kInkColor;
  format.wWeight = FW_NORMAL;
  format.dwEffects = 0;
  lstrcpynW(format.szFaceName, L"Segoe UI", LF_FACESIZE);
  SendMessageW(g_transcript, EM_SETCHARFORMAT, SCF_DEFAULT,
               reinterpret_cast<LPARAM>(&format));
  SendMessageW(g_transcript, EM_SETCHARFORMAT, SCF_ALL,
               reinterpret_cast<LPARAM>(&format));
  PARAFORMAT2 reset{};
  reset.cbSize = sizeof reset;
  reset.dwMask = PFM_SPACEBEFORE | PFM_SPACEAFTER;
  SendMessageW(g_transcript, EM_SETPARAFORMAT, 0,
               reinterpret_cast<LPARAM>(&reset));
  std::size_t pos = 0;
  while (pos <= text.size()) {
    std::size_t end = text.find(L'\n', pos);
    if (end == std::wstring::npos) end = text.size();
    const std::wstring line = text.substr(pos, end - pos);
    COLORREF color = 0;
    bool role = true;
    if (line == L"You" || line == L"YOU" || line == L"you") {
      color = kInkColor;
    } else if (line == L"Harness" || line == L"HARNESS") {
      color = kMutedColor;
    } else if (line == L"Error" || line == L"ERROR") {
      color = kBadColor;
    } else {
      role = false;
    }
    if (role) {
      CHARRANGE range{static_cast<LONG>(pos), static_cast<LONG>(end)};
      SendMessageW(g_transcript, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&range));
      CHARFORMAT2W header = format;
      header.crTextColor = color;
      header.yHeight = MulDiv(11, 1440, 96);
      header.wWeight = FW_SEMIBOLD;
      header.dwEffects = CFE_BOLD;
      SendMessageW(g_transcript, EM_SETCHARFORMAT, SCF_SELECTION,
                   reinterpret_cast<LPARAM>(&header));
      PARAFORMAT2 paragraph{};
      paragraph.cbSize = sizeof paragraph;
      paragraph.dwMask = PFM_SPACEBEFORE | PFM_SPACEAFTER;
      paragraph.dySpaceBefore =
          MulDiv(pos == 0 ? 0 : 12, 1440, 96);
      paragraph.dySpaceAfter = MulDiv(3, 1440, 96);
      SendMessageW(g_transcript, EM_SETPARAFORMAT, 0,
                   reinterpret_cast<LPARAM>(&paragraph));
    }
    if (end == text.size()) break;
    pos = end + 1;
  }
  LONG caret = saved.cpMax;
  if (caret < 0 || caret > static_cast<LONG>(text.size())) {
    caret = static_cast<LONG>(text.size());
  }
  CHARRANGE restore{caret, caret};
  SendMessageW(g_transcript, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&restore));
  SendMessageW(g_transcript, EM_SETCHARFORMAT, SCF_SELECTION,
               reinterpret_cast<LPARAM>(&format));
  SendMessageW(g_transcript, EM_SCROLLCARET, 0, 0);
}

// Apply the small line-tag vocabulary used by the inspector pages: section
// headings, captions, values, item titles and body copy.
void apply_panel_theme(const std::string& markup) {
  if (g_panel == nullptr || !g_panel_rich) return;
  CHARFORMAT2W base{};
  base.cbSize = sizeof base;
  base.dwMask = CFM_FACE | CFM_SIZE | CFM_COLOR | CFM_WEIGHT | CFM_BOLD;
  base.yHeight = MulDiv(13, 1440, 96);
  base.crTextColor = kMutedColor;
  base.wWeight = FW_NORMAL;
  base.dwEffects = 0;
  lstrcpynW(base.szFaceName, L"Segoe UI", LF_FACESIZE);
  SendMessageW(g_panel, EM_SETCHARFORMAT, SCF_DEFAULT,
               reinterpret_cast<LPARAM>(&base));
  SendMessageW(g_panel, EM_SETCHARFORMAT, SCF_ALL,
               reinterpret_cast<LPARAM>(&base));
  std::size_t mpos = 0;
  std::size_t ppos = 0;
  while (mpos < markup.size()) {
    std::size_t mend = markup.find('\n', mpos);
    if (mend == std::string::npos) mend = markup.size();
    std::string line = markup.substr(mpos, mend - mpos);
    char tag = 0;
    if (!line.empty() && panel_tag(line[0])) {
      tag = line[0];
      line.erase(0, 1);
    }
    CHARFORMAT2W format = base;
    int pixels = 13;
    int before = 0;
    int after = 4;
    if (tag == '#') {
      format.crTextColor = kMutedColor;
      format.wWeight = FW_SEMIBOLD;
      format.dwEffects = CFE_BOLD;
      pixels = 10;
      before = 16;
      after = 3;
    } else if (tag == ':') {
      format.crTextColor = kDimColor;
      format.wWeight = FW_NORMAL;
      format.dwEffects = 0;
      pixels = 10;
      before = 8;
      after = 1;
    } else if (tag == '=') {
      format.crTextColor = kInkColor;
      format.wWeight = FW_SEMIBOLD;
      format.dwEffects = CFE_BOLD;
      pixels = 15;
      before = 1;
      after = 6;
    } else if (tag == '!') {
      format.crTextColor = kInkColor;
      format.wWeight = FW_SEMIBOLD;
      format.dwEffects = CFE_BOLD;
      pixels = 13;
      before = 8;
      after = 1;
    } else if (tag == '~') {
      format.crTextColor = RGB(197, 200, 207);
      format.wWeight = FW_NORMAL;
      format.dwEffects = 0;
      pixels = 13;
      before = 2;
      after = 2;
    }
    format.yHeight = MulDiv(pixels, 1440, 96);
    CHARRANGE range{static_cast<LONG>(ppos),
                    static_cast<LONG>(ppos + line.size())};
    SendMessageW(g_panel, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&range));
    SendMessageW(g_panel, EM_SETCHARFORMAT, SCF_SELECTION,
                 reinterpret_cast<LPARAM>(&format));
    PARAFORMAT2 paragraph{};
    paragraph.cbSize = sizeof paragraph;
    paragraph.dwMask = PFM_SPACEBEFORE | PFM_SPACEAFTER;
    paragraph.dySpaceBefore = MulDiv(before, 1440, 96);
    paragraph.dySpaceAfter = MulDiv(after, 1440, 96);
    SendMessageW(g_panel, EM_SETPARAFORMAT, 0,
                 reinterpret_cast<LPARAM>(&paragraph));
    ppos += line.size() + 1;
    if (mend >= markup.size()) break;
    mpos = mend + 1;
  }
  CHARRANGE top{0, 0};
  SendMessageW(g_panel, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&top));
  SendMessageW(g_panel, EM_SCROLLCARET, 0, 0);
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
  if (g_switching_workspace.load()) return;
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
    snapshot->have_state = state.is_object();
    snapshot->state = state;
    snapshot->model_state = ps5h::desktop_model_state(model, state);
    snapshot->model_choices = ps5h::desktop_model_choices(model, state);
    snapshot->model_key =
        ps5h::desktop_model_choice_key(snapshot->model_choices);
    if (!error.empty() && state.is_null()) {
      snapshot->status = "Backend error: " + error;
      snapshot->panel = panel_line('-', "Backend error: " + error);
      snapshot->transcript = "Error\n" + error;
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
    else snapshot->panel = render_workspace(state);
    if (tab == kIdTools) {
      snapshot->peer_names = ps5h::desktop_peer_names(peers);
    } else if (tab == kIdCompute) {
      snapshot->peer_names = ps5h::desktop_compute_peer_names(peers);
      snapshot->use_enabled = ps5h::desktop_compute_peer_ready(peers);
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

int combo_index(HWND combo) {
  return static_cast<int>(SendMessageW(combo, CB_GETCURSEL, 0, 0));
}

#if defined(PS5H_TEST_HOOKS)
std::string combo_item_text(HWND combo, int index) {
  const int length =
      static_cast<int>(SendMessageW(combo, CB_GETLBTEXTLEN, index, 0));
  if (length <= 0) return std::string();
  std::wstring text(static_cast<std::size_t>(length) + 1, L'\0');
  if (SendMessageW(combo, CB_GETLBTEXT, static_cast<WPARAM>(index),
                   reinterpret_cast<LPARAM>(text.data())) <= 0) {
    return std::string();
  }
  text.resize(static_cast<std::size_t>(length));
  return utf8_text(text);
}
#endif

// The three sidebar pickers read the same GET /api/model object as the PS5
// page and the macOS window. The list is rebuilt only when its contents change,
// so a two-second poll does not close an open dropdown.
void sync_model_controls(
    const ps5h::DesktopModelState& state,
    const std::vector<ps5h::DesktopModelChoice>& choices,
    const std::string& key) {
  if (g_model_combo == nullptr || g_effort_combo == nullptr ||
      g_reasoning_combo == nullptr) {
    return;
  }
  g_syncing_model = true;
  if (key != g_model_choice_key) {
    g_model_choice_key = key;
    g_model_choices = choices;
    SendMessageW(g_model_combo, CB_RESETCONTENT, 0, 0);
    for (const ps5h::DesktopModelChoice& choice : g_model_choices) {
      const std::wstring label = wide_text(choice.label);
      SendMessageW(g_model_combo, CB_ADDSTRING, 0,
                   reinterpret_cast<LPARAM>(label.c_str()));
    }
    if (SendMessageW(g_model_combo, CB_GETCOUNT, 0, 0) > 0) {
      SendMessageW(g_model_combo, CB_SETCURSEL, 0, 0);
    }
  }
  g_model_state = state;
  // Rebuild the reply-budget rows when the model's published ceiling or the
  // stored value changes, so a larger model reaches its own maximum.
  const std::vector<ps5h::DesktopEffortChoice> effortChoices =
      ps5h::desktop_effort_choices(state);
  std::string effortKey;
  for (const ps5h::DesktopEffortChoice& choice : effortChoices) {
    effortKey += choice.label;
    effortKey += '\n';
  }
  if (effortKey != g_effort_choice_key) {
    g_effort_choice_key = effortKey;
    g_effort_choices = effortChoices;
    SendMessageW(g_effort_combo, CB_RESETCONTENT, 0, 0);
    for (const ps5h::DesktopEffortChoice& choice : g_effort_choices) {
      const std::wstring label = wide_text(choice.label);
      SendMessageW(g_effort_combo, CB_ADDSTRING, 0,
                   reinterpret_cast<LPARAM>(label.c_str()));
    }
  }
  SendMessageW(g_effort_combo, CB_SETCURSEL,
               static_cast<WPARAM>(ps5h::desktop_effort_index(state)), 0);
  SendMessageW(g_reasoning_combo, CB_SETCURSEL,
               static_cast<WPARAM>(ps5h::desktop_reasoning_index(
                   state.reasoning_effort)),
               0);
  g_syncing_model = false;
}

// A refused or failed change returns the pickers to the values the backend
// still has. CB_SETCURSEL sends no notification, so this cannot loop.
void reset_model_combos() {
  if (g_model_combo == nullptr) return;
  g_syncing_model = true;
  SendMessageW(g_model_combo, CB_SETCURSEL, 0, 0);
  SendMessageW(g_effort_combo, CB_SETCURSEL,
               static_cast<WPARAM>(
                   ps5h::desktop_effort_index(g_model_state)),
               0);
  SendMessageW(g_reasoning_combo, CB_SETCURSEL,
               static_cast<WPARAM>(ps5h::desktop_reasoning_index(
                   g_model_state.reasoning_effort)),
               0);
  g_syncing_model = false;
}

void apply_model_fields(const Json& payload, const std::string& status,
                        const std::string& failure_prefix) {
  if (g_chat_running.load()) {
    set_window_text(g_status, "Wait for the running turn");
    reset_model_combos();
    return;
  }
  if (g_switching_workspace.load()) {
    set_window_text(g_status, "Wait for the folder to open");
    reset_model_combos();
    return;
  }
  if (g_applying_model.exchange(true)) {
    set_window_text(g_status, "A model change is already running");
    reset_model_combos();
    return;
  }
  set_window_text(g_status, status);
  std::thread([payload, failure_prefix] {
    std::string error;
    const Json reply = g_client->apply_model(payload, &error);
    const bool ok = error.empty() && reply["ok"].as_bool(false);
    auto done = std::make_unique<ModelDone>();
    done->ok = ok;
    if (!ok) {
      std::string reason = error;
      if (reason.empty()) {
        reason = reply["error"].as_string("model update failed");
      }
      done->message = failure_prefix + reason;
    }
    if (!g_closing.load() && g_window != nullptr) {
      PostMessageW(g_window, kMsgModelDone, 0,
                   reinterpret_cast<LPARAM>(done.release()));
    }
  }).detach();
}

void model_picked() {
  if (g_syncing_model) return;
  const int index = combo_index(g_model_combo);
  if (index <= 0 ||
      static_cast<std::size_t>(index) >= g_model_choices.size()) {
    reset_model_combos();
    return;
  }
  const Json payload = ps5h::desktop_model_choice_body(
      g_model_choices[static_cast<std::size_t>(index)], g_model_state);
  apply_model_fields(payload, "Switching model...", "Model change failed: ");
}

void effort_picked() {
  if (g_syncing_model) return;
  bool ok = false;
  const Json payload = ps5h::desktop_effort_body(
      g_model_state, combo_index(g_effort_combo), &ok);
  if (!ok) {
    reset_model_combos();
    return;
  }
  apply_model_fields(payload, "Setting reply budget...",
                     "Reply budget change failed: ");
}

void reasoning_picked() {
  if (g_syncing_model) return;
  bool ok = false;
  const Json payload =
      ps5h::desktop_reasoning_body(combo_index(g_reasoning_combo), &ok);
  if (!ok) {
    reset_model_combos();
    return;
  }
  apply_model_fields(payload, "Setting reasoning effort...",
                     "Reasoning change failed: ");
}

std::string browse_for_folder() {
  BROWSEINFOW info{};
  info.hwndOwner = g_window;
  info.lpszTitle = L"Choose a project folder for reads, writes and project files.";
  info.ulFlags = BIF_RETURNONLYFSDIRS | BIF_USENEWUI | BIF_NEWDIALOGSTYLE;
  LPITEMIDLIST item = SHBrowseForFolderW(&info);
  if (item == nullptr) return std::string();
  wchar_t path[MAX_PATH]{};
  const bool ok = SHGetPathFromIDListW(item, path) != FALSE;
  CoTaskMemFree(item);
  return ok ? utf8_text(path) : std::string();
}

// The Open folder control restarts the backend on the chosen workspace, as the
// macOS window does. A folder the harness rejects restarts the previous one.
void switch_workspace(const std::string& path) {
  if (path.empty()) return;
  if (!g_ready.load()) {
    set_window_text(g_status, "Wait for the harness");
    return;
  }
  if (g_chat_running.load()) {
    set_window_text(g_status, "Wait for the running turn");
    return;
  }
  if (g_applying_model.load()) {
    set_window_text(g_status, "Wait for the model change");
    return;
  }
  bool idle = false;
  if (!g_switching_workspace.compare_exchange_strong(idle, true)) return;
  g_ready.store(false);
  EnableWindow(g_send, FALSE);
  EnableWindow(g_input, FALSE);
  EnableWindow(g_cancel_chat, FALSE);
  EnableWindow(g_open_folder, FALSE);
  EnableWindow(g_access_button, FALSE);
  EnableWindow(g_model_combo, FALSE);
  EnableWindow(g_effort_combo, FALSE);
  EnableWindow(g_reasoning_combo, FALSE);
  set_window_text(g_status, "Opening " + path + "...");
  const std::vector<std::string> previous = g_launch_args;
  const std::vector<std::string> next =
      ps5h::desktop_workspace_args(previous, path);
  std::thread([previous, next, path] {
    std::string error;
    g_client->shutdown();
    const bool ok = g_client->launch(next, &error);
    bool restored = false;
    if (!ok) {
      std::string retry_error;
      g_client->shutdown();
      restored = g_client->launch(previous, &retry_error);
    }
    auto done = std::make_unique<WorkspaceDone>();
    done->ok = ok;
    done->restored = restored;
    done->path = path;
    done->error = error;
    done->args = ok ? next : previous;
    if (!g_closing.load() && g_window != nullptr) {
      PostMessageW(g_window, kMsgWorkspaceDone, 0,
                   reinterpret_cast<LPARAM>(done.release()));
    }
  }).detach();
}

LRESULT CALLBACK access_proc(HWND hwnd, UINT message, WPARAM wparam,
                             LPARAM lparam);

void close_access_window() {
  if (g_access_window == nullptr) return;
  HWND window = g_access_window;
  g_access_window = nullptr;
  g_access_mode = nullptr;
  g_access_policy = nullptr;
  g_access_apply = nullptr;
  g_access_warning = nullptr;
  g_access_error = nullptr;
  DestroyWindow(window);
  EnableWindow(g_window, TRUE);
  SetForegroundWindow(g_window);
}

void open_access_window() {
  if (g_access_window != nullptr) {
    SetForegroundWindow(g_access_window);
    return;
  }
  if (!g_ready.load()) {
    set_window_text(g_status, "Wait for the harness");
    return;
  }
  if (g_chat_running.load()) {
    set_window_text(g_status, "Wait for the running turn");
    return;
  }
  if (g_switching_workspace.load()) {
    set_window_text(g_status, "Wait for the folder to open");
    return;
  }
  WNDCLASSEXW window_class{};
  window_class.cbSize = sizeof window_class;
  window_class.lpfnWndProc = access_proc;
  window_class.hInstance = GetModuleHandleW(nullptr);
  window_class.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
  window_class.hbrBackground = g_panel_brush;
  window_class.lpszClassName = L"PS5HAccessWindow";
  RegisterClassExW(&window_class);

  RECT owner{};
  GetWindowRect(g_window, &owner);
  const int width = S(460);
  const int height = S(340);
  const int x = owner.left + (owner.right - owner.left - width) / 2;
  const int y = owner.top + (owner.bottom - owner.top - height) / 2;
  g_access_window = CreateWindowExW(
      WS_EX_DLGMODALFRAME, L"PS5HAccessWindow", L"Sandbox and approvals",
      WS_POPUP | WS_CAPTION | WS_SYSMENU, x, y, width, height, g_window,
      nullptr, GetModuleHandleW(nullptr), nullptr);
  if (g_access_window == nullptr) {
    set_window_text(g_status, "Could not open the access window");
    return;
  }
  apply_dark_titlebar(g_access_window);
  auto child = [&](const wchar_t* type, const wchar_t* text, DWORD style,
                   DWORD exstyle, int id, int left, int top, int control_width,
                   int control_height, HFONT font) {
    HWND control = CreateWindowExW(
        exstyle, type, text, WS_CHILD | WS_VISIBLE | style, left, top,
        control_width, control_height, g_access_window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
        GetModuleHandleW(nullptr), nullptr);
    if (control != nullptr && font != nullptr) {
      SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    }
    return control;
  };
  const DWORD label_style = SS_LEFT | SS_NOPREFIX | SS_ENDELLIPSIS | SS_CENTERIMAGE;
  child(L"STATIC", L"Access for this workspace", label_style, 0, kIdAccessTitle,
        S(24), S(22), S(412), S(28), g_font_inspector);
  child(L"STATIC",
        L"The change applies to the next tool call. A running turn keeps its access.",
        label_style, 0, kIdAccessHelp, S(24), S(54), S(412), S(20), g_font_small);
  child(L"STATIC", L"SANDBOX", label_style, 0, 0, S(24), S(90), S(412), S(14),
        g_font_tiny);
  g_access_mode = child(
      L"COMBOBOX", L"",
      CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL |
          WS_TABSTOP,
      0, kIdAccessMode, S(24), S(106), S(412), S(200), g_font_medium);
  child(L"STATIC", L"APPROVALS", label_style, 0, 0, S(24), S(150), S(412), S(14),
        g_font_tiny);
  g_access_policy = child(
      L"COMBOBOX", L"",
      CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL |
          WS_TABSTOP,
      0, kIdAccessPolicy, S(24), S(166), S(412), S(200), g_font_medium);
  set_control_theme(g_access_mode, L"DarkMode_CFD");
  set_control_theme(g_access_policy, L"DarkMode_CFD");
  SendMessageW(g_access_mode, CB_SETITEMHEIGHT, 0, S(25));
  SendMessageW(g_access_mode, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), S(25));
  SendMessageW(g_access_policy, CB_SETITEMHEIGHT, 0, S(25));
  SendMessageW(g_access_policy, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), S(25));
  const auto& modes = ps5h::desktop_access_modes();
  for (const auto& option : modes) {
    const std::wstring label = wide_text(option.label);
    SendMessageW(g_access_mode, CB_ADDSTRING, 0,
                 reinterpret_cast<LPARAM>(label.c_str()));
  }
  const auto& approvals = ps5h::desktop_access_approvals();
  for (const auto& option : approvals) {
    const std::wstring label = wide_text(option.label);
    SendMessageW(g_access_policy, CB_ADDSTRING, 0,
                 reinterpret_cast<LPARAM>(label.c_str()));
  }
  const std::string mode =
      g_last_state["sandbox"]["mode"].as_string("workspace-write");
  const std::string policy =
      g_last_state["sandbox"]["approval_policy"].as_string("never");
  g_access_state = ps5h::desktop_access_state(mode, policy);
  int mode_index = 0;
  int policy_index = 0;
  for (std::size_t i = 0; i < modes.size(); ++i) {
    if (modes[i].id == g_access_state.sandbox) mode_index = static_cast<int>(i);
  }
  for (std::size_t i = 0; i < approvals.size(); ++i) {
    if (approvals[i].id == g_access_state.approvals) {
      policy_index = static_cast<int>(i);
    }
  }
  SendMessageW(g_access_mode, CB_SETCURSEL, static_cast<WPARAM>(mode_index), 0);
  SendMessageW(g_access_policy, CB_SETCURSEL,
               static_cast<WPARAM>(policy_index), 0);
  g_access_warning = child(
      L"STATIC",
      L"Full access removes the file boundary. Click Allow full access to confirm.",
      label_style, 0, kIdAccessWarning, S(24), S(204), S(412), S(32),
      g_font_small);
  ShowWindow(g_access_warning, SW_HIDE);
  g_access_error = child(L"STATIC", L"", label_style, 0, kIdAccessError, S(24),
                         S(240), S(412), S(28), g_font_small);
  g_access_apply = child(L"BUTTON", L"Apply access", BS_OWNERDRAW, 0,
                         kIdAccessApply, width - S(24) - S(128) - S(8) - S(84),
                         S(282), S(128), S(32), g_font_semibold);
  attach_button(g_access_apply);
  HWND cancel = child(L"BUTTON", L"Cancel", BS_OWNERDRAW, 0, kIdAccessCancel,
                      width - S(24) - S(84), S(282), S(84), S(32),
                      g_font_medium);
  attach_button(cancel);
  set_window_text(g_access_apply, g_access_state.apply_label);
  ShowWindow(g_access_warning,
             g_access_state.show_warning ? SW_SHOW : SW_HIDE);
  EnableWindow(g_window, FALSE);
  ShowWindow(g_access_window, SW_SHOW);
  UpdateWindow(g_access_window);
  SetForegroundWindow(g_access_window);
  SetFocus(g_access_mode);
}

void apply_access_from_window() {
  if (g_access_window == nullptr || g_access_mode == nullptr ||
      g_access_policy == nullptr) {
    return;
  }
  if (g_chat_running.load()) {
    set_window_text(g_access_error, "Wait for the running turn");
    return;
  }
  if (g_switching_workspace.load()) {
    set_window_text(g_access_error, "Wait for the folder to open");
    return;
  }
  const int mode_index = combo_index(g_access_mode);
  const int policy_index = combo_index(g_access_policy);
  if (mode_index < 0 || mode_index > 2 || policy_index < 0 ||
      policy_index > 2) {
    set_window_text(g_access_error, "Choose a sandbox and an approval policy");
    return;
  }
  const auto& modes = ps5h::desktop_access_modes();
  const auto& approvals = ps5h::desktop_access_approvals();
  const std::string mode = modes[static_cast<std::size_t>(mode_index)].id;
  const std::string policy =
      approvals[static_cast<std::size_t>(policy_index)].id;
  const std::string current =
      g_last_state["sandbox"]["mode"].as_string("workspace-write");
  g_access_state = ps5h::desktop_access_select_sandbox(g_access_state, mode);
  g_access_state =
      ps5h::desktop_access_select_approvals(g_access_state, policy);
  ps5h::DesktopAccessApply applied =
      ps5h::desktop_access_apply(g_access_state, current);
  g_access_state = applied.state;
  set_window_text(g_access_apply, g_access_state.apply_label);
  ShowWindow(g_access_warning,
             g_access_state.show_warning ? SW_SHOW : SW_HIDE);
  if (!applied.send) return;
  Json payload = applied.payload;
  EnableWindow(g_access_apply, FALSE);
  set_window_text(g_access_error, "");
  set_window_text(g_status, "Updating access...");
  std::thread([payload] {
#if defined(PS5H_TEST_HOOKS)
    g_control_last_access_payload = payload;
    g_control_access_posts.fetch_add(1);
#endif
    std::string error;
    const Json reply = g_client->apply_access(payload, &error);
    auto done = std::make_unique<AccessDone>();
    done->ok = error.empty() && reply["ok"].as_bool(false);
    if (!done->ok) {
      done->error = error.empty()
                        ? reply["error"].as_string("access update failed")
                        : error;
    }
    if (!g_closing.load() && g_window != nullptr) {
      PostMessageW(g_window, kMsgAccessDone, 0,
                   reinterpret_cast<LPARAM>(done.release()));
    }
  }).detach();
}

LRESULT CALLBACK access_proc(HWND hwnd, UINT message, WPARAM wparam,
                             LPARAM lparam) {
  switch (message) {
    case WM_COMMAND: {
      const int id = LOWORD(wparam);
      if (id == kIdAccessApply) apply_access_from_window();
      else if (id == kIdAccessCancel) close_access_window();
      else if (id == kIdAccessMode && HIWORD(wparam) == CBN_SELCHANGE) {
        const int index = combo_index(g_access_mode);
        const auto& modes = ps5h::desktop_access_modes();
        if (index >= 0 && static_cast<std::size_t>(index) < modes.size()) {
          g_access_state = ps5h::desktop_access_select_sandbox(
              g_access_state, modes[static_cast<std::size_t>(index)].id);
          set_window_text(g_access_apply, g_access_state.apply_label);
          ShowWindow(g_access_warning,
                     g_access_state.show_warning ? SW_SHOW : SW_HIDE);
        }
      } else if (id == kIdAccessPolicy &&
                 HIWORD(wparam) == CBN_SELCHANGE) {
        const int index = combo_index(g_access_policy);
        const auto& approvals = ps5h::desktop_access_approvals();
        if (index >= 0 &&
            static_cast<std::size_t>(index) < approvals.size()) {
          g_access_state = ps5h::desktop_access_select_approvals(
              g_access_state, approvals[static_cast<std::size_t>(index)].id);
        }
      }
      return 0;
    }
    case WM_DRAWITEM: {
      const auto* item = reinterpret_cast<DRAWITEMSTRUCT*>(lparam);
      if (item == nullptr) return 0;
      if (item->CtlType == ODT_COMBOBOX) {
        draw_owner_combo(*item);
        return TRUE;
      }
      if (item->CtlType == ODT_BUTTON) {
        draw_owner_button(*item, true);
        return TRUE;
      }
      return DefWindowProcW(hwnd, message, wparam, lparam);
    }
    case WM_MEASUREITEM: {
      auto* item = reinterpret_cast<MEASUREITEMSTRUCT*>(lparam);
      if (item != nullptr && item->CtlType == ODT_COMBOBOX) {
        item->itemHeight = S(25);
        return TRUE;
      }
      return DefWindowProcW(hwnd, message, wparam, lparam);
    }
    case WM_PAINT: {
      PAINTSTRUCT paint{};
      HDC dc = BeginPaint(hwnd, &paint);
      RECT client{};
      GetClientRect(hwnd, &client);
      FillRect(dc, &client, g_panel_brush);
      EndPaint(hwnd, &paint);
      return 0;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT: {
      HDC device = reinterpret_cast<HDC>(wparam);
      const HWND control = reinterpret_cast<HWND>(lparam);
      const int control_id = control != nullptr ? GetDlgCtrlID(control) : 0;
      COLORREF color = kMutedColor;
      if (control_id == kIdAccessTitle) color = kInkColor;
      else if (control_id == kIdAccessError) color = kBadColor;
      else if (control_id == 0) color = kDimColor;
      SetTextColor(device, color);
      SetBkColor(device, kPanelColor);
      return reinterpret_cast<LRESULT>(g_panel_brush);
    }
    case WM_ERASEBKGND: {
      RECT rect{};
      GetClientRect(hwnd, &rect);
      FillRect(reinterpret_cast<HDC>(wparam), &rect, g_panel_brush);
      return 1;
    }
    case WM_CLOSE:
      close_access_window();
      return 0;
    case WM_DESTROY:
      g_access_window = nullptr;
      g_access_mode = nullptr;
      g_access_policy = nullptr;
      g_access_apply = nullptr;
      g_access_warning = nullptr;
      g_access_error = nullptr;
      g_access_state = ps5h::DesktopAccessState{};
      EnableWindow(g_window, TRUE);
      return 0;
    default:
      return DefWindowProcW(hwnd, message, wparam, lparam);
  }
}

void open_folder_pressed() {
  if (!g_ready.load() || g_switching_workspace.load()) {
    set_window_text(g_status, "Wait for the harness");
    return;
  }
  if (g_chat_running.load()) {
    set_window_text(g_status, "Wait for the running turn");
    return;
  }
  if (g_applying_model.load()) {
    set_window_text(g_status, "Wait for the model change");
    return;
  }
  std::string folder;
#if defined(PS5H_TEST_HOOKS)
  if (!g_control_test_folder.empty()) {
    folder = g_control_test_folder;
    g_control_test_folder.clear();
  }
#endif
  if (folder.empty()) folder = browse_for_folder();
  if (!folder.empty()) switch_workspace(folder);
}

#if defined(PS5H_TEST_HOOKS)
void seed_control_workspace(const std::filesystem::path& workspace) {
  std::error_code ignored;
  std::filesystem::create_directories(workspace / ".ps5h" / "sessions",
                                      ignored);
  Json record = Json::object();
  record["version"] = 2;
  record["session"] = "sess-win-controls";
  const std::string canonical = ps5h::canonical_path(workspace.string());
  record["cwd"] = canonical.empty() ? workspace.string() : canonical;
  record["updated"] = static_cast<long long>(std::time(nullptr));
  Json messages = Json::array();
  Json user = Json::object();
  user["role"] = "user";
  user["content"] = "control workspace marker";
  Json answer = Json::object();
  answer["role"] = "assistant";
  answer["content"] = "control workspace answer";
  messages.push_back(std::move(user));
  messages.push_back(std::move(answer));
  record["messages"] = std::move(messages);
  std::ofstream file(workspace / ".ps5h" / "sessions" /
                         "sess-win-controls.json",
                     std::ios::binary | std::ios::trunc);
  file << record.dump();
}

void control_finish(int code) {
  KillTimer(g_window, kControlTimer);
  if (g_client != nullptr) g_client->shutdown();
  if (g_control_peer != nullptr) {
    g_control_peer->stop();
    g_control_peer.reset();
  }
  if (!g_control_root.empty()) {
    const char* keep = std::getenv("PS5H_CONTROL_KEEP");
    if (keep == nullptr || *keep == '\0') {
      std::error_code ignored;
      std::filesystem::remove_all(g_control_root, ignored);
    }
  }
  std::fflush(stdout);
  std::exit(code);
}

void control_fail(const std::string& reason) {
  std::fprintf(stderr, "windows controls: %s\n", reason.c_str());
  control_finish(1);
}

void control_pick(HWND combo, int index) {
  SendMessageW(combo, CB_SETCURSEL, static_cast<WPARAM>(index), 0);
  SendMessageW(g_window, WM_COMMAND,
               MAKEWPARAM(GetDlgCtrlID(combo), CBN_SELCHANGE),
               reinterpret_cast<LPARAM>(combo));
}

bool control_rows_in(const std::string& suffix) {
  for (const DesktopSessionRow& row : g_history.rows()) {
    if (row.cwd.size() >= suffix.size() &&
        row.cwd.compare(row.cwd.size() - suffix.size(), suffix.size(),
                        suffix) == 0) {
      return true;
    }
  }
  return false;
}

bool control_provider_matches(const Json& state, int max_tokens,
                              int max_output_tokens, int context_window,
                              int timeout_seconds, const char* reasoning) {
  const Json& provider = state["provider"];
  return provider["max_tokens"].as_number() == max_tokens &&
         provider["max_output_tokens"].as_number() == max_output_tokens &&
         provider["context_window"].as_number() == context_window &&
         provider["request_timeout_seconds"].as_number() == timeout_seconds &&
         provider["reasoning_effort"].as_string() == reasoning;
}

bool control_context_matches(const Json& state, int context_window,
                             int max_output_tokens) {
  return state["context"]["limit"].as_number() ==
         static_cast<double>((context_window - max_output_tokens) * 4);
}

std::string control_timeout_reason(int step) {
  switch (step) {
    case 5:
      return "folder rollback must show the restored status, keep the ws2 "
             "session row, and re-enable input and send within 45s";
    case 7:
      return "first Apply must show the warning, send no request, and leave "
             "workspace-write/never";
    case 8:
      return "second Apply must send one request and land "
             "full-access/manual";
    case 10:
      return "restore Apply must send one request and land "
             "workspace-write/never";
    case 11:
      return "model capability clamp: max_output_tokens/context_window/"
             "request_timeout_seconds/reasoning_effort (the backend did not "
             "keep " +
             std::to_string(kControlLargeMaxOutputTokens) + "/" +
             std::to_string(kControlLargeContextWindow) + "/" +
             std::to_string(kControlLargeTimeoutSeconds) + "/xhigh)";
    case 12:
      return "model capability clamp: max_tokens (the backend did not keep " +
             std::to_string(kControlLargeMaxTokens) + ")";
    case 13:
      return "model capability clamp: max_tokens/context_window (the backend "
             "did not keep the small model's " +
             std::to_string(kControlSmallMaxTokens) + "/" +
             std::to_string(kControlSmallContextWindow) + ")";
    case 14:
      return "Auto (LAN pool) must be visible and enabled after the peer probe";
    case 15:
      return "selecting Auto (LAN pool) must route compute to auto";
    case 16:
      return "stopping peer compute must return to the configured model";
    case 17:
      return "Tools must list the configured peer and show the peer ask controls";
    case 18:
      return "the native peer ask must return the fixture echo";
    default:
      return "timeout waiting for backend state";
  }
}

// Drives the real comboboxes and the real Open folder handler through the same
// WM_COMMAND messages a person produces. Each step waits for the backend, not
// for a widget title.
void control_tick() {
  if (GetTickCount() > g_control_deadline) {
    std::fprintf(stderr,
                 "windows controls: timeout step=%d ready=%d models=%d "
                 "model=%s expected=%s rows=%zu rollback=%d posts=%d status=%s\n",
                 g_control_step, g_ready.load() ? 1 : 0,
                 static_cast<int>(
                     SendMessageW(g_model_combo, CB_GETCOUNT, 0, 0)),
                 g_last_state["provider"]["model"].as_string("none").c_str(),
                 g_control_expected_model.c_str(), g_history.rows().size(),
                 g_control_rollback_seen ? 1 : 0,
                 g_control_access_posts.load(),
                 window_text(g_status).c_str());
    control_fail(control_timeout_reason(g_control_step));
    return;
  }
  switch (g_control_step) {
    case 0: {
      if (!g_ready.load() ||
          SendMessageW(g_model_combo, CB_GETCOUNT, 0, 0) < 2 ||
          !g_last_state["provider"].is_object()) {
        break;
      }
      const std::string current_model =
          g_last_state["provider"]["model"].as_string();
      const int count = static_cast<int>(
          SendMessageW(g_model_combo, CB_GETCOUNT, 0, 0));
      const int synced = static_cast<int>(g_model_choices.size());
      const int limit = count < synced ? count : synced;

      int pick = -1;
      for (int i = 1; i < limit; ++i) {
        const std::string& candidate =
            g_model_choices[static_cast<std::size_t>(i)].model;
        if (!candidate.empty() && candidate != current_model) {
          g_control_expected_model = candidate;
          pick = i;
          break;
        }
      }
      if (pick < 0) {
        control_fail("the model picker has no model different from " +
                     current_model);
        return;
      }
      control_pick(g_model_combo, pick);
      g_control_step = 1;
      g_control_deadline = GetTickCount() + 15000;
      break;
    }
    case 1: {
      if (g_last_state["provider"]["model"].as_string() !=
          g_control_expected_model) {
        break;
      }
      control_pick(g_effort_combo, 2);
      g_control_step = 2;
      g_control_deadline = GetTickCount() + 15000;
      break;
    }
    case 2: {
      if (g_last_state["provider"]["max_tokens"].as_number() != 4096.0) break;
      control_pick(g_reasoning_combo,
                   ps5h::desktop_reasoning_index("high"));
      g_control_step = 3;
      g_control_deadline = GetTickCount() + 15000;
      break;
    }
    case 3: {
      if (g_last_state["provider"]["reasoning_effort"].as_string() !=
          "high") {
        break;
      }
      g_control_test_folder =
          (std::filesystem::path(g_control_root) / "ws2").string();
      SendMessageW(g_window, WM_COMMAND,
                   MAKEWPARAM(kIdOpenFolder, BN_CLICKED),
                   reinterpret_cast<LPARAM>(g_open_folder));
      g_control_step = 4;
      g_control_deadline = GetTickCount() + 45000;
      break;
    }
    case 4: {
      if (!g_ready.load() || !control_rows_in("ws2")) break;
      if (!IsWindowEnabled(g_input) || !IsWindowEnabled(g_send)) break;
      g_control_test_folder =
          (std::filesystem::path(g_control_root) / "missing").string();
      SendMessageW(g_window, WM_COMMAND,
                   MAKEWPARAM(kIdOpenFolder, BN_CLICKED),
                   reinterpret_cast<LPARAM>(g_open_folder));
      g_control_step = 5;
      g_control_deadline = GetTickCount() + 45000;
      break;
    }
    case 5: {
      if (window_text(g_status).find("restored") != std::string::npos) {
        g_control_restored_text_seen = true;
      }
      if (!g_control_restored_text_seen) break;
      if (!g_ready.load() || !g_control_rollback_seen) break;
      if (!control_rows_in("ws2") || !IsWindowEnabled(g_input) ||
          !IsWindowEnabled(g_send)) {
        break;
      }
      SendMessageW(g_window, WM_COMMAND,
                   MAKEWPARAM(kIdAccessButton, BN_CLICKED),
                   reinterpret_cast<LPARAM>(g_access_button));
      g_control_step = 6;
      g_control_deadline = GetTickCount() + 20000;
      break;
    }
    case 6: {
      if (g_access_window == nullptr || g_access_mode == nullptr ||
          g_access_policy == nullptr) {
        break;
      }
      SendMessageW(g_access_mode, CB_SETCURSEL, 2, 0);
      SendMessageW(g_access_window, WM_COMMAND,
                   MAKEWPARAM(kIdAccessMode, CBN_SELCHANGE),
                   reinterpret_cast<LPARAM>(g_access_mode));
      SendMessageW(g_access_policy, CB_SETCURSEL, 2, 0);
      SendMessageW(g_access_window, WM_COMMAND,
                   MAKEWPARAM(kIdAccessPolicy, CBN_SELCHANGE),
                   reinterpret_cast<LPARAM>(g_access_policy));
      SendMessageW(g_access_window, WM_COMMAND,
                   MAKEWPARAM(kIdAccessApply, BN_CLICKED),
                   reinterpret_cast<LPARAM>(g_access_apply));
      g_control_step = 7;
      g_control_deadline = GetTickCount() + 10000;
      break;
    }
    case 7: {
      // The first click must only show the warning and must not send.
      if (g_control_access_posts.load() != 0) {
        control_fail(
            "first Apply on full access sent a request before the warning "
            "was confirmed");
        return;
      }
      if (g_access_window == nullptr ||
          !g_access_state.full_confirm_pending || !g_access_state.show_warning ||
          window_text(g_access_apply) != "Allow full access") {
        break;
      }
      if (g_last_state["sandbox"]["mode"].as_string() != "workspace-write" ||
          g_last_state["sandbox"]["approval_policy"].as_string() != "never") {
        break;
      }
      std::fprintf(stderr,
                   "windows controls: first_apply warning=1 posts=0 "
                   "state=workspace-write/never\n");
      SendMessageW(g_access_window, WM_COMMAND,
                   MAKEWPARAM(kIdAccessApply, BN_CLICKED),
                   reinterpret_cast<LPARAM>(g_access_apply));
      g_control_step = 8;
      g_control_deadline = GetTickCount() + 20000;
      break;
    }
    case 8: {
      if (g_access_window != nullptr) break;
      if (g_control_access_posts.load() != 1) break;
      if (!g_control_last_access_payload["confirm"].as_bool(false) ||
          g_control_last_access_payload["sandbox"].as_string() !=
              "full-access" ||
          g_control_last_access_payload["approvals"].as_string() != "manual") {
        break;
      }
      if (g_last_state["sandbox"]["mode"].as_string() != "full-access" ||
          g_last_state["sandbox"]["approval_policy"].as_string() != "manual") {
        break;
      }
      std::fprintf(stderr,
                   "windows controls: second_apply posts=1 payload=%s "
                   "state=full-access/manual\n",
                   g_control_last_access_payload.dump().c_str());
      SendMessageW(g_window, WM_COMMAND,
                   MAKEWPARAM(kIdAccessButton, BN_CLICKED),
                   reinterpret_cast<LPARAM>(g_access_button));
      g_control_step = 9;
      g_control_deadline = GetTickCount() + 20000;
      break;
    }
    case 9: {
      if (g_access_window == nullptr || g_access_mode == nullptr ||
          g_access_policy == nullptr) {
        break;
      }
      SendMessageW(g_access_mode, CB_SETCURSEL, 1, 0);
      SendMessageW(g_access_window, WM_COMMAND,
                   MAKEWPARAM(kIdAccessMode, CBN_SELCHANGE),
                   reinterpret_cast<LPARAM>(g_access_mode));
      SendMessageW(g_access_policy, CB_SETCURSEL, 0, 0);
      SendMessageW(g_access_window, WM_COMMAND,
                   MAKEWPARAM(kIdAccessPolicy, CBN_SELCHANGE),
                   reinterpret_cast<LPARAM>(g_access_policy));
      SendMessageW(g_access_window, WM_COMMAND,
                   MAKEWPARAM(kIdAccessApply, BN_CLICKED),
                   reinterpret_cast<LPARAM>(g_access_apply));
      g_control_step = 10;
      g_control_deadline = GetTickCount() + 20000;
      break;
    }
    case 10: {
      if (g_access_window != nullptr) break;
      if (g_control_access_posts.load() != 2) break;
      if (g_control_last_access_payload["confirm"].is_bool() ||
          g_control_last_access_payload["sandbox"].as_string() !=
              "workspace-write" ||
          g_control_last_access_payload["approvals"].as_string() != "never") {
        break;
      }
      if (g_last_state["sandbox"]["mode"].as_string() != "workspace-write" ||
          g_last_state["sandbox"]["approval_policy"].as_string() != "never") {
        break;
      }
      std::fprintf(stderr,
                   "windows controls: restore posts=2 payload=%s "
                   "state=workspace-write/never\n",
                   g_control_last_access_payload.dump().c_str());
      // Publish model limits through the same form update the window uses,
      // then prove the real effort picker can reach the advertised ceiling.
      Json limits = Json::object();
      limits["max_tokens"] = 0.0;
      limits["max_output_tokens"] =
          static_cast<double>(kControlLargeMaxOutputTokens);
      limits["context_window"] =
          static_cast<double>(kControlLargeContextWindow);
      limits["request_timeout_seconds"] =
          static_cast<double>(kControlLargeTimeoutSeconds);
      limits["reasoning_effort"] = "xhigh";
      apply_model_fields(limits, "Applying model limits...",
                         "Model limits failed: ");
      g_control_step = 11;
      g_control_deadline = GetTickCount() + 20000;
      break;
    }
    case 11: {
      if (!control_provider_matches(g_last_state, 0,
                                    kControlLargeMaxOutputTokens,
                                    kControlLargeContextWindow,
                                    kControlLargeTimeoutSeconds, "xhigh")) {
        break;
      }
      // The transcript budget follows the model's own window and reply
      // ceiling.
      if (!control_context_matches(g_last_state, kControlLargeContextWindow,
                                   kControlLargeMaxOutputTokens)) {
        break;
      }
      const std::vector<ps5h::DesktopEffortChoice> rows =
          ps5h::desktop_effort_choices(g_model_state);
      const int count =
          static_cast<int>(SendMessageW(g_effort_combo, CB_GETCOUNT, 0, 0));
      const std::string last_label =
          count > 0 ? combo_item_text(g_effort_combo, count - 1)
                    : std::string();
      if (count != static_cast<int>(rows.size()) || rows.empty() ||
          rows.back().max_tokens != kControlLargeMaxOutputTokens ||
          last_label != rows.back().label) {
        control_fail(
            "model capability clamp: max_output_tokens (the effort picker "
            "has no model-max row for 65536: rows=" +
            std::to_string(count) + " last=\"" + last_label + "\")");
        return;
      }
      bool effort_ok = false;
      const Json effort_body =
          ps5h::desktop_effort_body(g_model_state, count - 1, &effort_ok);
      if (!effort_ok || effort_body["max_tokens"].as_number() !=
                            static_cast<double>(kControlLargeMaxTokens)) {
        control_fail(
            "model capability clamp: max_tokens (model-max row does not "
            "send 65536): " +
            effort_body.dump());
        return;
      }
      SendMessageW(g_effort_combo, CB_SETCURSEL, count - 1, 0);
      SendMessageW(g_window, WM_COMMAND,
                   MAKEWPARAM(kIdEffortCombo, CBN_SELCHANGE),
                   reinterpret_cast<LPARAM>(g_effort_combo));
      g_control_step = 12;
      g_control_deadline = GetTickCount() + 20000;
      break;
    }
    case 12: {
      const Json& provider = g_last_state["provider"];
      if (provider["max_tokens"].as_number() != kControlLargeMaxTokens) {
        break;
      }
      std::fprintf(stderr,
                   "windows controls: large model budget=%s context=%s "
                   "timeout=%s reasoning=%s\n",
                   provider["max_tokens"].dump().c_str(),
                   provider["context_window"].dump().c_str(),
                   provider["request_timeout_seconds"].dump().c_str(),
                   provider["reasoning_effort"].dump().c_str());
      // The same path must keep a small model's own smaller values.
      Json smaller = Json::object();
      smaller["max_tokens"] = static_cast<double>(kControlSmallMaxTokens);
      smaller["max_output_tokens"] =
          static_cast<double>(kControlSmallMaxOutputTokens);
      smaller["context_window"] =
          static_cast<double>(kControlSmallContextWindow);
      smaller["request_timeout_seconds"] =
          static_cast<double>(kControlSmallTimeoutSeconds);
      smaller["reasoning_effort"] = "low";
      apply_model_fields(smaller, "Applying small model limits...",
                         "Small model limits failed: ");
      g_control_step = 13;
      g_control_deadline = GetTickCount() + 20000;
      break;
    }
    case 13: {
      if (!control_provider_matches(g_last_state, kControlSmallMaxTokens,
                                    kControlSmallMaxOutputTokens,
                                    kControlSmallContextWindow,
                                    kControlSmallTimeoutSeconds, "low")) {
        break;
      }
      if (!control_context_matches(g_last_state, kControlSmallContextWindow,
                                   kControlSmallMaxOutputTokens)) {
        break;
      }
      // A 1,024 ceiling is below the top quick row, so no model-max row is
      // added and the stored value keeps its own Light row.
      const int count =
          static_cast<int>(SendMessageW(g_effort_combo, CB_GETCOUNT, 0, 0));
      if (count != ps5h::kDesktopEffortCount) {
        control_fail(
            "model capability clamp: max_tokens (the small model has " +
            std::to_string(count) + " budget rows, expected " +
            std::to_string(ps5h::kDesktopEffortCount) + ")");
        return;
      }
      bool effort_ok = false;
      const Json effort_body = ps5h::desktop_effort_body(
          g_model_state, ps5h::desktop_effort_index(g_model_state), &effort_ok);
      if (!effort_ok || effort_body["max_tokens"].as_number() !=
                            static_cast<double>(kControlSmallMaxTokens)) {
        control_fail(
            "model capability clamp: max_tokens (the small model budget is "
            "not 1024): " +
            effort_body.dump());
        return;
      }
      const int reasoning_index =
          static_cast<int>(SendMessageW(g_reasoning_combo, CB_GETCURSEL, 0, 0));
      if (reasoning_index != ps5h::desktop_reasoning_index("low")) {
        control_fail(
            "model capability clamp: reasoning_effort (the small model "
            "reasoning row is " +
            std::to_string(reasoning_index) + ")");
        return;
      }
      g_control_peer = std::make_unique<ps5h_test::PeerServer>();
      if (!g_control_peer->start()) {
        control_fail("cannot start the test peer fixture");
        return;
      }
      Json link = Json::object();
      link["name"] = "stub-peer";
      link["url"] = "http://127.0.0.1:" +
                    std::to_string(g_control_peer->port());
      link["token"] = "peer-token-0123456789";
      std::string peer_error;
      const Json added =
          g_client->post("/api/peers", link, &peer_error, 10);
      const Json probed = peer_error.empty()
                              ? g_client->post("/api/peers/probe",
                                               Json::object(), &peer_error, 20)
                              : Json();
      if (!peer_error.empty() || !added["ok"].as_bool(false) ||
          !probed["ok"].as_bool(false)) {
        control_fail("cannot configure the test peer: " +
                     peer_error);
        return;
      }
      select_tab(kIdCompute);
      g_control_step = 14;
      g_control_deadline = GetTickCount() + 20000;
      break;
    }
    case 14: {
      if (g_tab.load() != kIdCompute || !IsWindowVisible(g_use) ||
          !IsWindowVisible(g_peers) ||
          SendMessageW(g_peers, LB_GETCOUNT, 0, 0) < 1) {
        break;
      }
      wchar_t first[128] = {};
      SendMessageW(g_peers, LB_GETTEXT, 0, reinterpret_cast<LPARAM>(first));
      if (std::wstring(first) != L"Auto (LAN pool)") {
        control_fail("Auto (LAN pool) is not the first compute picker row");
        return;
      }
      if (!IsWindowEnabled(g_use)) {
        control_fail("Auto (LAN pool) is disabled with a reachable compute peer");
        return;
      }
      SendMessageW(g_peers, LB_SETCURSEL, 0, 0);
      SendMessageW(g_window, WM_COMMAND, MAKEWPARAM(kIdUse, BN_CLICKED), 0);
      g_control_step = 15;
      g_control_deadline = GetTickCount() + 20000;
      break;
    }
    case 15: {
      if (g_last_state["provider"]["compute_peer"].as_string() != "auto" ||
          !IsWindowVisible(g_stop)) {
        break;
      }
      SendMessageW(g_window, WM_COMMAND, MAKEWPARAM(kIdStop, BN_CLICKED), 0);
      g_control_step = 16;
      g_control_deadline = GetTickCount() + 20000;
      break;
    }
    case 16: {
      if (!g_last_state["provider"]["compute_peer"].as_string().empty()) {
        break;
      }
      select_tab(kIdTools);
      g_control_step = 17;
      g_control_deadline = GetTickCount() + 20000;
      break;
    }
    case 17: {
      if (g_tab.load() != kIdTools || !IsWindowVisible(g_peer_task) ||
          !IsWindowVisible(g_ask_peer) ||
          std::find(g_peer_names.begin(), g_peer_names.end(), "stub-peer") ==
              g_peer_names.end()) {
        break;
      }
      int selected = -1;
      for (std::size_t i = 0; i < g_peer_names.size(); ++i) {
        if (g_peer_names[i] == "stub-peer") selected = static_cast<int>(i);
      }
      if (selected < 0) break;
      SendMessageW(g_peers, LB_SETCURSEL, static_cast<WPARAM>(selected), 0);
      set_window_text(g_peer_task, "windows peer task");
      SendMessageW(g_window, WM_COMMAND, MAKEWPARAM(kIdAskPeer, BN_CLICKED), 0);
      g_control_step = 18;
      g_control_deadline = GetTickCount() + 20000;
      break;
    }
    case 18: {
      if (g_peer_ask_running.load() || !IsWindowEnabled(g_ask_peer)) break;
      if (window_text(g_peer_reply).find("peer echo: windows peer task") ==
          std::string::npos) {
        break;
      }
      if (g_control_peer == nullptr ||
          g_control_peer->last_authorization() !=
              "Bearer peer-token-0123456789" ||
          g_control_peer->last_task() != "windows peer task") {
        control_fail("the native peer ask did not carry the task and token");
        return;
      }
      std::printf(
          "windows controls: ok model=%s large=%d/%d/xhigh "
          "small=%d/%d/low folder=ws2 rollback=1 access=full "
          "peer=ok auto=ok\n",
          g_control_expected_model.c_str(), kControlLargeMaxTokens,
          kControlLargeContextWindow, kControlSmallMaxTokens,
          kControlSmallContextWindow);
      control_finish(0);
      return;
    }
    default:
      control_fail("unknown control test step");
      return;
  }
}
#endif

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
      status = error.empty() ? (selected_peer == "auto" ? "Using automatic LAN compute" : "Using peer compute") : "Compute switch failed: " + error;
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
    OpenResult result = ps5h::win32::refresh_session_rows(*g_client);
    if (!result.ok || g_closing.load() || g_window == nullptr) return;
    PostMessageW(g_window, kMsgSessions, 0,
                 reinterpret_cast<LPARAM>(new std::vector<DesktopSessionRow>(
                     std::move(result.rows))));
  }).detach();
}

void open_session(const std::string& id) {
  if (g_chat_running.load()) {
    set_window_text(g_status, "Wait for the running turn");
    return;
  }
  set_window_text(g_status, "Opening saved session...");
  std::thread([id] {
    OpenResult result = ps5h::win32::open_saved_session(*g_client, id);
    auto done = std::make_unique<ActionDone>();
    done->status =
        result.ok ? "Opened " + id : "Open failed: " + result.error;
    if (result.ok) done->transcript = std::move(result.transcript);
    if (!g_closing.load() && g_window != nullptr) {
      PostMessageW(g_window, kMsgActionDone, 0,
                   reinterpret_cast<LPARAM>(done.release()));
    }
  }).detach();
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
  if (g_transcript_rich) apply_transcript_theme();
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
  if (g_window != nullptr) {
    const wchar_t* title = L"Workspace";
    if (tab == kIdActivity) title = L"Activity";
    else if (tab == kIdTools) title = L"Tools";
    else if (tab == kIdCompute) title = L"LAN compute";
    else if (tab == kIdModel) title = L"Model";
    SetWindowTextW(GetDlgItem(g_window, 2001), title);
    for (int id : {kIdWorkspace, kIdActivity, kIdTools, kIdCompute, kIdModel}) {
      InvalidateRect(GetDlgItem(g_window, id), nullptr, TRUE);
    }
  }
  poll_state();
}

LRESULT CALLBACK input_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  if (message == WM_KEYDOWN && wparam == VK_RETURN) {
    PostMessageW(GetParent(hwnd), WM_COMMAND, MAKEWPARAM(kIdSend, BN_CLICKED), 0);
    return 0;
  }
  const LRESULT result =
      CallWindowProcW(g_input_proc, hwnd, message, wparam, lparam);
  if (message == WM_PAINT && GetWindowTextLengthW(hwnd) == 0) {
    HDC dc = GetDC(hwnd);
    if (dc != nullptr) {
      RECT rc{};
      GetClientRect(hwnd, &rc);
      rc.left += S(1);
      const HGDIOBJ old = SelectObject(dc, g_font_input);
      SetBkMode(dc, TRANSPARENT);
      SetTextColor(dc, kDimColor);
      DrawTextW(dc, L"Send a message…", -1, &rc,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
      SelectObject(dc, old);
      ReleaseDC(hwnd, dc);
    }
  } else if (message == WM_SETFOCUS || message == WM_KILLFOCUS ||
             message == WM_ENABLE) {
    InvalidateRect(hwnd, nullptr, TRUE);
  }
  return result;
}

LRESULT CALLBACK peer_task_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  if (message == WM_KEYDOWN && wparam == VK_RETURN) {
    PostMessageW(GetParent(hwnd), WM_COMMAND, MAKEWPARAM(kIdAskPeer, BN_CLICKED), 0);
    return 0;
  }
  return CallWindowProcW(g_peer_task_proc, hwnd, message, wparam, lparam);
}

void start_peer_ask() {
  if (g_peer_ask_running.exchange(true)) return;
  const int selected =
      static_cast<int>(SendMessageW(g_peers, LB_GETCURSEL, 0, 0));
  if (selected < 0 ||
      static_cast<std::size_t>(selected) >= g_peer_names.size()) {
    g_peer_ask_running.store(false);
    set_window_text(g_status, "Select a peer first");
    return;
  }
  const std::string peer = g_peer_names[static_cast<std::size_t>(selected)];
  if (peer == "auto") {
    g_peer_ask_running.store(false);
    set_window_text(g_status, "Select a named peer on the Tools tab");
    return;
  }
  std::string task = window_text(g_peer_task);
  const std::size_t first = task.find_first_not_of(" \t\r\n");
  const std::size_t last = task.find_last_not_of(" \t\r\n");
  task = first == std::string::npos ? std::string() : task.substr(first, last - first + 1);
  if (task.empty()) {
    g_peer_ask_running.store(false);
    set_window_text(g_status, "Enter a task for the peer");
    return;
  }
  set_window_text(g_peer_task, "");
  EnableWindow(g_ask_peer, FALSE);
  EnableWindow(g_peer_task, FALSE);
  set_window_text(g_peer_reply, "Waiting for " + peer + "...");
  set_window_text(g_status, "Asking " + peer + "...");
  std::thread([peer, task]() {
    std::string error;
    Json result = g_client->ask_peer(peer, task, &error, 120);
    if (error.empty() && result.is_object() &&
        !result["ok"].as_bool(false)) {
      error = text_of(result["error"], "peer ask failed");
    }
    auto done = std::make_unique<PeerAskDone>();
    if (error.empty()) {
      done->ok = true;
      std::string answer = text_of(result["answer"], "(empty answer)");
      if (answer.empty()) answer = "(empty answer)";
      done->message = peer + ": " + answer;
    } else {
      done->message = "Peer ask failed: " + error;
    }
    if (!g_closing.load() && g_window != nullptr) {
      PostMessageW(g_window, kMsgPeerDone, 0,
                   reinterpret_cast<LPARAM>(done.release()));
    }
  }).detach();
}

struct ChromeLayout {
  RECT model_card{};
  RECT history_card{};
  RECT transcript_card{};
  RECT composer_card{};
  RECT input_card{};
  int sidebar_width = 0;
  int inspector_left = 0;
  int header_line_y = 0;
  int composer_line_y = 0;
  int inspector_footer_y = 0;
  bool valid = false;
};
ChromeLayout g_chrome;

void layout(HWND hwnd) {
  RECT client{};
  GetClientRect(hwnd, &client);
  const int width = client.right - client.left;
  const int height = client.bottom - client.top;
  const int sidebar = S(kSidebarWidth);
  const int inspector = S(kInspectorWidth);
  const int center_width = width - sidebar - inspector;
  if (center_width < S(300) || height < S(380)) return;

  g_chrome = ChromeLayout{};
  g_chrome.sidebar_width = sidebar;
  g_chrome.inspector_left = width - inspector;

  int y = S(22);
  const int brand_x = S(16);
  MoveWindow(GetDlgItem(hwnd, 2000), brand_x, y, sidebar - brand_x - S(14),
             S(20), TRUE);
  MoveWindow(GetDlgItem(hwnd, kIdBrandSub), brand_x, y + S(20),
             sidebar - brand_x - S(14), S(14), TRUE);
  y = S(74);
  MoveWindow(GetDlgItem(hwnd, kIdNewSession), S(16), y, sidebar - S(32), S(36),
             TRUE);
  y += S(42);
  MoveWindow(g_open_folder, S(12), y, S(100), S(28), TRUE);
  MoveWindow(g_access_button, S(112), y, S(78), S(28), TRUE);
  y += S(42);

  const int nav_buttons[] = {kIdWorkspace, kIdActivity, kIdTools, kIdCompute,
                             kIdModel};
  for (int id : nav_buttons) {
    MoveWindow(GetDlgItem(hwnd, id), S(16), y, sidebar - S(32), S(32), TRUE);
    y += S(34);
  }
  y += S(14);

  const int inner_x = S(18);
  const int inner_w = sidebar - S(36);
  int py = y;
  const struct {
    int label;
    HWND combo;
  } pickers[] = {{kIdModelLabel, g_model_combo},
                 {kIdEffortLabel, g_effort_combo},
                 {kIdReasoningLabel, g_reasoning_combo}};
  for (const auto& picker : pickers) {
    MoveWindow(GetDlgItem(hwnd, picker.label), inner_x, py, inner_w, S(13), TRUE);
    py += S(15);
    MoveWindow(picker.combo, inner_x, py, inner_w, S(30), TRUE);
    py += S(38);
  }
  y = py + S(8);

  MoveWindow(g_history_label, inner_x, y, inner_w, S(14), TRUE);
  const int history_y = y + S(20);
  int history_height = height - history_y - S(36);
  if (history_height < S(44)) history_height = S(44);
  g_chrome.history_card =
      RECT{S(10), history_y, sidebar - S(10), history_y + history_height};
  MoveWindow(g_history.control(), S(10), history_y,
             sidebar - S(20), history_height, TRUE);

  const int left = sidebar + S(28);
  const int right = width - inspector - S(28);
  const int center = right - left;
  MoveWindow(GetDlgItem(hwnd, kIdCenterTitle), left, S(26), S(180), S(34), TRUE);
  MoveWindow(g_status, left + S(120), S(31), center - S(120), S(24), TRUE);
  g_chrome.header_line_y = S(82);

  const int composer_top = height - S(72);
  g_chrome.composer_line_y = composer_top;
  const int composer_y = composer_top + S(16);
  const int composer_height = S(40);
  const int transcript_top = g_chrome.header_line_y + S(22);
  const int transcript_bottom = composer_top - S(6);
  g_chrome.transcript_card =
      RECT{left, transcript_top, right, transcript_bottom};
  MoveWindow(g_transcript, left, transcript_top, center,
             transcript_bottom - transcript_top, TRUE);
  g_chrome.composer_card =
      RECT{left, composer_y, right, composer_y + composer_height};
  const int tail_height = S(36);
  const int send_width = S(76);
  const int stop_width = S(64);
  const int input_y = composer_y + S(2);
  const int send_x = right - send_width;
  const int stop_x = send_x - S(4) - stop_width;
  const int field_top = composer_y;
  const int field_bottom = composer_y + composer_height;
  const int field_right = stop_x - S(8);
  g_chrome.input_card = RECT{left, field_top, field_right, field_bottom};
  MoveWindow(g_input, left + S(12), field_top + S(1),
             field_right - left - S(22), field_bottom - field_top - S(2),
             TRUE);
  MoveWindow(g_cancel_chat, stop_x, input_y, stop_width, tail_height, TRUE);
  MoveWindow(g_send, send_x, input_y, send_width, tail_height, TRUE);

  const int panel_left = g_chrome.inspector_left + S(20);
  const int panel_width = inspector - S(40);
  MoveWindow(GetDlgItem(hwnd, 2001), panel_left, S(22), panel_width - S(70),
             S(26), TRUE);
  MoveWindow(GetDlgItem(hwnd, kIdRefresh),
             g_chrome.inspector_left + inspector - S(20) - S(64), S(20), S(64),
             S(28), TRUE);

  const int fork_y = height - S(18) - S(30);
  g_chrome.inspector_footer_y = fork_y - S(12);
  const int half = (panel_width - S(6)) / 2;
  MoveWindow(GetDlgItem(hwnd, kIdForkSession), panel_left, fork_y, half, S(30),
             TRUE);
  MoveWindow(GetDlgItem(hwnd, kIdCheckpoint), panel_left + half + S(6), fork_y,
             panel_width - half - S(6), S(30), TRUE);

  const bool compute_visible =
      (g_use != nullptr && IsWindowVisible(g_use)) ||
      (g_stop != nullptr && IsWindowVisible(g_stop)) ||
      (g_return != nullptr && IsWindowVisible(g_return));
  int above = fork_y;
  if (compute_visible) {
    const int compute_y = fork_y - S(8) - S(30);
    HWND buttons[3] = {g_use, g_stop, g_return};
    int count = 0;
    for (HWND button : buttons) {
      if (button != nullptr && IsWindowVisible(button)) ++count;
    }
    const int gap = S(6);
    const int width_each = count > 0 ? (panel_width - gap * (count - 1)) / count : 0;
    int bx = panel_left;
    for (HWND button : buttons) {
      if (button == nullptr || !IsWindowVisible(button)) continue;
      MoveWindow(button, bx, compute_y, width_each, S(30), TRUE);
      bx += width_each + gap;
    }
    above = compute_y;
  }
  const bool peer_ask_visible =
      g_peer_task != nullptr && IsWindowVisible(g_peer_task);
  if (peer_ask_visible) {
    if (g_peer_reply != nullptr && IsWindowVisible(g_peer_reply)) {
      const int reply_height = S(48);
      const int reply_y = above - S(8) - reply_height;
      MoveWindow(g_peer_reply, panel_left, reply_y, panel_width, reply_height,
                 TRUE);
      above = reply_y;
    }
    const int row_height = S(28);
    const int row_y = above - S(6) - row_height;
    const int ask_width = S(64);
    MoveWindow(g_ask_peer, panel_left + panel_width - ask_width, row_y,
               ask_width, row_height, TRUE);
    MoveWindow(g_peer_task, panel_left, row_y,
               panel_width - ask_width - S(6), row_height, TRUE);
    above = row_y;
  }
  const bool peers_visible = g_peers != nullptr && IsWindowVisible(g_peers);
  if (peers_visible) {
    const int peers_height = S(64);
    const int peers_y = above - S(8) - peers_height;
    MoveWindow(g_peers, panel_left, peers_y, panel_width, peers_height, TRUE);
    above = peers_y;
  }
  const int panel_top = S(58);
  const int panel_bottom = above - S(12);
  const int panel_height = panel_bottom - panel_top > S(60)
                               ? panel_bottom - panel_top
                               : S(60);
  MoveWindow(g_panel, panel_left, panel_top, panel_width, panel_height, TRUE);
  g_chrome.valid = true;
}

void show_compute_controls(const Snapshot& snapshot) {
  const bool show_peers = snapshot.tab == kIdTools || snapshot.tab == kIdCompute;
  const bool show_peer_ask =
      snapshot.tab == kIdTools && !snapshot.peer_names.empty();
  const bool show_use = snapshot.show_use;
  const bool show_stop = snapshot.show_stop;
  const bool show_return = snapshot.show_return;
  const bool changed =
      (IsWindowVisible(g_peers) != FALSE) != show_peers ||
      (IsWindowVisible(g_peer_task) != FALSE) != show_peer_ask ||
      (IsWindowVisible(g_use) != FALSE) != show_use ||
      (IsWindowVisible(g_stop) != FALSE) != show_stop ||
      (IsWindowVisible(g_return) != FALSE) != show_return;
  ShowWindow(g_peers, show_peers ? SW_SHOW : SW_HIDE);
  ShowWindow(g_peer_task, show_peer_ask ? SW_SHOW : SW_HIDE);
  ShowWindow(g_ask_peer, show_peer_ask ? SW_SHOW : SW_HIDE);
  ShowWindow(g_peer_reply, show_peer_ask ? SW_SHOW : SW_HIDE);
  if (g_use != nullptr) EnableWindow(g_use, snapshot.use_enabled ? TRUE : FALSE);
  ShowWindow(g_use, show_use ? SW_SHOW : SW_HIDE);
  ShowWindow(g_stop, show_stop ? SW_SHOW : SW_HIDE);
  ShowWindow(g_return, show_return ? SW_SHOW : SW_HIDE);
  if (changed && g_window != nullptr) layout(g_window);
}

void paint_window(HWND hwnd, HDC dc) {
  RECT client{};
  GetClientRect(hwnd, &client);
  const int width = client.right - client.left;
  const int height = client.bottom - client.top;
  FillRect(dc, &client, g_background);
  if (!g_chrome.valid) return;

  RECT inspector{static_cast<LONG>(g_chrome.inspector_left), 0, width, height};
  FillRect(dc, &inspector, g_panel_brush);
  RECT side_line{g_chrome.sidebar_width - 1, 0, g_chrome.sidebar_width, height};
  RECT insp_line{g_chrome.inspector_left, 0, g_chrome.inspector_left + 1, height};
  fill_rounded(dc, side_line, 0, kLineSoft, false, kLineSoft);
  fill_rounded(dc, insp_line, 0, kLineSoft, false, kLineSoft);

  if (g_history.rows().empty()) {
    RECT empty = g_chrome.history_card;
    empty.top += S(8);
    draw_label(dc, L"No saved conversations", empty, g_font_small, kDimColor,
               DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);
  }

  const bool ready = g_ready.load();
  const int dot_top = height - S(26);
  RECT dot{S(18), dot_top, S(23), dot_top + S(5)};
  fill_rounded(dc, dot, S(3), ready ? kMutedColor : kDimColor, false,
               ready ? kMutedColor : kDimColor);
  RECT footer{S(30), height - S(33), g_chrome.sidebar_width - S(14),
              height - S(13)};
  draw_label(dc, L"Local harness", footer, g_font_small, kDimColor,
             DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

  const int left = g_chrome.sidebar_width + S(28);
  const int right = g_chrome.inspector_left - S(28);
  RECT header_line{left, g_chrome.header_line_y, right,
                   g_chrome.header_line_y + 1};
  fill_rounded(dc, header_line, 0, kLineSoft, false, kLineSoft);
  RECT composer_line{left, g_chrome.composer_line_y, right,
                     g_chrome.composer_line_y + 1};
  fill_rounded(dc, composer_line, 0, kLineSoft, false, kLineSoft);
  fill_rounded(dc, g_chrome.input_card, S(6), kSurfaceColor, true, kLineColor);
  RECT footer_line{g_chrome.inspector_left + S(20), g_chrome.inspector_footer_y,
                   width - S(20), g_chrome.inspector_footer_y + 1};
  fill_rounded(dc, footer_line, 0, kLineSoft, false, kLineSoft);
}

LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  switch (message) {
    case WM_CREATE: {
      g_window = hwnd;
      HDC screen = GetDC(hwnd);
      const int dpi_x = screen != nullptr ? GetDeviceCaps(screen, LOGPIXELSX) : 96;
      if (screen != nullptr) ReleaseDC(hwnd, screen);
      g_dpi = dpi_x > 0 ? dpi_x : 96;
      g_font = make_ui_font(S(13), FW_NORMAL);
      g_font_medium = make_ui_font(S(13), FW_MEDIUM);
      g_font_small = make_ui_font(S(11), FW_NORMAL);
      g_font_semibold = make_ui_font(S(13), FW_SEMIBOLD);
      g_font_title = make_ui_font(S(22), FW_SEMIBOLD);
      g_font_tiny = make_ui_font(S(10), FW_SEMIBOLD);
      g_font_brand = make_ui_font(S(15), FW_SEMIBOLD);
      g_font_inspector = make_ui_font(S(17), FW_SEMIBOLD);
      g_font_input = make_ui_font(S(14), FW_NORMAL);
      g_background = CreateSolidBrush(kBgColor);
      g_panel_brush = CreateSolidBrush(kPanelColor);
      g_surface_brush = CreateSolidBrush(kSurfaceColor);
      g_raised_brush = CreateSolidBrush(kRaisedColor);

      auto make = [&](const wchar_t* type, const wchar_t* text, DWORD style,
                      DWORD exstyle, int id, HFONT font) {
        HWND control = CreateWindowExW(
            exstyle, type, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, hwnd,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
        if (control != nullptr && font != nullptr) {
          SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        }
        return control;
      };
      const DWORD label_style = SS_LEFT | SS_NOPREFIX | SS_ENDELLIPSIS | SS_CENTERIMAGE;
      make(L"STATIC", L"PS5 Harness", label_style, 0, 2000, g_font_brand);
      make(L"STATIC", L"Desktop workspace", label_style, 0, kIdBrandSub, g_font_small);
      make(L"STATIC", L"Harness", SS_LEFT | SS_NOPREFIX, 0, kIdCenterTitle, g_font_title);
      make(L"STATIC", L"Workspace", SS_LEFT | SS_NOPREFIX, 0, 2001, g_font_inspector);
      auto button = [&](const wchar_t* label, int id) {
        HWND control = make(L"BUTTON", label, BS_OWNERDRAW, 0, id, g_font_medium);
        attach_button(control);
        return control;
      };
      button(L"New session", kIdNewSession);
      g_open_folder = button(L"Open folder…", kIdOpenFolder);
      g_access_button = button(L"Access…", kIdAccessButton);
      button(L"Fork", kIdForkSession);
      button(L"Checkpoint", kIdCheckpoint);
      button(L"Workspace", kIdWorkspace);
      button(L"Activity", kIdActivity);
      button(L"Tools", kIdTools);
      button(L"Compute", kIdCompute);
      button(L"Model", kIdModel);
      button(L"Refresh", kIdRefresh);
      g_use = button(L"Use", kIdUse);
      g_stop = button(L"Stop compute", kIdStop);
      g_return = button(L"Return to provider", kIdReturn);
      g_status = make(L"STATIC", L"Starting native desktop...",
                      SS_RIGHT | SS_NOPREFIX | SS_ENDELLIPSIS | SS_CENTERIMAGE,
                      0, 2002, g_font_small);

      g_transcript = nullptr;
      g_transcript_rich = false;
      if (LoadLibraryW(L"Msftedit.dll") != nullptr) {
        g_transcript = make(L"RICHEDIT50W", L"",
                            WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_NOHIDESEL,
                            0, 2003, g_font_input);
        g_transcript_rich = g_transcript != nullptr;
      }
      if (g_transcript == nullptr && LoadLibraryW(L"Riched20.dll") != nullptr) {
        g_transcript = make(L"RichEdit20W", L"",
                            WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_NOHIDESEL,
                            0, 2003, g_font_input);
        g_transcript_rich = g_transcript != nullptr;
      }
      if (g_transcript == nullptr) {
        g_transcript = make(L"EDIT", L"",
                            WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                            0, 2003, g_font_input);
      }
      if (g_transcript_rich) {
        SendMessageW(g_transcript, EM_SETBKGNDCOLOR, 0, kBgColor);
      }
      SendMessageW(g_transcript, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
                   MAKELPARAM(0, S(16)));
      set_control_theme(g_transcript, L"DarkMode_Explorer");

      g_input = make(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, 0, 2004,
                     g_font_input);
      SendMessageW(g_input, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
                   MAKELPARAM(S(10), S(10)));
      g_send = button(L"Send", kIdSend);
      g_cancel_chat = button(L"Stop", kIdCancelChat);
      EnableWindow(g_cancel_chat, FALSE);
      g_panel = nullptr;
      g_panel_rich = false;
      if (LoadLibraryW(L"Msftedit.dll") != nullptr) {
        g_panel = make(L"RICHEDIT50W", L"",
                       WS_VSCROLL | ES_MULTILINE | ES_READONLY |
                           ES_AUTOVSCROLL | ES_NOHIDESEL,
                       0, 2005, g_font);
        g_panel_rich = g_panel != nullptr;
      }
      if (g_panel == nullptr && LoadLibraryW(L"Riched20.dll") != nullptr) {
        g_panel = make(L"RichEdit20W", L"",
                       WS_VSCROLL | ES_MULTILINE | ES_READONLY |
                           ES_AUTOVSCROLL | ES_NOHIDESEL,
                       0, 2005, g_font);
        g_panel_rich = g_panel != nullptr;
      }
      if (g_panel == nullptr) {
        g_panel = make(L"EDIT", L"",
                       WS_VSCROLL | ES_MULTILINE | ES_READONLY |
                           ES_AUTOVSCROLL,
                       0, 2005, g_font);
      }
      if (g_panel_rich) {
        SendMessageW(g_panel, EM_SETBKGNDCOLOR, 0, kPanelColor);
      }
      SendMessageW(g_panel, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
                   MAKELPARAM(0, S(4)));
      set_control_theme(g_panel, L"DarkMode_Explorer");
      attach_scrollbar(g_transcript);
      attach_scrollbar(g_panel);
      g_peers = make(L"LISTBOX", L"", WS_VSCROLL | LBS_NOTIFY, 0, kIdPeers, g_font);
      set_control_theme(g_peers, L"DarkMode_Scrollbar");
      attach_scrollbar(g_peers);
      g_peer_task = make(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, 0,
                         kIdPeerTask, g_font_small);
      set_control_theme(g_peer_task, L"DarkMode_Explorer");
      g_ask_peer = button(L"Ask peer", kIdAskPeer);
      g_peer_reply = make(L"EDIT", L"",
                          WS_VSCROLL | ES_MULTILINE | ES_READONLY |
                              ES_AUTOVSCROLL,
                          0, kIdPeerReply, g_font_small);
      set_control_theme(g_peer_reply, L"DarkMode_Explorer");
      g_history_label = make(L"STATIC", L"History", label_style, 0, 2006, g_font_tiny);
      make(L"STATIC", L"Model", label_style, 0, kIdModelLabel, g_font_tiny);
      g_model_combo = make(L"COMBOBOX", L"",
                           CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS |
                               WS_VSCROLL | WS_TABSTOP,
                           0, kIdModelCombo, g_font_medium);
      make(L"STATIC", L"Effort", label_style, 0, kIdEffortLabel, g_font_tiny);
      g_effort_combo = make(L"COMBOBOX", L"",
                            CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS |
                                WS_VSCROLL | WS_TABSTOP,
                            0, kIdEffortCombo, g_font_medium);
      make(L"STATIC", L"Reasoning", label_style, 0, kIdReasoningLabel, g_font_tiny);
      g_reasoning_combo = make(L"COMBOBOX", L"",
                               CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS |
                                   WS_VSCROLL | WS_TABSTOP,
                               0, kIdReasoningCombo, g_font_medium);
      for (HWND combo : {g_model_combo, g_effort_combo, g_reasoning_combo}) {
        set_control_theme(combo, L"DarkMode_CFD");
        attach_combo(combo);
        SendMessageW(combo, CB_SETITEMHEIGHT, 0, S(25));
        SendMessageW(combo, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), S(25));
      }
      for (int i = 0; i < ps5h::kDesktopEffortCount; ++i) {
        const std::wstring label = wide_text(ps5h::kDesktopEffortLabels[i]);
        SendMessageW(g_effort_combo, CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(label.c_str()));
      }
      for (int i = 0; i < ps5h::kDesktopReasoningCount; ++i) {
        const std::wstring label =
            wide_text(ps5h::kDesktopReasoningLabels[i]);
        SendMessageW(g_reasoning_combo, CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(label.c_str()));
      }
      SendMessageW(g_effort_combo, CB_SETCURSEL, 0, 0);
      SendMessageW(g_reasoning_combo, CB_SETCURSEL, 0, 0);
      g_history.create(hwnd, GetModuleHandleW(nullptr), g_dpi);
      attach_scrollbar(g_history.control());
      g_input_proc = reinterpret_cast<WNDPROC>(
          SetWindowLongPtrW(g_input, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(input_proc)));
      g_peer_task_proc = reinterpret_cast<WNDPROC>(
          SetWindowLongPtrW(g_peer_task, GWLP_WNDPROC,
                            reinterpret_cast<LONG_PTR>(peer_task_proc)));
      SetTimer(hwnd, kPollTimer, 2000, nullptr);
      ShowWindow(g_peers, SW_HIDE);
      ShowWindow(g_peer_task, SW_HIDE);
      ShowWindow(g_ask_peer, SW_HIDE);
      ShowWindow(g_peer_reply, SW_HIDE);
      ShowWindow(g_use, SW_HIDE);
      ShowWindow(g_stop, SW_HIDE);
      ShowWindow(g_return, SW_HIDE);
      ShowWindow(g_history.control(), SW_HIDE);
      layout(hwnd);
      poll_state();
      refresh_sessions();
#if defined(PS5H_TEST_HOOKS)
      if (g_controls_test) {
        g_control_deadline = GetTickCount() + 120000;
        SetTimer(hwnd, kControlTimer, 100, nullptr);
      }
#endif
      return 0;
    }
    case WM_SIZE:
      layout(hwnd);
      InvalidateRect(hwnd, nullptr, TRUE);
      return 0;
    case WM_PAINT: {
      PAINTSTRUCT paint{};
      HDC dc = BeginPaint(hwnd, &paint);
      paint_window(hwnd, dc);
      EndPaint(hwnd, &paint);
      return 0;
    }
    case WM_GETMINMAXINFO: {
      auto* info = reinterpret_cast<MINMAXINFO*>(lparam);
      const DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
      RECT minimum{0, 0, S(1040), S(680)};
      adjust_window_rect(&minimum, style);
      info->ptMinTrackSize.x = minimum.right - minimum.left;
      info->ptMinTrackSize.y = minimum.bottom - minimum.top;
      return 0;
    }
    case WM_TIMER:
      if (wparam == kPollTimer) poll_state();
#if defined(PS5H_TEST_HOOKS)
      else if (wparam == kControlTimer && g_controls_test) control_tick();
#endif
      return 0;
    case WM_COMMAND: {
      const int id = LOWORD(wparam);
      if (id == 2004 && HIWORD(wparam) == EN_CHANGE) {
        InvalidateRect(g_input, nullptr, TRUE);
        return 0;
      }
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
        const std::string selected = g_history.selected_id();
        if (!selected.empty()) open_session(selected);
      }
      else if (id == kIdRefresh) poll_state();
      else if (id == kIdWorkspace) select_tab(kIdWorkspace);
      else if (id == kIdActivity) select_tab(kIdActivity);
      else if (id == kIdTools) select_tab(kIdTools);
      else if (id == kIdCompute) select_tab(kIdCompute);
      else if (id == kIdModel) select_tab(kIdModel);
      else if (id == kIdUse) start_action(Action::UseSelected);
      else if (id == kIdAskPeer) start_peer_ask();
      else if (id == kIdStop || id == kIdReturn) start_action(Action::StopCompute);
      else if (id == kIdOpenFolder) open_folder_pressed();
      else if (id == kIdAccessButton) open_access_window();
      else if (id == kIdModelCombo && HIWORD(wparam) == CBN_SELCHANGE) {
        model_picked();
      } else if (id == kIdEffortCombo && HIWORD(wparam) == CBN_SELCHANGE) {
        effort_picked();
      } else if (id == kIdReasoningCombo && HIWORD(wparam) == CBN_SELCHANGE) {
        reasoning_picked();
      }
      return 0;
    }
    case kMsgSnapshot: {
      std::unique_ptr<Snapshot> snapshot(reinterpret_cast<Snapshot*>(lparam));
      if (!snapshot || snapshot->tab != g_tab.load()) return 0;
#if defined(PS5H_TEST_HOOKS)
      if (g_controls_test &&
          window_text(g_status).find("restored") != std::string::npos) {
        g_control_restored_text_seen = true;
      }
#endif
      // A poll that was already running when the folder changed belongs to the
      // old backend. Discard it instead of marking the new one ready.
      if (g_switching_workspace.load()) return 0;
      if (snapshot->have_state) {
        g_ready.store(true);
        g_last_state = snapshot->state;
        sync_model_controls(snapshot->model_state, snapshot->model_choices,
                            snapshot->model_key);
      }
      bool status_changed = false;
      if (!snapshot->status.empty() && window_text(g_status) != snapshot->status) {
        set_window_text(g_status, snapshot->status);
        status_changed = true;
      }
      if (!snapshot->transcript.empty() && !g_chat_running.load()) {
        const int current = GetWindowTextLengthW(g_transcript);
        if (window_text(g_transcript) != snapshot->transcript) {
          set_window_text(g_transcript, snapshot->transcript);
          if (g_transcript_rich) apply_transcript_theme();
          SendMessageW(g_transcript, EM_SETSEL, current, current);
          SendMessageW(g_transcript, EM_SCROLLCARET, 0, 0);
        }
      }
      if (!snapshot->panel.empty() && snapshot->panel != g_panel_markup) {
        g_panel_markup = snapshot->panel;
        set_window_text(g_panel, strip_panel_markup(snapshot->panel));
        if (g_panel_rich) apply_panel_theme(snapshot->panel);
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
        const std::wstring item = wide_text(
            g_peer_names[i] == "auto" ? "Auto (LAN pool)" : g_peer_names[i]);
        SendMessageW(g_peers, LB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(item.c_str()));
        if (g_peer_names[i] == selected_name) {
          SendMessageW(g_peers, LB_SETCURSEL, static_cast<WPARAM>(i), 0);
        }
      }
      show_compute_controls(*snapshot);
      if (status_changed) layout(hwnd);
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
      g_history.set_rows(std::move(*rows));
      ShowWindow(g_history.control(), g_history.rows().empty() ? SW_HIDE : SW_SHOW);
      InvalidateRect(hwnd, nullptr, TRUE);
      return 0;
    }
    case WM_DRAWITEM: {
      const auto* item = reinterpret_cast<DRAWITEMSTRUCT*>(lparam);
      if (item == nullptr) return 0;
      if (item->CtlID == HistoryPanel::kControlId) {
        g_history.draw(*item);
        return TRUE;
      }
      if (item->CtlType == ODT_COMBOBOX) {
        draw_owner_combo(*item);
        return TRUE;
      }
      if (item->CtlType == ODT_BUTTON) {
        draw_owner_button(*item, false);
        return TRUE;
      }
      return DefWindowProcW(hwnd, message, wparam, lparam);
    }
    case WM_MEASUREITEM: {
      auto* item = reinterpret_cast<MEASUREITEMSTRUCT*>(lparam);
      if (item != nullptr && item->CtlType == ODT_COMBOBOX) {
        item->itemHeight = S(25);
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
      if (g_transcript_rich) apply_transcript_theme();
      set_window_text(g_status, done->error.empty() ? "Ready" : "Turn failed");
      layout(hwnd);
      poll_state();
      refresh_sessions();
      return 0;
    }
    case kMsgActionDone: {
      std::unique_ptr<ActionDone> done(reinterpret_cast<ActionDone*>(lparam));
      if (!done) return 0;
      if (!done->status.empty()) set_window_text(g_status, done->status);
      if (!done->transcript.empty()) {
        set_window_text(g_transcript, done->transcript);
        if (g_transcript_rich) apply_transcript_theme();
      }
      layout(hwnd);
      poll_state();
      refresh_sessions();
      return 0;
    }
    case kMsgPeerDone: {
      std::unique_ptr<PeerAskDone> done(reinterpret_cast<PeerAskDone*>(lparam));
      g_peer_ask_running.store(false);
      EnableWindow(g_ask_peer, TRUE);
      EnableWindow(g_peer_task, TRUE);
      if (done) {
        set_window_text(g_peer_reply, done->message);
        set_window_text(g_status,
                        done->ok ? "Peer reply received" : "Peer ask failed");
      }
      return 0;
    }
    case kMsgModelDone: {
      std::unique_ptr<ModelDone> done(reinterpret_cast<ModelDone*>(lparam));
      g_applying_model.store(false);
      if (done) {
        set_window_text(g_status, done->ok ? "Model settings updated"
                                           : done->message);
        if (!done->ok) {
          reset_model_combos();
#if !defined(PS5H_TEST_HOOKS)
          MessageBoxW(g_window, wide_text(done->message).c_str(),
                      L"PS5 Harness", MB_ICONWARNING | MB_OK);
#endif
        }
      }
      poll_state();
      return 0;
    }
    case kMsgWorkspaceDone: {
      std::unique_ptr<WorkspaceDone> done(
          reinterpret_cast<WorkspaceDone*>(lparam));
      g_switching_workspace.store(false);
      if (!done) return 0;
      g_launch_args = done->args;
      const bool usable = done->ok || done->restored;
      g_ready.store(usable);
      EnableWindow(g_open_folder, TRUE);
      EnableWindow(g_access_button, TRUE);
      EnableWindow(g_input, usable ? TRUE : FALSE);
      EnableWindow(g_send, usable ? TRUE : FALSE);
      EnableWindow(g_model_combo, TRUE);
      EnableWindow(g_effort_combo, TRUE);
      EnableWindow(g_reasoning_combo, TRUE);
#if defined(PS5H_TEST_HOOKS)
      if (done->restored) g_control_rollback_seen = true;
#endif
      if (done->ok) {
        g_model_choice_key.clear();
        g_last_state = Json::object();
        set_window_text(g_transcript,
                        "Opening folder\n" + done->path + "\n\n");
        if (g_transcript_rich) apply_transcript_theme();
        g_history.set_rows({});
        ShowWindow(g_history.control(), SW_HIDE);
        InvalidateRect(hwnd, nullptr, TRUE);
        set_window_text(g_status, "Opened " + done->path);
        poll_state();
        refresh_sessions();
      } else {
        set_window_text(
            g_status, done->restored
                          ? "Folder not opened; previous workspace restored"
                          : "Harness unavailable");
        if (!done->error.empty()) {
#if !defined(PS5H_TEST_HOOKS)
          MessageBoxW(g_window, wide_text(done->error).c_str(),
                      L"Folder not opened", MB_ICONWARNING | MB_OK);
#endif
        }
        if (done->restored) {
          poll_state();
          refresh_sessions();
        }
      }
      return 0;
    }
    case kMsgAccessDone: {
      std::unique_ptr<AccessDone> done(
          reinterpret_cast<AccessDone*>(lparam));
      if (done && done->ok) {
        close_access_window();
        set_window_text(g_status, "Access updated");
        poll_state();
      } else if (done) {
        if (g_access_window != nullptr) {
          EnableWindow(g_access_apply, TRUE);
          set_window_text(g_access_error, done->error);
        }
        set_window_text(g_status, "Access change failed: " + done->error);
      }
      return 0;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX: {
      HDC device = reinterpret_cast<HDC>(wparam);
      const HWND control = reinterpret_cast<HWND>(lparam);
      if (control == g_input || control == g_peer_task) {
        SetTextColor(device, kInkColor);
        SetBkColor(device, kSurfaceColor);
        return reinterpret_cast<LRESULT>(g_surface_brush);
      }
      if (control == g_transcript) {
        SetTextColor(device, kInkColor);
        SetBkColor(device, kBgColor);
        return reinterpret_cast<LRESULT>(g_background);
      }
      if (control == g_panel || control == g_peer_reply) {
        SetTextColor(device, kInkColor);
        SetBkColor(device, kPanelColor);
        return reinterpret_cast<LRESULT>(g_panel_brush);
      }
      if (message == WM_CTLCOLORLISTBOX) {
        SetTextColor(device, kInkColor);
        if (control == g_history.control()) {
          SetBkColor(device, kBgColor);
          return reinterpret_cast<LRESULT>(g_background);
        }
        SetBkColor(device, kPanelColor);
        return reinterpret_cast<LRESULT>(g_panel_brush);
      }
      const int id = control != nullptr ? GetDlgCtrlID(control) : 0;
      COLORREF color = kInkColor;
      if (id == 2002 || id == kIdBrandSub || id == 2006 ||
          id == kIdModelLabel || id == kIdEffortLabel ||
          id == kIdReasoningLabel) {
        color = kDimColor;
      }
      SetTextColor(device, color);
      if (id == 2001) {
        SetBkColor(device, kPanelColor);
        return reinterpret_cast<LRESULT>(g_panel_brush);
      }
      SetBkColor(device, kBgColor);
      return reinterpret_cast<LRESULT>(g_background);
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
#if defined(PS5H_TEST_HOOKS)
  bool controls_test = false;
#endif
  std::string open_id;
  std::vector<std::string> backend_args;
  for (std::size_t i = 0; i < args.size(); ++i) {
    const std::string& arg = args[i];
    if (arg == "--smoke") smoke = true;
    else if (arg == "--text-roundtrip") text_test = true;
#if defined(PS5H_TEST_HOOKS)
    else if (arg == "--controls-test") controls_test = true;
#endif
    else if (arg == "--open" && i + 1 < args.size()) open_id = args[++i];
    else backend_args.push_back(arg);
  }

#if defined(PS5H_TEST_HOOKS)
  if (controls_test) {
    g_controls_test = true;
    std::error_code ignored;
    const std::filesystem::path root =
        std::filesystem::temp_directory_path() /
        ("ps5h-win32-controls-" + std::to_string(GetCurrentProcessId()));
    std::filesystem::remove_all(root, ignored);
    std::filesystem::create_directories(root / "ws1", ignored);
    std::filesystem::create_directories(root / "home", ignored);
    seed_control_workspace(root / "ws2");
    g_control_root = root.string();
    _putenv_s("PS5H_HOME", (root / "home").string().c_str());
    backend_args.clear();
    backend_args.push_back("--workspace");
    backend_args.push_back((root / "ws1").string());
  }
#endif

  enable_dpi_awareness();
  {
    HDC screen = GetDC(nullptr);
    const int dpi_x = screen != nullptr ? GetDeviceCaps(screen, LOGPIXELSX) : 96;
    if (screen != nullptr) ReleaseDC(nullptr, screen);
    g_dpi = dpi_x > 0 ? dpi_x : 96;
  }
  if (text_test) {
    if (!text_roundtrip()) {
      std::printf("windows text roundtrip: failed\n");
      return 1;
    }
    std::printf("windows text roundtrip: ok\n");
    return 0;
  }

  g_launch_args = backend_args;
  g_client_owner = std::make_unique<DesktopClient>();
  g_client = g_client_owner.get();
  DesktopClient& client = *g_client;
  std::string error;
  if (!client.launch(backend_args, &error)) {
    std::printf("desktop error: %s\n", error.c_str());
#if defined(PS5H_TEST_HOOKS)
    if (g_controls_test) return 1;
#endif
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

  // The folder picker is a shell dialog and needs a single-threaded apartment.
  const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  const bool com_ready = SUCCEEDED(com);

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

  const DWORD main_style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
  RECT frame{0, 0, S(1280), S(800)};
  adjust_window_rect(&frame, main_style);
  HWND window = CreateWindowExW(
      0, window_class.lpszClassName, L"PS5 Harness", main_style,
      CW_USEDEFAULT, CW_USEDEFAULT, frame.right - frame.left,
      frame.bottom - frame.top, nullptr, nullptr, instance, nullptr);
  if (window == nullptr) {
    client.shutdown();
    return 1;
  }
  apply_dark_titlebar(window);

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
  DeleteObject(g_surface_brush);
  DeleteObject(g_raised_brush);
  HFONT fonts[] = {g_font,        g_font_medium, g_font_small, g_font_semibold,
                   g_font_title,  g_font_tiny,   g_font_brand, g_font_inspector,
                   g_font_input};
  for (HFONT font : fonts) {
    if (font != nullptr) DeleteObject(font);
  }
  if (com_ready) CoUninitialize();
  return static_cast<int>(message.wParam);
}
