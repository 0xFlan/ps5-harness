#if !defined(_WIN32)

#include <cstdio>

int main() {
  std::printf("win32 history: SKIP (Windows only)\n");
  return 0;
}

#else

#include <winsock2.h>
#include <windows.h>

#include <atomic>
#include <cassert>
#include <chrono>
#include <ctime>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "../desktop/windows/history_flow.h"
#include "../desktop/windows/history_panel.h"
#include "ps5h/desktop_client.h"
#include "ps5h/desktop_sessions.h"
#include "ps5h/json.h"
#include "ps5h/net.h"
#include "ps5h/paths.h"

using namespace ps5h;
using ps5h::win32::HistoryPanel;

namespace {

HistoryPanel* g_panel = nullptr;
DesktopClient* g_client = nullptr;
std::string g_opened_id;
std::string g_opened_transcript;
std::string g_open_error;

LRESULT CALLBACK test_proc(HWND hwnd, UINT message, WPARAM wparam,
                           LPARAM lparam) {
  if (message == WM_DRAWITEM) {
    const auto* item = reinterpret_cast<DRAWITEMSTRUCT*>(lparam);
    if (item != nullptr && item->CtlID == HistoryPanel::kControlId) {
      if (g_panel != nullptr) g_panel->draw(*item);
      return TRUE;
    }
  }
  if (message == WM_COMMAND) {
    const int id = LOWORD(wparam);
    if (id == HistoryPanel::kControlId && HIWORD(wparam) == LBN_SELCHANGE &&
        g_panel != nullptr && g_client != nullptr) {
      const std::string selected = g_panel->selected_id();
      if (!selected.empty()) {
        win32::OpenResult result = win32::open_saved_session(*g_client, selected);
        g_opened_id = selected;
        g_opened_transcript = result.transcript;
        g_open_error = result.error;
        if (result.ok) g_panel->set_rows(std::move(result.rows));
      }
      return 0;
    }
  }
  return DefWindowProcW(hwnd, message, wparam, lparam);
}

void write_text(const std::filesystem::path& path, const std::string& text) {
  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  assert(file.good());
  file.write(text.data(), static_cast<std::streamsize>(text.size()));
  assert(file.good());
}

std::string canonical_text(const std::filesystem::path& path) {
  const std::string text = canonical_path(path.string());
  return text.empty() ? path.string() : text;
}

Json record_with(const std::string& id, const std::filesystem::path& cwd,
                 const std::string& marker) {
  Json record = Json::object();
  record["version"] = 2;
  record["session"] = id;
  record["cwd"] = canonical_text(cwd);
  record["updated"] = static_cast<long long>(std::time(nullptr));
  Json messages = Json::array();
  Json system = Json::object();
  system["role"] = "system";
  system["content"] = "win32 history test";
  messages.push_back(system);
  Json user = Json::object();
  user["role"] = "user";
  user["content"] = marker;
  messages.push_back(user);
  Json answer = Json::object();
  answer["role"] = "assistant";
  answer["content"] = "answer for " + marker;
  messages.push_back(answer);
  record["messages"] = messages;
  return record;
}

void set_env(const std::string& name, const std::string& value) {
  assert(_putenv_s(name.c_str(), value.c_str()) == 0);
}

// A tiny OpenAI-compatible endpoint. The app's turn goes through the real
// harness, so the write-back below uses the same provider path a person does.
class StubProvider {
 public:
  StubProvider() {
    listener_ = ::socket(AF_INET, SOCK_STREAM, 0);
    assert(net::valid(listener_));
    net::set_reuseaddr(listener_);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    assert(::bind(listener_, reinterpret_cast<sockaddr*>(&address),
                  sizeof address) == 0);
    assert(::listen(listener_, 8) == 0);
    socklen_t length = sizeof address;
    assert(::getsockname(listener_, reinterpret_cast<sockaddr*>(&address),
                         &length) == 0);
    port_ = ntohs(address.sin_port);
    thread_ = std::thread([this]() { serve(); });
  }

  ~StubProvider() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    net::close_socket(listener_);
  }

  std::string base_url() const {
    return "http://127.0.0.1:" + std::to_string(port_);
  }

  int request_count() const { return requests_; }

