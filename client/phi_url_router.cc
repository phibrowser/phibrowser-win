// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_url_router.h"
#include "client/phi_data_core_ui_session.h"
#include "base/rand_util.h"
#include <set>

#include <windows.h>

#include <utility>

#include "base/json/json_writer.h"
#include "base/strings/utf_string_conversions.h"
#include "base/values.h"
#include "chrome/browser/phinomenon/phi_framework/phi_framework_api.h"
#include "client/phi_i18n.h"
#include "client/phi_prompt.h"
#include "client/phi_space_manager.h"
#include "client/phi_url_rule_normalize.h"
#include "client/phi_shell_window.h"

namespace phi_client {

PhiUrlRouter::PhiUrlRouter(model::PhiSpacesModel& model,
                           PhiWindowRegistry& registry,
                           phi_framework::PhiFramework& framework,
                           Host& host,
                           DirtyCallback dirty)
    : model_(model),
      registry_(registry),
      framework_(framework),
      host_(host),
      dirty_(std::move(dirty)) {}

PhiUrlRouter::~PhiUrlRouter() = default;

bool PhiUrlRouter::CoreRouted() const {
  auto* ui=host_.CoreRules();return ui && ui->store().route()!=data_core::BrowserStore::Route::kLegacy;
}
const model::PhiSpacesModel& PhiUrlRouter::ReadModel() const {
  if(!CoreRouted())return model_;
  model::PhiSpacesModel next;next.spaces.clear();next.default_space_id.clear();
  auto* ui=host_.CoreRules();auto rules=ui->Rules();auto spaces=ui->Spaces();
  if(rules && spaces){
    next.default_space_id=spaces->default_space;
    for(const auto& row:spaces->spaces)if(row.profile_available)
      next.spaces.push_back({row.id,row.name,row.profile,row.icon_name});
    for(const auto& row:rules->rules){
      model::UrlRule rule;rule.id=row.id;rule.host=row.host;rule.path_prefix=row.path_prefix.value_or("");rule.ask=row.ask;
      using Target=data_core::model::RuleView::Target;
      switch(row.target){
        case Target::kDefaultSpace:rule.space_id=spaces->default_space;break;
        case Target::kSpace:rule.space_id=row.space;break;
        case Target::kKiosk:rule.space_id=kPhiKioskRuleTargetId;break;
        case Target::kIncognito:rule.space_id=kPhiIncognitoRuleTargetId;break;
      }
      next.url_rules.push_back(std::move(rule));
    }
  }
  if(next!=core_projection_)core_projection_=std::move(next);
  return core_projection_;
}
std::string PhiUrlRouter::RulesVersion() const {
  if(!CoreRouted())return "legacy:"+std::to_string(model_.url_rules_generation);
  auto* ui=host_.CoreRules();auto s=ui->store().snapshot();
  if(!s || !ui->Rules())return {};
  return std::to_string(s->generation)+":"+s->store+":"+std::to_string(s->revision);
}
bool PhiUrlRouter::ReplaceRulesWithReply(const std::vector<model::UrlRule>& rows,
                                        const std::string& version,std::function<void(bool)> done){
  if(!done || version.empty() || version!=RulesVersion())return false;
  if(!CoreRouted()){ReplaceRules(rows);done(true);return true;}
  auto* ui=host_.CoreRules();auto view=ui->Rules();auto spaces=ui->Spaces();
  if(!view || !spaces)return false;
  data_core::host::EditRules edits;std::set<std::string> seen;
  // Rules are ordered within their target in core, matching Linux's view.
  std::map<std::string,int64_t> positions;
  for(const auto& input:rows){
    const auto row=CanonicalUrlRule(input);
    if(row.host.empty() || row.space_id.empty())return false;
    const data_core::model::RuleView* previous=nullptr;
    if(!row.id.empty()){
      if(!seen.insert(row.id).second)return false;
      for(const auto& old:view->rules)if(old.id==row.id)previous=&old;
      if(!previous)return false;
    }
    data_core::host::RuleTarget target;
    // Preserve the default-role target when the editor left its display
    // target unchanged; do not turn a role into today's literal Space ID.
    if(previous && previous->target==data_core::model::RuleView::Target::kDefaultSpace && row.space_id==spaces->default_space)
      target.kind.emplace<data_core::host::RuleTarget::kDefaultSpace>();
    else if(UrlRuleTargetIsKiosk(row.space_id))target.kind.emplace<data_core::host::RuleTarget::kKiosk>();
    else if(UrlRuleTargetIsIncognito(row.space_id))target.kind.emplace<data_core::host::RuleTarget::kIncognito>();
    else {
      bool live=false;for(const auto& space:spaces->spaces)if(space.id==row.space_id)live=space.profile_available;
      if(!live)return false;
      target.kind.emplace<data_core::host::RuleTarget::kSpace>(row.space_id);
    }
    data_core::host::RuleContent content;content.host=row.host;content.ask=row.ask;
    if(!row.path_prefix.empty())content.path_prefix=row.path_prefix;
    const std::string group=std::to_string(target.kind.index())+":"+row.space_id;
    const auto index=positions[group]++;
    if(previous){
      data_core::host::RuleEdit edit;edit.id=row.id;edit.content=std::move(content);edit.target=std::move(target);edit.index=index;
      edits.edits.push_back(std::move(edit));
    }else{
      data_core::host::RuleCreate create;create.content=std::move(content);create.target=std::move(target);create.index=index;
      edits.creates.push_back(std::move(create));
    }
  }
  for(const auto& row:view->rules)if(!seen.contains(row.id))edits.deletes.push_back(row.id);
  if(edits.edits.empty() && edits.creates.empty() && edits.deletes.empty()){done(true);return true;}
  std::string operation(16,'\0');base::RandBytes(operation.data(),operation.size());
  return ui->EditRules(std::move(operation),std::move(edits),[done=std::move(done)](auto result){
    bool ok=result.status==data_core::CommandWork::Status::kCompleted && result.outcome;
    if(ok){const auto kind=result.outcome->kind.index();ok=kind==data_core::host::Outcome::kChanged || kind==data_core::host::Outcome::kUnchanged || kind==data_core::host::Outcome::kRulesCreated;}
    done(ok);
  });
}

// --- Rules ----------------------------------------------------------------------

std::vector<PhiUrlRuleRow> PhiUrlRouter::RulesWithIds() const {
  std::vector<PhiUrlRuleRow> rows;
  rows.reserve(rules().size());
  for (size_t i = 0; i < rules().size(); ++i) {
    rows.push_back({UrlRuleIdAt(ReadModel(), i), rules()[i]});
  }
  return rows;
}

void PhiUrlRouter::AddRule(const std::string& space_id,
                           const std::string& host,
                           const std::string& path_prefix,
                           bool ask) {
  if(CoreRouted())return;
  if (!AddUrlRuleTo(&model_, space_id, host, path_prefix, ask)) {
    return;
  }
  MarkDirty();
  host_.SchedulePushRoutingTable();
}

void PhiUrlRouter::SetRulePattern(int index,
                                  const std::string& host,
                                  const std::string& path_prefix) {
  if(CoreRouted())return;
  if (!SetUrlRulePatternIn(&model_, index, host, path_prefix)) {
    return;
  }
  MarkDirty();
  host_.SchedulePushRoutingTable();
}

void PhiUrlRouter::SetRuleTarget(int index,
                                 const std::string& space_id,
                                 bool ask) {
  if(CoreRouted())return;
  if (!SetUrlRuleTargetIn(&model_, index, space_id, ask)) {
    return;
  }
  MarkDirty();
  host_.SchedulePushRoutingTable();
}

void PhiUrlRouter::RemoveRule(int index) {
  if(CoreRouted())return;
  if (!RemoveUrlRuleFrom(&model_, index)) {
    return;
  }
  MarkDirty();
  host_.SchedulePushRoutingTable();
}

void PhiUrlRouter::ReplaceRules(const std::vector<model::UrlRule>& rules) {
  if(CoreRouted())return;
  if (!ReplaceUrlRulesIn(&model_, rules)) {
    return;  // Canonically what is stored already: nothing to write or push.
  }
  MarkDirty();
  host_.SchedulePushRoutingTable();
}

bool PhiUrlRouter::SetRulePatternById(const std::string& rule_id,
                                     const std::string& host,
                                     const std::string& path_prefix) {
  if(CoreRouted())return false;
  size_t index = 0;
  if (!ResolveRuleIndex(rule_id, &index)) {
    return false;
  }
  SetRulePattern(static_cast<int>(index), host, path_prefix);
  return true;
}

bool PhiUrlRouter::SetRuleTargetById(const std::string& rule_id,
                                     const std::string& space_id,
                                     bool ask) {
  if(CoreRouted())return false;
  size_t index = 0;
  if (!ResolveRuleIndex(rule_id, &index)) {
    return false;
  }
  SetRuleTarget(static_cast<int>(index), space_id, ask);
  return true;
}

bool PhiUrlRouter::RemoveRuleById(const std::string& rule_id) {
  if(CoreRouted())return false;
  size_t index = 0;
  if (!ResolveRuleIndex(rule_id, &index)) {
    return false;
  }
  RemoveRule(static_cast<int>(index));
  return true;
}

void PhiUrlRouter::DropRulesForSpace(const std::string& space_id) {
  if(CoreRouted())return;
  // The generation moves either way (the Space list's write is the same
  // file); the manager's own save carries the rules, so no push of its own
  // is needed beyond the one every Spaces flush makes — but one is cheap
  // and keeps the table honest should the flush be far off.
  DropUrlRulesForSpace(&model_, space_id);
  MarkDirty();
  host_.SchedulePushRoutingTable();
}

// --- Routing decisions ----------------------------------------------------------

void PhiUrlRouter::OnOpenLinkInSpace(int64_t source_window_id,
                                     const char* space_id_c,
                                     const char* url_c) {
  const std::string space_id = space_id_c ? space_id_c : "";
  const std::string url = url_c ? url_c : "";
  if (space_id.empty() || url.empty()) {
    return;
  }
  RouteUrlToSpace(space_id, url, BrowserId{source_window_id});
}

void PhiUrlRouter::OnRouteURLToSpace(const char* space_id_c,
                                     const char* url_c,
                                     int64_t source_window_id) {
  const std::string space_id = space_id_c ? space_id_c : "";
  const std::string url = url_c ? url_c : "";
  if (space_id.empty() || url.empty()) {
    return;
  }
  RouteUrlToSpace(space_id, url, BrowserId{source_window_id});
}

void PhiUrlRouter::OnAskSpaceForURL(const char* url_c,
                                    const char* default_space_id_c,
                                    int64_t source_window_id,
                                    bool source_is_new_tab) {
  PendingAsk ask;
  ask.url = url_c ? url_c : "";
  ask.default_space_id = default_space_id_c ? default_space_id_c : "";
  ask.source_window_id = source_window_id;
  ask.source_is_new_tab = source_is_new_tab;
  if (ask.url.empty() || ReadModel().spaces.empty()) {
    return;
  }
  // Deferred (see the header): the throttle callback this arrives in is no
  // place for a modal loop. The navigation is already cancelled, so the
  // chooser loses nothing by running a turn later.
  pending_asks_.push_back(std::move(ask));
  host_.PostAskSpace();
}

void PhiUrlRouter::RunPendingAsk() {
  if (pending_asks_.empty()) {
    return;
  }
  const PendingAsk ask = std::move(pending_asks_.front());
  pending_asks_.pop_front();
  if (ReadModel().spaces.empty()) {
    return;
  }
  // The source slot's shell owns the (modal) chooser; its active Space is
  // the "keep here" target.
  const BrowserId source{ask.source_window_id};
  PhiShellWindow* controller = registry_.ControllerForBrowser(source);
  const std::string current_space_id =
      controller ? controller->active_space() : std::string();
  const bool current_is_incognito = controller && controller->is_incognito();

  // The Mac chooser's order (PhiChromiumCoordinator.askSpace): the current
  // Space first, then the rest in strip order, then ONE generic Incognito
  // choice — leading instead when the navigation started off-the-record —
  // and Kiosk last, in a section of its own: an action, not a Space.
  std::vector<std::string> ids;
  std::vector<PhiChoiceRow> rows;
  auto add = [&](const std::string& id, std::wstring label,
                 bool starts_section, bool current) {
    ids.push_back(id);
    rows.push_back({std::move(label), starts_section, current});
  };
  for (const model::Space& space : ReadModel().spaces) {
    if (space.id == current_space_id) {
      add(space.id, base::UTF8ToWide(space.name), false, true);
    }
  }
  if (current_is_incognito) {
    add(kPhiIncognitoRuleTargetId,
        PhiStr("spaces.builtIn.incognito.routingTargetName"), false, true);
  }
  for (const model::Space& space : ReadModel().spaces) {
    if (space.id != current_space_id) {
      add(space.id, base::UTF8ToWide(space.name), false, false);
    }
  }
  if (!current_is_incognito) {
    add(kPhiIncognitoRuleTargetId,
        PhiStr("spaces.builtIn.incognito.routingTargetName"), false, false);
  }
  add(kPhiKioskRuleTargetId, PhiStr("sidebar.urlRulesEditor.target.kioskOption"),
      true, false);
  int default_index = 0;
  for (size_t i = 0; i < ids.size(); ++i) {
    if (ids[i] == ask.default_space_id) {
      default_index = static_cast<int>(i);
      break;
    }
  }
  const int chosen = PhiPromptChooseRows(
      controller ? controller->shell_hwnd() : nullptr,
      PhiStr("app.openInSpace"), base::UTF8ToWide(ask.url).c_str(), rows,
      default_index);
  const std::string chosen_id =
      chosen >= 0 && chosen < static_cast<int>(ids.size())
          ? ids[static_cast<size_t>(chosen)]
          : std::string();
  const bool keep_here =
      chosen_id.empty() || chosen_id == current_space_id ||
      (current_is_incognito && UrlRuleTargetIsIncognito(chosen_id));
  if (keep_here) {
    // Keep it here. The cancelled navigation was replacing the active tab
    // when it started from a fresh new tab — re-issue it in place there;
    // otherwise open a fresh foreground tab (the Mac split). Both bypass
    // routing so the same rule cannot re-prompt.
    if (ask.source_is_new_tab) {
      framework_.NavigateActiveTabBypassingSpaceRouting(ask.source_window_id,
                                                        ask.url.c_str());
    } else {
      framework_.OpenTabBypassingSpaceRouting(ask.source_window_id,
                                              ask.url.c_str());
    }
    if (controller) {
      controller->ScheduleRefresh();
    }
    return;
  }
  // Leaving the source: a new tab stranded by the cancelled navigation goes
  // back to a clean new-tab page (the Mac's refreshActiveNewTab) before the
  // destination takes over.
  if (ask.source_is_new_tab && controller) {
    controller->ResetNativeNtp();
  }
  RouteUrlToSpace(chosen_id, ask.url, source);
}

void PhiUrlRouter::RouteUrlToSpace(const std::string& space_id,
                                   const std::string& url,
                                   BrowserId source_window,
                                   BrowserId moving_kiosk) {
  if (UrlRuleTargetIsKiosk(space_id)) {
    // An ephemeral Kiosk in the source's profile; the framework announces
    // it as WindowKind::kKiosk and the coordinator hosts it. A refusal
    // (source gone, bad URL) keeps the URL in the source window rather
    // than dropping it — the Mac's spawn-failure fallback.
    if (!framework_.OpenUrlInKiosk(source_window.value, url.c_str())) {
      framework_.OpenTabBypassingSpaceRouting(source_window.value,
                                              url.c_str());
    }
    return;
  }
  if (UrlRuleTargetIsIncognito(space_id)) {
    // The Mac's generic Incognito target resolves to a LIVE Incognito
    // Space, created on demand (docs/incognito-space-port.md D8) — then it
    // is routed like any Space below.
    const std::string incognito_space = host_.ResolveIncognitoRouteSpace();
    if (incognito_space.empty()) {
      framework_.OpenTabBypassingSpaceRouting(source_window.value,
                                              url.c_str());
      return;
    }
    RouteUrlToSpace(incognito_space, url, source_window, moving_kiosk);
    return;
  }
  // A slot that already holds the Space: switch to it there and open the
  // link (the Mac activates the Space's window and opens the tab). The open
  // bypasses URL routing — the URL may be the very navigation a rule just
  // re-homed, and re-matching it would loop. User shells only: an incognito
  // window and a hidden agent shell nominally hold the DEFAULT Space (their
  // first browser is adopted under it) but are never its window.
  //
  // The link stays in the window it came from (the Mac's routeAskedURL, which
  // activates the Space in the SOURCE window's slot): only the source's own
  // slot counts here, and when it does not hold the Space yet the cold path
  // below brings the Space up in it, even if another window already shows
  // that Space. An incognito window or an agent shell holds no Spaces, so as
  // a source it takes whichever user window holds one.
  PhiShellWindow* source_shell = registry_.ControllerForBrowser(source_window);
  const bool source_keeps_link = source_shell && !source_shell->is_agent() &&
                                 !source_shell->is_incognito();
  for (PhiShellWindow* controller : registry_.UserControllers()) {
    if (!controller->HasSpace(space_id) ||
        (source_keeps_link && controller != source_shell)) {
      continue;
    }
    controller->ShowSpace(space_id);
    const BrowserId target = controller->active_browser_id();
    framework_.OpenTabBypassingSpaceRouting(target.value, url.c_str());
    // The routed page — a link a URL rule re-homed, one from another app,
    // or a Kiosk page moved into the Space — takes the destination's new-tab
    // placement ("Open new tabs at top"), the Mac's scheduleSpaceTabMove
    // (f0a2b3d0) and claimNextCreatedTabForNewTabPosition (PHI-2305). The
    // open just made it the browser's active tab.
    controller->PlaceKioskArrival(target);
    if (controller->shell_hwnd()) {
      ::SetForegroundWindow(controller->shell_hwnd());
    }
    controller->ScheduleRefresh();
    host_.SchedulePushSpaceMenu();  // The visible-Space routing map changed.
    if (moving_kiosk.valid()) {
      framework_.CloseBrowserWindow(moving_kiosk.value);
    }
    return;
  }
  // Cold Space: ask for its browser in its profile; the link opens once the
  // browser attaches (the spaces.switch machinery), so a request already in
  // flight for this slot and Space just gains the url.
  // An Incognito Space is no stored Space: its browser is the shared
  // off-the-record session's, whose parent the framework picks.
  std::string profile_id = "Default";
  if (!model::IsIncognitoSpaceId(space_id)) {
    const model::Space* space = FindSpaceIn(ReadModel().spaces, space_id);
    if (!space) {
      return;
    }
    profile_id = space->profile_id;
  }
  SlotId slot =
      registry_.SlotFor(source_window).value_or(registry_.FirstUserSlot());
  // An incognito window or an agent shell holds no Spaces: the first user
  // window takes the Space instead.
  if (PhiShellWindow* source = registry_.Get(slot);
      source && (source->is_incognito() || source->is_agent())) {
    slot = registry_.FirstUserSlot();
  }
  // No user window left (the last shell closed while a Kiosk or an agent
  // window keeps the process up): the invalid slot asks for a shell of its own.
  if (PendingCreation* in_flight = registry_.FindPendingSpace(slot, space_id)) {
    in_flight->open_urls.push_back(url);
    if (moving_kiosk.valid()) {
      in_flight->closing_kiosks.push_back(moving_kiosk);
    }
    return;
  }
  PendingCreation pending;
  pending.slot = slot;
  pending.space_id = space_id;
  pending.open_urls.push_back(url);
  if (moving_kiosk.valid()) {
    pending.closing_kiosks.push_back(moving_kiosk);
  }
  host_.RequestSpaceBrowser(profile_id, std::move(pending));
}

// --- The framework's copy -------------------------------------------------------

void PhiUrlRouter::PushRoutingTableNow() {
  base::DictValue root;
  base::ListValue rules;
  int sort_order = 0;
  for (const model::UrlRule& rule : this->rules()) {
    if (CoreRouted() && !UrlRuleTargetIsAction(rule.space_id) &&
        !FindSpaceIn(ReadModel().spaces,rule.space_id))continue;
    if (!UrlRuleIsLive(rule)) {
      continue;
    }
    // App rules ("app:<bundle id>") match a sending Mac app, never a URL:
    // the framework's matcher compares GURL hosts, so one would be inert
    // anyway, but it has no business in the routing table.
    if (store::IsSourceAppRuleHost(rule.host)) {
      continue;
    }
    base::DictValue d;
    d.Set("spaceId", rule.space_id);
    d.Set("host", store::RuleHostForRouting(rule.host));
    if (!rule.path_prefix.empty()) {
      d.Set("pathPrefix", rule.path_prefix);
    }
    d.Set("ask", rule.ask);
    d.Set("sortOrder", sort_order++);
    rules.Append(std::move(d));
  }
  root.Set("rules", std::move(rules));
  // The fork opens a routed URL straight into any browser listed here,
  // whichever window it is in. No Space is listed, so a match for another
  // Space always comes back through OnRouteURLToSpace, which keeps the link
  // in the window it came from (RouteUrlToSpace); the fork knows a browser is
  // already in the target Space from SetWindowSpace. Only the generic
  // Incognito target is listed, because no browser carries that id as its
  // Space: an Incognito Space on screen stands in for it (the first one
  // wins, the Mac's strip-order alias).
  base::DictValue map;
  for (PhiShellWindow* controller : registry_.Controllers()) {
    if (controller->is_agent()) {
      continue;
    }
    // An incognito WINDOW is no routing target any more: the generic
    // Incognito target means an Incognito Space (D8).
    if (controller->is_incognito()) {
      continue;
    }
    const std::string& space_id = controller->active_space();
    const BrowserId browser_id = controller->active_browser_id();
    if (!model::IsIncognitoSpaceId(space_id) || !browser_id.valid() ||
        map.Find(kPhiIncognitoRuleTargetId)) {
      continue;
    }
    map.Set(kPhiIncognitoRuleTargetId, static_cast<double>(browser_id.value));
  }
  root.Set("spaceWindows", std::move(map));
  std::string json;
  base::JSONWriter::Write(root, &json);
  framework_.SetSpaceRoutingTable(json.c_str());
}

void PhiUrlRouter::MarkDirty() {
  if(CoreRouted())return;
  if (dirty_) {
    dirty_();
  }
}

}  // namespace phi_client
