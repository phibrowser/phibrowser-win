// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_MIGRATION_WINDOW_H_
#define PHIBROWSER_WIN_CLIENT_PHI_MIGRATION_WINDOW_H_

#include <windows.h>

#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/memory/raw_ptr_exclusion.h"
#include "client/phi_arc_migration.h"
#include "client/phi_browser_import.h"
#include "client/phi_secondary_window.h"

namespace phi_client {

// What the preview was built from: read once when the window opens, read
// again (and compared) when Start is pressed.
struct PhiMigrationSnapshot {
  PhiArcSidebar sidebar;
  std::vector<PhiChromiumProfile> arc_profiles;
  // Every Phi profile name in use: the plan never reuses one.
  std::vector<std::string> taken_names;
  // The data account the preview belongs to.
  std::string account_id;
  // The Arc Spaces an earlier migration on this account already brought
  // over. The already-migrated banner and the "Migrate Again?" question are
  // only for a selection that ticks one of them (never with a journal: a
  // rerun then only adds what is missing).
  std::set<std::string> migrated_space_ids;
  bool MigratedBefore(const PhiArcMigrationSelection& selection) const {
    for (const std::string& id : selection.ticked_space_ids) {
      if (migrated_space_ids.count(id)) {
        return true;
      }
    }
    return false;
  }
  // What earlier runs recorded for the account (phi_arc_migration_journal.h).
  bool has_journal = false;
  PhiArcJournal journal;
  // The account's profiles (id to name) and stored Space ids, read with
  // the journal, and the Space ids bound to each profile (sync-hidden ones
  // included).
  std::map<std::string, std::string> existing_profiles;
  std::set<std::string> existing_spaces;
  std::map<std::string, std::vector<std::string>> profile_spaces;
};

enum class PhiMigrationStartResult {
  kStarted,
  kCancelled,    // The rerun confirmation was declined.
  kBusy,         // A migration or an import is running.
  kStale,        // Arc or Phi changed: the window shows the new list.
  kUnavailable,  // The framework, the account or the window went away.
};

// "Migrate from Arc…": the Mac's preview step (BrowserMigrationWizard), one
// window in place of the old confirmation box. Arc's profiles and their
// Spaces as checkboxes, all ticked; a profile's box is derived from its
// Spaces (on / mixed / off). Start hands the ticked Spaces to the
// coordinator, which revalidates and runs the existing migration; progress
// and the report are the coordinator's, as before. New profiles only.
class PhiMigrationWindow : public PhiSecondaryWindow {
 public:
  class Host {
   public:
    virtual ~Host() = default;
    // Everything by value: the host never holds the window, which may be
    // destroyed during a confirmation; it finds it again through Current()
    // after checking ::IsWindow(owner). On kStale the host has refreshed the
    // live window.
    virtual PhiMigrationStartResult StartArcMigration(
        PhiArcMigrationSelection selection,
        PhiMigrationSnapshot shown,
        HWND owner,
        HWND invoker) = 0;
  };

  // Opens (or fronts, with the new snapshot) the window. `anchor` is the
  // browser window it was invoked from: its owner, and the `invoker` Start
  // revalidates.
  static void Open(Host* host, PhiMigrationSnapshot snapshot, HWND anchor);
  static PhiMigrationWindow* Current();
  // Sign-out or a switch to another account: the preview belonged to the
  // account being left.
  static void CloseForAccountChange();

  // Arc or Phi changed under the preview: keeps the ticked Spaces still
  // there and says the list changed.
  void Refresh(PhiMigrationSnapshot snapshot);
  const std::string& account_id() const { return snapshot_.account_id; }

  // The harness (agentSpace.migration.*): the rows and their state, and a
  // control pressed by name: "profile" (value: Arc profile directory),
  // "space" (value: Arc Space id), "history" (value "2000", "10000" or
  // "all": how much of each profile's history comes over), "start",
  // "cancel". Empty on success,
  // else "unknown_action", "invalid_value", "disabled" or the refused
  // start's reason ("busy", "stale", "cancelled", "unavailable").
  std::string StateJson() const;
  std::string Drive(const std::string& action, const std::string& value);

