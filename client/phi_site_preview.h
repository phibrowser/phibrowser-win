// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_SITE_PREVIEW_H_
#define PHIBROWSER_WIN_CLIENT_PHI_SITE_PREVIEW_H_

#include <stdint.h>

#include <optional>
#include <string>
#include <vector>

namespace phi_client {

// Wire types of the Site Preview protocol: the Mac's SitePreviewModels.swift,
// itself the mirror of Mirage's src/site-preview/protocol.ts (phi-ai
// ai-extension/mirage/docs/site-preview.md). Hovering a pinned tab or
// bookmark for Gmail, Notion, Linear or Google Calendar shows that site's
// latest items; Mirage fetches them with the profile's own web session, Phi
// decides when to ask and draws the card (phi_site_preview_card.h).

enum class PhiSitePreviewService { kGmail, kNotion, kLinear, kGoogleCalendar };
inline constexpr PhiSitePreviewService kPhiSitePreviewServices[] = {
    PhiSitePreviewService::kGmail, PhiSitePreviewService::kNotion,
    PhiSitePreviewService::kLinear, PhiSitePreviewService::kGoogleCalendar};

// The wire name ("gmail", "notion", "linear", "googleCalendar").
const char* PhiSitePreviewServiceName(PhiSitePreviewService service);
std::optional<PhiSitePreviewService> PhiSitePreviewServiceFromName(
    const std::string& name);

// The Content aware tab preview switches (Settings ▸ Advanced): a master
// switch, one per site, and the pinned-tab dot. All default to on.
struct PhiSitePreviewSettings {
  bool enabled = true;
  bool gmail = true;
  bool notion = true;
  bool linear = true;
  bool google_calendar = true;
  bool shows_dot = true;

