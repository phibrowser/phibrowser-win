// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

// Test-rig verbs for site previews (phi_site_preview_store.h). The store
// talks to Mirage, which needs signed-in Gmail, Notion, Linear and Google
// Calendar sessions to return items; `inject` lands a canned result as a
// reply would, so the card, the pinned dot and the bookmark subtitle can be
// checked on a box without those accounts.

#include <string>
#include <utility>

#include "base/json/json_writer.h"
#include "base/values.h"
#include "client/phi_control_dispatcher.h"
#include "client/phi_coordinator.h"
#include "client/phi_shell_window.h"
#include "client/phi_site_preview_store.h"
#include "client/phi_window_registry.h"

namespace phi_client {

PhiVerbResult PhiControlDispatcher::VerbSitePreviewState(
    const PhiVerbContext& ctx) {
  // {windowId?}: the store's capabilities, entries and watches; with a
  // window, its profile and the card it shows.
  PhiSitePreviewStore* store = PhiSitePreviewStore::Get();
  if (!store) {
    return PhiVerbResult::Fail("not_ready");
  }
  base::DictValue out = store->StateForTesting();
  if (const std::optional<int64_t> window = ctx.params.FindInt64("windowId")) {
    PhiShellWindow* shell =
        coordinator_->registry().ControllerForBrowser(BrowserId{*window});
    if (!shell) {
      return PhiVerbResult::Fail(PhiErrorCode::kWindowNotOpen);
    }
    out.Set("profile", shell->SitePreviewProfile());
    out.Set("cardUrl", shell->SitePreviewCardUrl());
  }
  return PhiVerbResult::Ok(std::move(out));
}

PhiVerbResult PhiControlDispatcher::VerbSitePreviewInject(
    const PhiVerbContext& ctx) {
  // {windowId, url, preview?}: `preview` (a protocol preview object) lands
  // as the fresh result for `url` in the window's profile; without it the
  // query failed.
  PhiSitePreviewStore* store = PhiSitePreviewStore::Get();
  if (!store) {
    return PhiVerbResult::Fail("not_ready");
  }
  const std::optional<int64_t> window = ctx.params.FindInt64("windowId");
  const std::string url = ctx.params.String("url");
  PhiShellWindow* shell =
      window ? coordinator_->registry().ControllerForBrowser(BrowserId{*window})
             : nullptr;
  if (!shell) {
    return PhiVerbResult::Fail(PhiErrorCode::kWindowNotOpen);
  }
  const std::string profile = shell->SitePreviewProfile();
  if (url.empty() || profile.empty()) {
    return PhiVerbResult::Fail(PhiErrorCode::kInvalidPayload);
  }
  std::string json;
  if (const base::DictValue* preview = ctx.params.FindDict("preview")) {
    base::JSONWriter::Write(*preview, &json);
  }
  if (!store->InjectForTesting({profile, url}, json)) {
    return PhiVerbResult::Fail(PhiErrorCode::kInvalidPayload);
  }
  base::DictValue out;
  out.Set("profile", profile);
  return PhiVerbResult::Ok(std::move(out));
}

PhiVerbResult PhiControlDispatcher::VerbSitePreviewSetSettings(
    const PhiVerbContext& ctx) {
  // Each switch given is stored as is (no master/site coupling: that is
  // the Settings rows' and is checked through them).
  PhiSitePreviewSettings settings = coordinator_->settings().site_preview;
  settings.enabled = ctx.params.Bool("enabled", settings.enabled);
  settings.gmail = ctx.params.Bool("gmail", settings.gmail);
  settings.google_calendar =
      ctx.params.Bool("googleCalendar", settings.google_calendar);
  settings.linear = ctx.params.Bool("linear", settings.linear);
  settings.notion = ctx.params.Bool("notion", settings.notion);
  settings.shows_dot = ctx.params.Bool("showsDot", settings.shows_dot);
  coordinator_->SetSitePreviewSettings(settings);
  return PhiVerbResult::Ok();
}

}  // namespace phi_client
