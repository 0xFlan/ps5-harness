#include "history_panel.h"

#if defined(_WIN32)

#include <utility>

namespace ps5h {
namespace win32 {

namespace {

std::wstring wide_text(const std::string& value) {
  if (value.empty()) return std::wstring();
  int size = MultiByteToWideChar(CP_UTF8, 0, value.data(),
                                 static_cast<int>(value.size()), nullptr, 0);
  if (size <= 0) return std::wstring();
  std::wstring out(static_cast<std::size_t>(size), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                      out.data(), size);
  return out;
}

}  // namespace

HistoryPanel::~HistoryPanel() {
  if (control_ != nullptr) DestroyWindow(control_);
  if (background_ != nullptr) DeleteObject(background_);
  if (active_ != nullptr) DeleteObject(active_);
}

bool HistoryPanel::create(HWND parent, HINSTANCE instance) {
  if (control_ != nullptr) return true;
  parent_ = parent;
  background_ = CreateSolidBrush(RGB(11, 17, 28));
  active_ = CreateSolidBrush(RGB(16, 35, 60));
  control_ = CreateWindowExW(
      WS_EX_CLIENTEDGE, L"LISTBOX", L"",
      WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY | LBS_OWNERDRAWFIXED |
          LBS_HASSTRINGS,
      0, 0, 10, 10, parent,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(kControlId)), instance,
      nullptr);
  if (control_ == nullptr) return false;
  SendMessageW(control_, WM_SETFONT,
               reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
  SendMessageW(control_, LB_SETITEMHEIGHT, 0, 62);
  return true;
}

void HistoryPanel::set_rows(std::vector<DesktopSessionRow> rows) {
  rows_ = std::move(rows);
  if (control_ == nullptr) return;
  SendMessageW(control_, LB_RESETCONTENT, 0, 0);
  int active = -1;
  for (std::size_t i = 0; i < rows_.size(); ++i) {
    const std::wstring text = wide_text(rows_[i].title);
    SendMessageW(control_, LB_ADDSTRING, 0,
                 reinterpret_cast<LPARAM>(text.c_str()));
    SendMessageW(control_, LB_SETITEMDATA, static_cast<WPARAM>(i),
                 static_cast<LPARAM>(i));
    if (rows_[i].active) active = static_cast<int>(i);
  }
  SendMessageW(control_, LB_SETCURSEL, static_cast<WPARAM>(active), 0);
  InvalidateRect(control_, nullptr, TRUE);
}

std::string HistoryPanel::selected_id() const {
  if (control_ == nullptr) return std::string();
  const int index = static_cast<int>(SendMessageW(control_, LB_GETCURSEL, 0, 0));
  if (index < 0 || static_cast<std::size_t>(index) >= rows_.size()) {
    return std::string();
  }
  if (rows_[static_cast<std::size_t>(index)].active) return std::string();
  return rows_[static_cast<std::size_t>(index)].id;
}

bool HistoryPanel::draw(const DRAWITEMSTRUCT& item) const {
  if (item.CtlID != kControlId) return false;
  if (item.itemID == static_cast<UINT>(-1) ||
      item.itemID >= rows_.size()) {
    return true;
  }
  const DesktopSessionRow& row = rows_[item.itemID];
  const bool selected = (item.itemState & ODS_SELECTED) != 0 || row.active;
  FillRect(item.hDC, &item.rcItem, selected ? active_ : background_);
  SetBkMode(item.hDC, TRANSPARENT);
  const HGDIOBJ old_font =
      SelectObject(item.hDC, GetStockObject(DEFAULT_GUI_FONT));
  RECT rc = item.rcItem;
  rc.left += 8;
  rc.right -= 6;
  rc.top += 3;
  SetTextColor(item.hDC, RGB(238, 244, 255));
  const std::wstring title = wide_text(row.title);
  DrawTextW(item.hDC, title.c_str(), -1, &rc,
            DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
  rc.top += 13;
  SetTextColor(item.hDC, RGB(142, 163, 191));
  const std::wstring id = wide_text(row.id);
  DrawTextW(item.hDC, id.c_str(), -1, &rc,
            DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
  rc.top += 13;
  const std::wstring meta = wide_text(desktop_session_meta(row));
  DrawTextW(item.hDC, meta.c_str(), -1, &rc,
            DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
  rc.top += 13;
  SetTextColor(item.hDC, RGB(95, 117, 146));
  const std::wstring path = wide_text(desktop_session_directory(row));
  DrawTextW(item.hDC, path.c_str(), -1, &rc,
            DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
  SelectObject(item.hDC, old_font);
  return true;
}

}  // namespace win32
}  // namespace ps5h

#endif  // _WIN32