 private:
  void serve() {
    while (!stop_) {
      pollfd probe{};
      probe.fd = listener_;
      probe.events = POLLIN;
      if (net::poll_sockets(&probe, 1, 50) <= 0) continue;
      const net::Socket client = ::accept(listener_, nullptr, nullptr);
      if (!net::valid(client)) continue;
      std::string raw;
      char buffer[4096];
      while (raw.find("\r\n\r\n") == std::string::npos) {
        const int received = static_cast<int>(
            ::recv(client, buffer, static_cast<int>(sizeof buffer), 0));
        if (received <= 0) break;
        raw.append(buffer, static_cast<std::size_t>(received));
        if (raw.size() > (1u << 20)) break;
      }
      std::size_t content_length = 0;
      const std::size_t header_end = raw.find("\r\n\r\n");
      if (header_end != std::string::npos) {
        const std::string head = raw.substr(0, header_end);
        const std::string key = "Content-Length:";
        const std::size_t at = head.find(key);
        if (at != std::string::npos) {
          content_length = static_cast<std::size_t>(
              std::strtoul(head.c_str() + at + key.size(), nullptr, 10));
        }
      }
      while (header_end != std::string::npos &&
             raw.size() < header_end + 4 + content_length) {
        const int received = static_cast<int>(
            ::recv(client, buffer, static_cast<int>(sizeof buffer), 0));
        if (received <= 0) break;
        raw.append(buffer, static_cast<std::size_t>(received));
      }
      ++requests_;
      Json message = Json::object();
      message["role"] = "assistant";
      message["content"] = "native follow up answer";
      Json choice = Json::object();
      choice["index"] = 0;
      choice["finish_reason"] = "stop";
      choice["message"] = message;
      Json choices = Json::array();
      choices.push_back(choice);
      Json usage = Json::object();
      usage["prompt_tokens"] = 3;
      usage["completion_tokens"] = 2;
      usage["total_tokens"] = 5;
      Json reply = Json::object();
      reply["id"] = "win32-stub";
      reply["object"] = "chat.completion";
      reply["choices"] = choices;
      reply["usage"] = usage;
      const std::string body = reply.dump();
      const std::string head =
          "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
          "Content-Length: " + std::to_string(body.size()) +
          "\r\nConnection: close\r\n\r\n";
      ::send(client, head.data(), static_cast<int>(head.size()), 0);
      ::send(client, body.data(), static_cast<int>(body.size()), 0);
      net::close_socket(client);
    }
  }

  net::Socket listener_ = net::kInvalid;
  int port_ = 0;
  std::thread thread_;
  std::atomic<bool> stop_{false};
  std::atomic<int> requests_{0};
};

// Paints row zero through the parent's WM_DRAWITEM handler, as the listbox
// does, and scans the memory bitmap for a pixel of the wanted color.
bool painted_with(HWND window, COLORREF wanted) {
  HDC screen = GetDC(nullptr);
  assert(screen != nullptr);
  HDC memory = CreateCompatibleDC(screen);
  assert(memory != nullptr);
  HBITMAP bitmap = CreateCompatibleBitmap(screen, 220, 70);
  assert(bitmap != nullptr);
  const HGDIOBJ old = SelectObject(memory, bitmap);
  RECT background{0, 0, 220, 70};
  FillRect(memory, &background,
           reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
  DRAWITEMSTRUCT item{};
  item.CtlID = HistoryPanel::kControlId;
  item.itemID = 0;
  item.hDC = memory;
  item.rcItem = RECT{0, 0, 220, 62};
  assert(SendMessageW(window, WM_DRAWITEM, 0,
                      reinterpret_cast<LPARAM>(&item)) == TRUE);
  bool painted = false;
  for (int y = 2; y < 60 && !painted; y += 2) {
    for (int x = 2; x < 210; x += 2) {
      const COLORREF color = GetPixel(memory, x, y);
      if (color == wanted) {
        painted = true;
        break;
      }
    }
  }
  SelectObject(memory, old);
  DeleteObject(bitmap);
  DeleteDC(memory);
  ReleaseDC(nullptr, screen);
  return painted;
}

}  // namespace