 protected:
  void Paint(HDC dc, const RECT& dirty) override;
  void OnHover(int hit, int previous) override;
  void OnClick(int hit, POINT client_pt) override;
  void OnWheel(int delta, POINT client_pt) override;
  bool OnKey(WPARAM virtual_key) override;
  void OnEscape() override;
  void OnDpiChanged(UINT old_dpi) override;
  void OnNcDestroy() override;
  void OnColorsChanged() override;
  LRESULT OnWindowMessage(UINT message,
                          WPARAM wparam,
                          LPARAM lparam,
                          bool* handled) override;

 private:
  enum class Control {
    kNone,
    kProfile,
    kSpace,
    kInfo,
    kStart,
    kCancel,
    kHistoryLimit,
  };
  // One line of the list, in list coordinates (before scrolling).
  struct Item {
    Control control = Control::kNone;
    int row = 0;
    int space = -1;
    RECT rect{};
  };
  struct Button {
    Control control = Control::kNone;
    std::wstring text;
    int role = 0;  // PhiPopupButtonRole
    bool enabled = true;
    RECT rect{};
  };

  PhiMigrationWindow(Host* host, PhiMigrationSnapshot snapshot, HWND anchor);
  ~PhiMigrationWindow() override;
  bool OpenWindow();
  void Rebuild();
  void SetProfile(int row);
  void SetSpace(int row, int space);
  // How much history comes over (PHI-2374): the menu under the pill, and
  // the choice.
  void PickHistoryLimit();
  void SetHistoryLimit(int limit);
  PhiMigrationStartResult Start();
  bool CanStart() const;
  // "Will create…", and the Spaces an earlier run migrated; empty when
  // Start is off.
  std::wstring SummaryText() const;
  // The notices under the list, in order; `second` marks the one that
  // explains why Start is disabled.
  std::vector<std::pair<std::wstring, bool>> Notices() const;

  static int KeyOf(Control control, int row, int space);
  std::wstring ItemName(const Item& item) const;
  bool ItemEnabled(const Item& item) const;
  // Keyboard focus: an index into Focusables(), -1 for none.
  std::vector<int> Focusables() const;  // Keys, in Tab order.
  void MoveFocus(int key, bool announce);
  void ScrollFocusIntoView();
  void Press(int key);

  HFONT TitleFont();
  HFONT BodyFont();
  HFONT SmallFont();
  HFONT GlyphFont(int size);
  int MeasureHeight(HFONT font, const std::wstring& text, int width);
  void Layout();

  RAW_PTR_EXCLUSION Host* const host_;
  PhiMigrationSnapshot snapshot_;
  HWND anchor_ = nullptr;
  PhiArcMigrationSelection selection_;
  std::vector<PhiArcPreviewRow> rows_;
  PhiArcMigrationPlan plan_;
  bool plan_changed_ = false;
  // Set while the host handles Start (it may show the rerun confirmation,
  // which does not disable this window): a second Start is ignored.
  bool starting_ = false;

  std::vector<Item> items_;
  int list_height_ = 0;  // All items, unscrolled.
  int scroll_ = 0;
  int focus_key_ = 0;    // 0 = none.
  bool keyboard_ = false;
  bool fitting_ = false;

  RECT title_rect_{};
  RECT subtitle_rect_{};
  RECT banner_rect_{};
  RECT list_rect_{};  // The visible well.
  RECT summary_rect_{};
  RECT history_line_{};    // "History to import" and its pill.
  RECT history_picker_{};
  struct Notice {
    std::wstring text;
    RECT rect{};
    bool blocker = false;
  };
  std::vector<Notice> notices_;
  std::vector<Button> buttons_;
  HBRUSH bg_brush_ = nullptr;
};

}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_MIGRATION_WINDOW_H_
