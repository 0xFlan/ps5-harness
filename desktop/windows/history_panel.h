#pragma once

#if defined(_WIN32)

#include <windows.h>

#include <string>
#include <vector>

#include "ps5h/desktop_sessions.h"

namespace ps5h {
namespace win32 {

// The owner-drawn Win32 listbox behind the native History column. Creation,
// row storage, painting and the active highlight live here so the Windows app
// and its automated test drive the same control.
class HistoryPanel {
 public:
  static constexpr int kControlId = 115;

  HistoryPanel() = default;
  ~HistoryPanel();
  HistoryPanel(const HistoryPanel&) = delete;
  HistoryPanel& operator=(const HistoryPanel&) = delete;

  bool create(HWND parent, HINSTANCE instance, int dpi = 96);
  HWND control() const { return control_; }
  bool valid() const { return control_ != nullptr; }

  // Replaces the rows and selects the active one without sending a selection
  // notification. Newest-first order is kept as the server sent it.
  void set_rows(std::vector<DesktopSessionRow> rows);
  const std::vector<DesktopSessionRow>& rows() const { return rows_; }

  // The id chosen by a real LBN_SELCHANGE, or empty when the selected row is
  // already active or the index is invalid.
  std::string selected_id() const;

  // WM_DRAWITEM paint. Returns false when the item is not this control's.
  bool draw(const DRAWITEMSTRUCT& item) const;

 private:
  int scaled(int value) const;

  HWND parent_ = nullptr;
  HWND control_ = nullptr;
  std::vector<DesktopSessionRow> rows_;
  HBRUSH background_ = nullptr;
  HBRUSH active_ = nullptr;
  HFONT title_font_ = nullptr;
  HFONT id_font_ = nullptr;
  HFONT meta_font_ = nullptr;
  HFONT path_font_ = nullptr;
  int dpi_ = 96;
};

}  // namespace win32
}  // namespace ps5h

#endif  // _WIN32