int main() {
  const std::string unique =
      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
  const std::filesystem::path root =
      std::filesystem::temp_directory_path() / ("ps5h-win32-history-" + unique);
  const std::filesystem::path workspace = root / "ws";
  const std::filesystem::path archive = workspace / ".ps5h" / "sessions";
  std::error_code ignored;
  std::filesystem::create_directories(archive, ignored);
  std::filesystem::create_directories(root / "home", ignored);
  assert(!ignored);
  write_text(archive / "sess-win-older.json",
             record_with("sess-win-older", workspace, "older win32 prompt").dump());
  std::this_thread::sleep_for(std::chrono::milliseconds(1100));
  write_text(archive / "sess-win-newer.json",
             record_with("sess-win-newer", workspace, "newer win32 prompt").dump());

  StubProvider stub;
  Json model = Json::object();
  model["base_url"] = stub.base_url() + "/v1";
  model["model"] = "stub";
  model["api_key_env"] = "PS5H_WIN_TEST_KEY";
  Json roots = Json::array();
  roots.push_back(workspace.string());
  Json config = Json::object();
  config["model"] = model;
  config["allowed_roots"] = roots;
  config["read_roots"] = roots;
  config["max_steps"] = 2;
  config["secret_env"] = Json::array();
  config["endpoints_dir"] = "";
  config["plugins_dir"] = "";
  config["url_policy"]["https_only"] = false;
  config["url_policy"]["allowed_hosts"] = Json::array();
  const std::filesystem::path config_path = root / "config.json";
  write_text(config_path, config.dump(2));

  const std::filesystem::path backend =
      std::filesystem::current_path() / "build" / "harness_e2e.exe";
  assert(std::filesystem::is_regular_file(backend));
  set_env("PS5H_DESKTOP_BACKEND", backend.string());
  set_env("PS5H_HOME", (root / "home").string());
  set_env("PS5H_WIN_TEST_KEY", "test-key");

  DesktopClient client;
  std::string error;
  if (!client.launch({"--config", config_path.string(), "--workspace",
                      workspace.string(), "--sandbox", "workspace-write",
                      "--test-allow-loopback-cleartext"},
                     &error)) {
    std::fprintf(stderr, "win32 history: launch failed: %s\n", error.c_str());
    return 1;
  }
  g_client = &client;

  win32::OpenResult listed = win32::refresh_session_rows(client);
  assert(listed.ok);
  assert(listed.rows.size() == 2);
  assert(listed.rows[0].id == "sess-win-newer");
  assert(listed.rows[1].id == "sess-win-older");
  assert(listed.rows[0].cwd == canonical_text(workspace));
  assert(listed.rows[0].turns == 1);
  assert(listed.rows[0].updated > 0);
  const std::string meta = desktop_session_meta(listed.rows[0]);
  assert(meta.find("1 turn") != std::string::npos);
  assert(meta.find(" turn · ") != std::string::npos);
  assert(!meta.empty() && meta.back() == 'Z');
  assert(desktop_session_directory(listed.rows[0]) ==
         canonical_text(workspace));

  WNDCLASSEXW window_class{};
  window_class.cbSize = sizeof window_class;
  window_class.lpfnWndProc = test_proc;
  window_class.hInstance = GetModuleHandleW(nullptr);
  window_class.hCursor =
      LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
  window_class.lpszClassName = L"Ps5hHistoryTestWindow";
  assert(RegisterClassExW(&window_class) != 0);
  HWND window = CreateWindowExW(
      0, window_class.lpszClassName, L"PS5 Harness history test",
      WS_OVERLAPPEDWINDOW, 0, 0, 800, 600, nullptr, nullptr,
      window_class.hInstance, nullptr);
  assert(window != nullptr);

  HistoryPanel panel;
  g_panel = &panel;
  assert(panel.create(window, window_class.hInstance));
  MoveWindow(panel.control(), 10, 10, 300, 200, TRUE);
  panel.set_rows(listed.rows);
  assert(SendMessageW(panel.control(), LB_GETCOUNT, 0, 0) == 2);
  for (std::size_t i = 0; i < listed.rows.size(); ++i) {
    wchar_t text[512]{};
    assert(SendMessageW(panel.control(), LB_GETTEXT, static_cast<WPARAM>(i),
                        reinterpret_cast<LPARAM>(text)) > 0);
    assert(std::wstring(text).find(i == 0 ? L"newer" : L"older") !=
           std::wstring::npos);
  }
  assert(SendMessageW(panel.control(), LB_GETCURSEL, 0, 0) ==
         static_cast<LRESULT>(-1));
  // Row zero is not active yet: its text renders on the panel background.
  assert(painted_with(window, RGB(238, 244, 255)));

  // A real selection notification to the parent window. This is the same
  // LBN_SELCHANGE the listbox sends on a click, and the handler calls the same
  // row and open code the app uses.
  SendMessageW(panel.control(), LB_SETCURSEL, 0, 0);
  SendMessageW(window, WM_COMMAND,
               MAKEWPARAM(HistoryPanel::kControlId, LBN_SELCHANGE),
               reinterpret_cast<LPARAM>(panel.control()));
  assert(g_open_error.empty());
  assert(g_opened_id == "sess-win-newer");
  assert(g_opened_transcript.find("newer win32 prompt") != std::string::npos);
  assert(g_opened_transcript.find("answer for newer win32 prompt") !=
         std::string::npos);
  assert(SendMessageW(panel.control(), LB_GETCURSEL, 0, 0) == 0);
  assert(panel.selected_id().empty());
  assert(panel.rows()[0].active);
  // The reopened row now paints with the active fill, not the background.
  assert(painted_with(window, RGB(16, 35, 60)));

  std::string turn_error;
  bool streamed = false;
  const Json turn = client.chat_stream(
      "follow up after open",
      [&streamed](const std::string& delta) { streamed = streamed || !delta.empty(); },
      &turn_error);
  assert(streamed);
  assert(turn_error.empty());
  assert(turn["ok"].as_bool(false));
  assert(turn["answer"].as_string() == "native follow up answer");
  assert(stub.request_count() > 0);

  win32::OpenResult after = win32::refresh_session_rows(client);
  assert(after.ok);
  assert(after.rows.size() == 2);  // no new session started
  bool appended = false;
  for (const DesktopSessionRow& row : after.rows) {
    if (row.id == "sess-win-newer") {
      appended = row.turns == 2 && row.active;
    }
  }
  assert(appended);

  g_panel = nullptr;
  g_client = nullptr;
  DestroyWindow(window);
  client.shutdown();
  std::filesystem::remove_all(root, ignored);
  std::printf(
      "win32 history: ok rows=2 opened=sess-win-newer turns=2 painted=1\n");
  return 0;
}

#endif  // _WIN32
