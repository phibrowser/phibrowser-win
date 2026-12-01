// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include <windows.h>

#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/json/json_writer.h"
#include "base/values.h"
#include "client/phi_control_dispatcher.h"
#include "client/phi_coordinator.h"
#include "client/phi_history_page.h"
#include "client/phi_history_service.h"
#include "client/phi_native_pages_host.h"
#include "client/phi_shell_window.h"
#include "client/phi_tab_archive.h"
#include "client/phi_util.h"
#include "client/phi_window_registry.h"

// The box's native History and Auto Archive hooks (test rig only, kHost,
// PHI-2287): read and drive the History page as its controls do, query the
// framework directly, and run an Auto Archive scan on a skewed clock so a
// suite need not wait hours for a tab to go idle.

namespace phi_client {

namespace {

base::DictValue RecordJson(const PhiTabArchiveRecord& record) {
  base::DictValue out;
  out.Set("id", record.id);
  out.Set("archivedAt", static_cast<double>(record.archived_at_ms));
  out.Set("lastActiveAt", static_cast<double>(record.last_active_at_ms));
  out.Set("profileId", record.source_profile_id);
  out.Set("spaceId", record.source_space_id);
  out.Set("spaceName", record.source_space_name);
  out.Set("fromKiosk", record.from_kiosk);
  out.Set("reason", record.reason);
  base::ListValue members;
  for (const PhiTabArchiveRecord::Member& member : record.members) {
    base::DictValue item;
    item.Set("url", member.url);
    item.Set("title", member.title);
    members.Append(std::move(item));
  }
  out.Set("members", std::move(members));
  out.Set("splitLayout", record.split_layout);
  return out;
}

}  // namespace

PhiVerbResult PhiControlDispatcher::VerbHistoryPage(
    const PhiVerbContext& ctx) {
  // {windowId?, action?, ...}: the slot's History page state; with
  // `action` the page acts first (filter, select, delete, open, restore,
  // clear, expand, context, closeContext, refresh — PhiHistoryPage::
  // ActForTest), without its dialogs.
  PhiShellWindow* controller = nullptr;
  if (const int64_t window_id = ctx.params.Int64("windowId", 0)) {
    controller = coordinator_->registry().Resolve(window_id);
  } else {
    controller = coordinator_->FocusedUserController();
  }
  if (!controller || !controller->native_pages()) {
    return PhiVerbResult::Fail(PhiErrorCode::kWindowNotOpen);
  }
  PhiNativePagesHost* pages = controller->native_pages();
  PhiHistoryPage* page = pages->history_page();
  base::DictValue out;
  out.Set("windowId", static_cast<double>(controller->slot().value));
  if (const std::string action = ctx.params.String("action");
      !action.empty()) {
    if (!page || !pages->history_page_mounted()) {
      return PhiVerbResult::Fail("not_mounted");
    }
    std::string error;
    if (!page->ActForTest(action, ctx.params.raw(), &error)) {
      return PhiVerbResult::Fail(error.empty() ? "invalid_payload" : error);
    }
  }
  out.Set("mounted", pages->history_page_mounted());
  if (page) {
    out.Set("page", page->StateForTest());
  }
  return PhiVerbResult::Ok(std::move(out));
}

PhiVerbResult PhiControlDispatcher::VerbHistoryQuery(
    const PhiVerbContext& ctx) {
  // {profileId, kind?, keyword?, host?, begin?, end?, dayStarts?, groupId?,
  // anchorVisitId?, older?, cursor?, limit?} straight to the framework's
  // QueryHistory; answered when Chromium answers.
  PhiHistoryQuery query;
  query.kind = ctx.params.String("kind").empty() ? "visits"
                                                 : ctx.params.String("kind");
  query.keyword = ctx.params.String("keyword");
  query.host = ctx.params.String("host");
  query.begin = ctx.params.Double("begin", 0);
  query.end = ctx.params.Double(
      "end", static_cast<double>(PhiNowUnixMs()) / 1000.0);
  if (const base::ListValue* days = ctx.params.FindList("dayStarts")) {
    for (const base::Value& day : *days) {
      if (day.is_double() || day.is_int()) {
        query.day_starts.push_back(day.GetDouble());
      }
    }
  }
  query.group_id = ctx.params.String("groupId");
  query.anchor_visit_id = ctx.params.String("anchorVisitId");
  query.older = ctx.params.Bool("older", true);
  query.cursor = ctx.params.String("cursor");
  query.limit = ctx.params.Int("limit", 150);
  const std::string profile_id = ctx.params.String("profileId");
  const int reply_id =
      RegisterPendingReply(/*document=*/false, /*include_html=*/false);
  PhiControlDispatcher* self = this;
  PhiHistoryService::Get().Query(
      profile_id, query, [self, reply_id](const PhiHistoryResults& page) {
        base::DictValue out;
        out.Set("ok", true);
        out.Set("status", static_cast<int>(page.status));
        base::ListValue visits;
        for (const PhiHistoryVisit& visit : page.visits) {
          base::DictValue item;
          item.Set("id", visit.id);
          item.Set("url", visit.url);
          item.Set("title", visit.title);
          item.Set("time", visit.time);
          visits.Append(std::move(item));
        }
        base::ListValue groups;
        for (const PhiHistoryGroup& group : page.groups) {
          base::DictValue item;
          item.Set("id", group.id);
          item.Set("url", group.latest.url);
          item.Set("count", group.count);
          item.Set("dayStart", group.day_start);
          groups.Append(std::move(item));
        }
        out.Set("visits", std::move(visits));
        out.Set("groups", std::move(groups));
        out.Set("nextCursor", page.next_cursor);
        std::string json;
        base::JSONWriter::Write(out, &json);
        self->CompletePendingReply(reply_id, std::move(json));
      });
  return PhiVerbResult::Deferred(reply_id);
}

PhiVerbResult PhiControlDispatcher::VerbArchiveList(
    const PhiVerbContext& ctx) {
  // {profileId?}: the Archived Tabs entries (pending ones hidden), newest
  // first, and each profile's Auto Archive setting.
  PhiTabArchive& archive = coordinator_->tab_archive();
  base::ListValue records;
  for (const PhiTabArchiveRecord& record :
       archive.List(ctx.params.String("profileId"))) {
    records.Append(RecordJson(record));
  }
  base::DictValue out;
  out.Set("records", std::move(records));
  out.Set("kioskMinutes", archive.KioskMinutes());
  if (!ctx.params.String("profileId").empty()) {
    out.Set("minutes", archive.IdleMinutes(ctx.params.String("profileId")));
  }
  const PhiTabArchive::ScanReport& scan = archive.last_scan();
  base::DictValue last;
  last.Set("archived", scan.archived);
  last.Set("discarded", scan.discarded);
  last.Set("considered", scan.considered);
  last.Set("at", static_cast<double>(scan.at_ms));
  out.Set("lastScan", std::move(last));
  return PhiVerbResult::Ok(std::move(out));
}

PhiVerbResult PhiControlDispatcher::VerbArchiveSet(
    const PhiVerbContext& ctx) {
  // {profileId, minutes} sets a profile's "Archive tabs after";
  // {kioskMinutes} the Kiosk setting — as the Settings rows do.
  PhiTabArchive& archive = coordinator_->tab_archive();
  bool any = false;
  if (ctx.params.Has("minutes")) {
    const std::string profile_id = ctx.params.String("profileId");
    if (profile_id.empty()) {
      return PhiVerbResult::Fail(PhiErrorCode::kInvalidPayload);
    }
    archive.SetIdleMinutes(profile_id, ctx.params.Int("minutes", 0));
    any = true;
  }
  if (ctx.params.Has("kioskMinutes")) {
    archive.SetKioskMinutes(ctx.params.Int("kioskMinutes", 0));
    any = true;
  }
  if (!any) {
    return PhiVerbResult::Fail(PhiErrorCode::kInvalidPayload);
  }
  return PhiVerbResult::Ok();
}

PhiVerbResult PhiControlDispatcher::VerbArchiveRun(
    const PhiVerbContext& ctx) {
  // {skewMs?}: one scan now, reading the clock (and every tab's idle time)
  // as skewMs later. The closes settle after; read archive.list.
  PhiTabArchive& archive = coordinator_->tab_archive();
  archive.CheckNow(ctx.params.Int64("skewMs", 0));
  const PhiTabArchive::ScanReport& scan = archive.last_scan();
  base::DictValue out;
  out.Set("archived", scan.archived);
  out.Set("discarded", scan.discarded);
  out.Set("considered", scan.considered);
  base::ListValue closed;
  for (const std::string& url : scan.closed_urls) {
    closed.Append(url);
  }
  out.Set("closed", std::move(closed));
  return PhiVerbResult::Ok(std::move(out));
}

PhiVerbResult PhiControlDispatcher::VerbArchiveRestore(
    const PhiVerbContext& ctx) {
  // {ids, spaceId}: restores as the page's Restore does; answered when the
  // restore lands (or fails).
  const std::vector<std::string> ids = ctx.params.StringList("ids");
  const std::string space_id = ctx.params.String("spaceId");
  if (ids.empty() || space_id.empty()) {
    return PhiVerbResult::Fail(PhiErrorCode::kInvalidPayload);
  }
  const int reply_id =
      RegisterPendingReply(/*document=*/false, /*include_html=*/false);
  PhiControlDispatcher* self = this;
  coordinator_->tab_archive().Restore(
      ids, space_id,
      [self, reply_id](const std::set<std::string>& restored,
                       const std::string& error) {
        base::DictValue out;
        out.Set("ok", true);
        base::ListValue list;
        for (const std::string& id : restored) {
          list.Append(id);
        }
        out.Set("restored", std::move(list));
        out.Set("error", error);
        std::string json;
        base::JSONWriter::Write(out, &json);
        self->CompletePendingReply(reply_id, std::move(json));
      });
  return PhiVerbResult::Deferred(reply_id);
}

}  // namespace phi_client
