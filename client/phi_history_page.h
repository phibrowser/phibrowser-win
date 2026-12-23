// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_HISTORY_PAGE_H_
#define PHIBROWSER_WIN_CLIENT_PHI_HISTORY_PAGE_H_

#include <windows.h>

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "base/memory/raw_ptr_exclusion.h"
#include "base/values.h"
#include "client/phi_history_service.h"
#include "client/phi_panel.h"
#include "client/phi_tab_archive_store.h"
#include "client/phi_theme.h"

namespace phi_client {

class PhiShellWindow;

// The Mac's native History page (52a6f6e2: NativeHistoryView, HistoryListView,
// NativeHistoryModel): the window profile's browsing history and its
// Archived Tabs, drawn natively over the content card while the active tab
// sits on chrome://history (Archived Tabs on chrome://history/archived), the
// third URL-driven page beside the bookmark manager and the new-tab page.
//
// Visits: keyword search, an exact-host website filter, the date filters
// (Any Time, Today, Yesterday, Last 7 Days, a custom range), single or
// grouped visits under day headers, the visits around an item, multi-select
// (at most 500) with Delete and Open (at most 50, one background batch), and
// Clear History for a period. Every query runs in Chromium (PhiFramework's
// ABI 12 native History calls); the page holds one snapshot query and pages
// it. Archived Tabs: the profile's Auto Archive entries, filtered the same
// way plus their source (a Space, or Kiosk), restored or deleted whole.
class PhiHistoryPage : public PhiPanel {
 public:
  explicit PhiHistoryPage(PhiShellWindow* controller);
  ~PhiHistoryPage() override;

  PhiHistoryPage(const PhiHistoryPage&) = delete;
  PhiHistoryPage& operator=(const PhiHistoryPage&) = delete;

  // chrome://history and phi://history, with any path.
  static bool IsHistoryUrl(const std::string& url);
  // chrome://history/archived.
  static bool IsArchiveUrl(const std::string& url);

  // Shows the page for the tab's route (`archives` = Archived Tabs) over the
  // tab `tab_id`. Each History tab starts with clear filters, as each Mac
  // History tab has its own page.
  void Show(bool archives, int tab_id);
  // The Library's History section (the Mac's LibraryHistoryPane, 65351d8e):
  // the same page as a child of `parent` filling `bounds` (the parent's
  // client px) instead of standing over the content card. It has no tab of
  // its own to navigate, so an opened page goes to a new tab and
  // `on_open` (the Library dismissing itself) runs after it; the
  // Visits / Archived Tabs switch only changes the page's own tab.
  void ShowEmbedded(HWND parent,
                    const RECT& bounds,
                    std::function<void()> on_open);
  // The Library's content rect moved.
  void MoveEmbedded(const RECT& bounds);
  bool embedded() const { return embedded_; }
  // Ctrl+F in the Library: the keyword field takes the focus, its text
  // selected.
  void FocusSearch();
  void Hide();
  bool visible() const;
  void Reposition();
  void Refresh();

  // The rig's view and hands (dev-hooks verbs history.page / history.act).
  base::DictValue StateForTest() const;
  bool ActForTest(const std::string& action,
                  const base::DictValue& params,
                  std::string* error);

 protected:
  void Paint(HDC dc, const RECT& dirty) override;
  void OnSize(int width, int height) override;
  void OnDpiChanged(UINT old_dpi) override;
  void OnMouseDown(int hit, POINT client_pt) override;
  void OnWheel(int delta, POINT client_pt) override;
  bool OnKey(WPARAM virtual_key) override;
  void OnEscape() override;
  void OnTimerFired(UINT_PTR id) override;
  PhiPalette QueryPalette() const override;
  LRESULT OnMessage(UINT message,
                    WPARAM wparam,
                    LPARAM lparam,
                    bool* handled) override;

 private:
  enum class Tab { kVisits, kArchives };
  enum class Range { kAll, kToday, kYesterday, kWeek, kCustom };
  enum class RowKind { kDay, kVisit, kGroup, kGroupVisit, kArchive, kMore };
  struct Row {
    RowKind kind = RowKind::kVisit;
    PhiHistoryVisit visit;     // kVisit, kGroupVisit; kGroup's latest.
    PhiHistoryGroup group;     // kGroup.
    PhiTabArchiveRecord archive;  // kArchive.
    double day = 0;            // kDay: the local day start.
    std::wstring label;        // kDay.
    RECT bounds{};
    RECT check{};
    RECT twisty{};
    // The selection key: a visit id or an archive id ("" for headers).
    std::string Key() const;
    std::string Url() const;
  };
  struct Field {
    HWND hwnd = nullptr;
    RECT box{};
    WNDPROC base_proc = nullptr;
    std::unique_ptr<PhiLayerSurface> surface;
    const char* placeholder_key = nullptr;
    COLORREF ground = CLR_INVALID;
  };

