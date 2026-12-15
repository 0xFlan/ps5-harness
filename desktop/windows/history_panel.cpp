#include "history_panel.h"

#if defined(_WIN32)

#include <utility>

namespace ps5h {
namespace win32 {

namespace {

constexpr COLORREF kBackground = RGB(6, 6, 7);
constexpr COLORREF kActive = RGB(16, 35, 60);
constexpr COLORREF kActiveLine = RGB(34, 55, 86);
constexpr COLORREF kInk = RGB(238, 244, 255);
constexpr COLORREF kAccent = RGB(238, 244, 255);
constexpr COLORREF kMuted = RGB(158, 162, 170);
constexpr COLORREF kDim = RGB(104, 108, 116);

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

HFONT make_font(int height, int weight) {
  return CreateFontW(-height, 0, 0, 0, weight, FALSE, FALSE, FALSE,
                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                     CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
}

void draw_line(HDC dc, const std::wstring& text, RECT rc, HFONT font,
               COLORREF color) {
  const HGDIOBJ old = SelectObject(dc, font);
  SetBkMode(dc, TRANSPARENT);
  SetTextColor(dc, color);
  DrawTextW(dc, text.c_str(), -1, &rc,
            DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
  SelectObject(dc, old);
}

void fill_round_rect(HDC dc, const RECT& rc, int radius, COLORREF fill,
                     COLORREF border, int border_width) {
  const HBRUSH brush = CreateSolidBrush(fill);
  const HPEN pen = CreatePen(PS_SOLID, border_width, border);
  const HGDIOBJ old_brush = SelectObject(dc, brush);
  const HGDIOBJ old_pen = SelectObject(dc, pen);
  RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, radius * 2, radius * 2);
  SelectObject(dc, old_pen);
  SelectObject(dc, old_brush);
  DeleteObject(pen);
  DeleteObject(brush);
}

}  // namespace

HistoryPanel::~HistoryPanel() {
  if (control_ != nullptr) DestroyWindow(control_);
  if (background_ != nullptr) DeleteObject(background_);
  if (active_ != nullptr) DeleteObject(active_);
  if (title_font_ != nullptr) DeleteObject(title_font_);
  if (id_font_ != nullptr) DeleteObject(id_font_);
  if (meta_font_ != nullptr) DeleteObject(meta_font_);
  if (path_font_ != nullptr) DeleteObject(path_font_);
}

int HistoryPanel::scaled(int value) const {
  return MulDiv(value, dpi_, 96);
}

bool HistoryPanel::create(HWND parent, HINSTANCE instance, int dpi) {
  if (control_ != nullptr) return true;
  parent_ = parent;
  dpi_ = dpi > 0 ? dpi : 96;
  background_ = CreateSolidBrush(kBackground);
  active_ = CreateSolidBrush(kActive);
  title_font_ = make_font(scaled(12), FW_SEMIBOLD);
  id_font_ = make_font(scaled(10), FW_MEDIUM);
  meta_font_ = make_font(scaled(10), FW_NORMAL);
  path_font_ = make_font(scaled(10), FW_NORMAL);
  control_ = CreateWindowExW(
      0, L"LISTBOX", L"",
      WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY | LBS_OWNERDRAWFIXED |
          LBS_HASSTRINGS,
      0, 0, 10, 10, parent,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(kControlId)), instance,
      nullptr);
  if (control_ == nullptr) return false;
  SendMessageW(control_, WM_SETFONT,
               reinterpret_cast<WPARAM>(meta_font_), TRUE);
  SendMessageW(control_, LB_SETITEMHEIGHT, 0, scaled(66));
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
  RECT rc = item.rcItem;
  FillRect(item.hDC, &rc, background_);
  if (selected) {
    RECT box = rc;
    box.left += scaled(2);
    box.right -= scaled(2);
    box.top += scaled(2);
    box.bottom -= scaled(2);
    fill_round_rect(item.hDC, box, scaled(6), kActive, kActiveLine, 1);
    RECT bar{box.left, box.top + scaled(10), box.left + scaled(2),
             box.bottom - scaled(10)};
    const HBRUSH bar_brush = CreateSolidBrush(kAccent);
    FillRect(item.hDC, &bar, bar_brush);
    DeleteObject(bar_brush);
  }

  const int left = rc.left + scaled(17);
  const int right = rc.right - scaled(10);
  const std::wstring title = wide_text(row.title);
  const std::wstring meta = wide_text(desktop_session_meta(row));
  const std::wstring path = wide_text(desktop_session_directory(row));
  RECT line{left, rc.top + scaled(9), right, rc.top + scaled(25)};
  draw_line(item.hDC, title, line, title_font_, kInk);
  line = RECT{left, rc.top + scaled(27), right, rc.top + scaled(39)};
  draw_line(item.hDC, meta, line, meta_font_, kMuted);
  line = RECT{left, rc.top + scaled(40), right, rc.top + scaled(54)};
  draw_line(item.hDC, path, line, path_font_, kDim);
  return true;
}

}  // namespace win32
}  // namespace ps5h

#endif  // _WIN32