  bool SiteOn(PhiSitePreviewService service) const;
  // Sites whose data is queried at all: watched, polled, shown on hover.
  bool Fetches(PhiSitePreviewService service) const {
    return enabled && SiteOn(service);
  }
  bool FetchesAny() const;
  bool AllSitesOff() const;
  bool operator==(const PhiSitePreviewSettings&) const = default;
};

struct PhiSitePreviewUrlRule {
  std::string host;
  std::string path_prefix;  // Empty: any path.
};

struct PhiSitePreviewCapability {
  // Unset for a service this build has no UI for (ignored).
  std::optional<PhiSitePreviewService> service;
  std::vector<PhiSitePreviewUrlRule> match;
  std::vector<std::string> sections;
};

struct PhiSitePreviewCapabilities {
  std::string version;
  std::vector<PhiSitePreviewCapability> services;
  // The service that previews `url`: its host equals a rule's and its path
  // starts with the rule's prefix. Null when none does.
  const PhiSitePreviewCapability* For(const std::string& url) const;
};

// A preview's or a section's status.
struct PhiSitePreviewStatus {
  enum class State { kOk, kSignedOut, kError };
  State state = State::kOk;
  std::string sign_in_url;  // kSignedOut only.
  bool ok() const { return state == State::kOk; }
};

// An icon or avatar. Images are decoration: one that cannot be read is
// dropped rather than failing the preview.
struct PhiSitePreviewImage {
  enum class Kind { kNone, kEmoji, kUrl, kData };
  Kind kind = Kind::kNone;
  std::string value;  // The emoji, the URL, or the decoded bytes.
};

struct PhiSitePreviewAccount {
  std::string key;
  std::string email;
  std::string display_name;
  bool matches_url = false;
};

struct PhiGmailMessage {
  std::string id;
  std::string subject;
  std::string snippet;
  std::string from_name;
  std::string from_email;
  std::string received_at;  // ISO 8601.
  std::string url;          // Empty when the feed entry had none.
};

struct PhiGmailAccountSection {
  PhiSitePreviewStatus status;
  PhiSitePreviewAccount account;
  std::string inbox_url;
  std::string compose_url;
  int unread_count = 0;
  std::vector<PhiGmailMessage> messages;
};

struct PhiNotionPage {
  enum class Kind { kPage, kDatabase, kOther };
  std::string id;
  std::string title;  // Empty: "Untitled".
  PhiSitePreviewImage icon;
  Kind kind = Kind::kPage;
  std::string visited_at;
  std::string url;
};

struct PhiNotionWorkspaceSection {
  PhiSitePreviewStatus status;
  PhiSitePreviewAccount account;
  std::string workspace_id;
  std::string workspace_name;
  std::string workspace_url;
  std::string new_page_url;
  std::vector<PhiNotionPage> pages;
};

struct PhiLinearIssue {
  // Linear adds state types over time: one this build does not know draws
  // as a plain open state.
  enum class StateType {
    kTriage,
    kBacklog,
    kUnstarted,
    kStarted,
    kCompleted,
    kCanceled,
    kUnknown
  };
  std::string id;
  std::string identifier;  // "PHI-2305".
  std::string title;
  std::string url;
  std::string state_name;
  StateType state_type = StateType::kUnknown;
  std::string state_color;  // "#rrggbb".
  std::string updated_at;
};

struct PhiLinearIssueList {
  bool present = false;  // The section was asked for and answered.
  std::vector<PhiLinearIssue> issues;
  std::string url;
};

struct PhiLinearWorkspaceSection {
  PhiSitePreviewStatus status;
  PhiSitePreviewAccount account;
  std::string organization_id;
  std::string organization_name;
  std::string url_key;
  PhiLinearIssueList assigned;
  PhiLinearIssueList created;
};

struct PhiCalendarEvent {
  std::string id;
  std::string title;  // Empty: "(No title)".
  std::string start;  // ISO 8601.
  std::string end;
  std::string color;  // "#rrggbb", or empty for the accent.
  std::string url;
};

struct PhiCalendarAccountSection {
  PhiSitePreviewStatus status;
  PhiSitePreviewAccount account;
  std::string calendar_url;
  std::string new_event_url;
  std::vector<PhiCalendarEvent> events;
};

// One query result's `preview`. Exactly one of the section lists is used,
// by `service`.
struct PhiSitePreview {
  PhiSitePreviewService service = PhiSitePreviewService::kGmail;
  PhiSitePreviewStatus status;
  std::vector<PhiGmailAccountSection> gmail;
  std::vector<PhiNotionWorkspaceSection> notion;
  std::vector<PhiLinearWorkspaceSection> linear;
  std::vector<PhiCalendarAccountSection> calendar;
};

struct PhiSitePreviewDescribeResult {
  std::string request_id;
  PhiSitePreviewCapabilities capabilities;
};

struct PhiSitePreviewQueryResult {
  std::string request_id;
  std::string capabilities_version;
  std::optional<PhiSitePreview> preview;
  std::string error;
};

// Parsers for the two replies. False when the JSON is not a reply at all;
// a preview that cannot be read leaves `preview` empty (the query failed).
bool PhiParseSitePreviewDescribe(const std::string& json,
                                 PhiSitePreviewDescribeResult* out);
bool PhiParseSitePreviewQuery(const std::string& json,
                              PhiSitePreviewQueryResult* out);
// `preview`'s JSON object alone (the dev-hooks test seam feeds one).
std::optional<PhiSitePreview> PhiParseSitePreviewJson(const std::string& json);

// The protocol's ISO 8601 timestamps, with or without fractions, with "Z"
// or an offset, as Unix milliseconds. Unset when it does not parse.
std::optional<int64_t> PhiParseIso8601Ms(const std::string& text);
int64_t PhiSitePreviewNowMs();

// What a sidebar bookmark's subtitle and a pinned tab's dot report about its
// site (the Mac's SitePreviewActivity): unread mail received in the last
// hour (or older unread mail), Linear issues updated in it, or Calendar
// events starting in the next one. kNone when there is nothing to report.
struct PhiSitePreviewActivity {
  enum class Kind {
    kNone,
    kRecentUnreadMail,
    kOlderUnreadMail,
    kRecentlyUpdatedIssues,
    kUpcomingEvents
  };
  Kind kind = Kind::kNone;
  int count = 0;
  // The pinned tab's dot: recent mail or an event in the next hour.
  bool ShowsDot() const {
    return kind == Kind::kRecentUnreadMail || kind == Kind::kUpcomingEvents;
  }
};
PhiSitePreviewActivity PhiSitePreviewActivityOf(const PhiSitePreview* preview,
                                                int64_t now_ms);
// The bookmark subtitle for `activity`; empty for kNone.
std::wstring PhiSitePreviewActivityText(const PhiSitePreviewActivity& activity);

// Google Calendar's day window (the Mac's SitePreviewCalendarLayout): six
// hours of today from the current hour (the last six of the day late in the
// evening), with today's events in it laid out in columns.
struct PhiCalendarLayout {
  struct Block {
    size_t event = 0;  // Into the section's events.
    int64_t start_ms = 0;
    int64_t end_ms = 0;
    int column = 0;
  };
  int64_t window_start_ms = 0;
  int hours = 6;
  std::vector<Block> blocks;
  int columns = 1;
  int64_t window_end_ms() const {
    return window_start_ms + static_cast<int64_t>(hours) * 3600000;
  }
};
PhiCalendarLayout PhiLayoutCalendar(const std::vector<PhiCalendarEvent>& events,
                                    int64_t now_ms,
                                    int hours = 6);

}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_SITE_PREVIEW_H_