  void EnsureWindow();
  void EnsureField(Field* field, int id, const char* placeholder_key);
  static LRESULT CALLBACK FieldProc(HWND hwnd,
                                    UINT msg,
                                    WPARAM wparam,
                                    LPARAM lparam);
  void LayoutChrome();
  void RebuildHits();
  void LayoutRows();
  RECT BodyRect() const;
  int ContentHeight() const;
  void ClampScroll();
  int RowAt(POINT pt) const;

  std::string ProfileId() const;
  bool Unavailable() const;
  int64_t ActiveBrowser() const;

  // Starts the query for the current filter from the first page.
  void Reload();
  void LoadMore();
  // Days the "All dates" range of a grouped query covers.
  int RetentionHorizonDays() const;
  void OnVisitsPage(uint64_t generation, const PhiHistoryResults& page);
  void LoadArchives();
  void ExpandGroup(const std::string& group_id);
  void SetMessage(const std::wstring& message);

  // The query's [begin, end) and the day starts a grouped query needs.
  bool QueryBounds(double* begin, double* end) const;
  std::vector<double> DayStarts(double begin, double end) const;
  void AppendVisit(const PhiHistoryVisit& visit, RowKind kind);

  void ClickRow(int index, POINT pt, bool ctrl, bool shift);
  void ToggleSelection(const std::string& key);
  void SelectAll();
  void OpenUrl(const std::string& url, bool new_tab);
  void OpenSelection();
  void DeleteSelection(bool confirm);
  void RestoreSelection(const std::string& space_id);
  void ClearHistoryDialog();
  void ClearHistory(int period, bool include_site_data);
  void ChooseCustomRange();
  void ChooseSource();
  void ContextMenu(int index, POINT pt);
  void ShowContext(const PhiHistoryVisit& anchor);
  void LoadContext(bool older);
  void CloseContext();

  void PaintHeader(HDC dc, const PhiPalette& palette, const RECT& rc);
  void PaintRow(HDC dc, const Row& row, const PhiPalette& palette);
  void PaintContext(HDC dc, const PhiPalette& palette);
  void PaintChip(HDC dc,
                 const RECT& bounds,
                 const std::wstring& text,
                 bool on,
                 const PhiPalette& palette);
  const std::vector<unsigned char>* Favicon(const std::string& url,
                                            int* width,
                                            int* height);

  RAW_PTR_EXCLUSION PhiShellWindow* const controller_;
  Tab tab_ = Tab::kVisits;
  int tab_id_ = 0;  // The History tab the page stands over.
  // Embedded in the Library (ShowEmbedded).
  bool embedded_ = false;
  HWND embedded_parent_ = nullptr;
  RECT embedded_bounds_{};
  std::function<void()> on_open_;
  Range range_ = Range::kAll;
  double custom_begin_ = 0;  // Local day starts, seconds since 1970.
  double custom_end_ = 0;
  bool grouped_ = false;
  std::string source_;  // Archives: "" all, "kiosk", or a Space id.
  std::wstring keyword_;
  std::wstring host_input_;
  std::string host_;  // Normalized; "" = no website filter.
  bool host_invalid_ = false;

  std::vector<Row> rows_;
  std::vector<PhiHistoryVisit> visits_;  // Single-visit mode.
  std::vector<PhiHistoryGroup> groups_;  // Grouped mode.
  std::map<std::string, std::vector<PhiHistoryVisit>> expanded_;
  std::vector<PhiTabArchiveRecord> archives_;
  std::string next_cursor_;
  double query_begin_ = 0;
  double query_end_ = 0;
  std::vector<double> day_starts_;
  bool loading_ = false;
  bool load_failed_ = false;
  uint64_t generation_ = 0;
  int64_t request_ = 0;
  std::string request_profile_;
  bool new_activity_ = false;
  std::wstring message_;

  std::set<std::string> selected_;
  std::string anchor_key_;
  int scroll_ = 0;

  // Visits Around This: a card over the list.
  bool context_open_ = false;
  PhiHistoryVisit context_anchor_;
  std::vector<PhiHistoryVisit> context_newer_;  // Oldest first.
  std::vector<PhiHistoryVisit> context_older_;  // Newest first.
  std::string context_newer_cursor_;
  std::string context_older_cursor_;
  RECT context_card_{};
  std::vector<std::pair<RECT, std::string>> context_rows_;  // rect, url

  Field search_;
  Field website_;
  HBRUSH field_brush_ = nullptr;
  COLORREF field_brush_color_ = 0;

  // Header geometry (client px).
  RECT tab_visits_{}, tab_archives_{}, clear_button_{}, refresh_pill_{};
  RECT chips_[5]{};
  RECT group_chip_{}, source_chip_{};
  RECT sel_open_{}, sel_delete_{}, sel_clear_{};
  RECT context_earlier_{}, context_later_{}, context_close_{};

  int history_observer_ = 0;
  int archive_observer_ = 0;
  UINT_PTR filter_timer_ = 0;

  struct Icon {
    std::vector<unsigned char> bgra;
    int width = 0;
    int height = 0;
  };
  std::map<std::string, Icon> favicons_;  // By host.
  std::set<std::string> favicon_misses_;
};

}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_HISTORY_PAGE_H_
