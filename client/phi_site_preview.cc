// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_site_preview.h"

#include <windows.h>

#include <algorithm>
#include <set>
#include <utility>

#include "base/base64.h"
#include "base/json/json_reader.h"
#include "base/values.h"
#include "client/phi_i18n.h"

namespace phi_client {

namespace {

std::string Str(const base::DictValue& dict, const char* key) {
  const std::string* value = dict.FindString(key);
  return value ? *value : std::string();
}

std::string Lower(std::string text) {
  for (char& c : text) {
    if (c >= 'A' && c <= 'Z') {
      c = static_cast<char>(c - 'A' + 'a');
    }
  }
  return text;
}

// The URL's lower-cased host and its path ("/" when it has none).
bool SplitUrl(const std::string& url, std::string* host, std::string* path) {
  const size_t scheme = url.find("://");
  if (scheme == std::string::npos) {
    return false;
  }
  const size_t start = scheme + 3;
  const size_t end = url.find_first_of("/?#", start);
  std::string authority = url.substr(
      start, end == std::string::npos ? std::string::npos : end - start);
  if (const size_t at = authority.rfind('@'); at != std::string::npos) {
    authority = authority.substr(at + 1);
  }
  if (const size_t colon = authority.find(':'); colon != std::string::npos) {
    authority = authority.substr(0, colon);
  }
  *host = Lower(authority);
  if (end == std::string::npos || url[end] != '/') {
    *path = "/";
  } else {
    const size_t path_end = url.find_first_of("?#", end);
    *path = url.substr(end, path_end == std::string::npos ? std::string::npos
                                                          : path_end - end);
  }
  return !host->empty();
}

PhiSitePreviewStatus ParseStatus(const base::DictValue* dict) {
  PhiSitePreviewStatus status;
  if (!dict) {
    status.state = PhiSitePreviewStatus::State::kError;
    return status;
  }
  const std::string state = Str(*dict, "state");
  if (state == "ok") {
    status.state = PhiSitePreviewStatus::State::kOk;
  } else if (state == "signedOut" && dict->FindString("signInUrl")) {
    status.state = PhiSitePreviewStatus::State::kSignedOut;
    status.sign_in_url = Str(*dict, "signInUrl");
  } else {
    status.state = PhiSitePreviewStatus::State::kError;
  }
  return status;
}

PhiSitePreviewImage ParseImage(const base::DictValue* dict) {
  PhiSitePreviewImage image;
  if (!dict) {
    return image;
  }
  const std::string kind = Str(*dict, "kind");
  if (kind == "emoji" && dict->FindString("value")) {
    image.kind = PhiSitePreviewImage::Kind::kEmoji;
    image.value = Str(*dict, "value");
  } else if (kind == "url" && dict->FindString("url")) {
    image.kind = PhiSitePreviewImage::Kind::kUrl;
    image.value = Str(*dict, "url");
  } else if (kind == "data") {
    const std::string data_url = Str(*dict, "dataUrl");
    const size_t comma = data_url.find(',');
    std::string bytes;
    if (comma != std::string::npos &&
        base::Base64Decode(std::string_view(data_url).substr(comma + 1),
                           &bytes)) {
      image.kind = PhiSitePreviewImage::Kind::kData;
      image.value = std::move(bytes);
    }
  }
  return image;
}

PhiSitePreviewAccount ParseAccount(const base::DictValue* dict) {
  PhiSitePreviewAccount account;
  if (!dict) {
    return account;
  }
  account.key = Str(*dict, "key");
  account.email = Str(*dict, "email");
  account.display_name = Str(*dict, "displayName");
  account.matches_url = dict->FindBool("matchesUrl").value_or(false);
  return account;
}

PhiLinearIssue::StateType StateTypeOf(const std::string& type) {
  using T = PhiLinearIssue::StateType;
  if (type == "triage") return T::kTriage;
  if (type == "backlog") return T::kBacklog;
  if (type == "unstarted") return T::kUnstarted;
  if (type == "started") return T::kStarted;
  if (type == "completed") return T::kCompleted;
  if (type == "canceled") return T::kCanceled;
  return T::kUnknown;
}

PhiLinearIssueList ParseIssueList(const base::DictValue* dict) {
  PhiLinearIssueList list;
  if (!dict) {
    return list;
  }
  list.present = true;
  list.url = Str(*dict, "url");
  if (const base::ListValue* issues = dict->FindList("issues")) {
    for (const base::Value& value : *issues) {
      const base::DictValue* issue = value.GetIfDict();
      if (!issue) {
        continue;
      }
      PhiLinearIssue out;
      out.id = Str(*issue, "id");
      out.identifier = Str(*issue, "identifier");
      out.title = Str(*issue, "title");
      out.url = Str(*issue, "url");
      out.updated_at = Str(*issue, "updatedAt");
      // A state that cannot be read draws as a plain open state rather
      // than failing the list (the Mac's 1a03c27c).
      if (const base::DictValue* state = issue->FindDict("state")) {
        out.state_name = Str(*state, "name");
        out.state_type = StateTypeOf(Str(*state, "type"));
        out.state_color = Str(*state, "color");
      }
      list.issues.push_back(std::move(out));
    }
  }
  return list;
}

template <typename Fn>
void EachDict(const base::DictValue& dict, const char* key, Fn fn) {
  const base::ListValue* list = dict.FindList(key);
  if (!list) {
    return;
  }
  for (const base::Value& value : *list) {
    if (const base::DictValue* item = value.GetIfDict()) {
      fn(*item);
    }
  }
}

std::optional<PhiSitePreview> ParsePreview(const base::DictValue& dict) {
  const std::optional<PhiSitePreviewService> service =
      PhiSitePreviewServiceFromName(Str(dict, "service"));
  if (!service) {
    return std::nullopt;
  }
  PhiSitePreview preview;
  preview.service = *service;
  preview.status = ParseStatus(dict.FindDict("status"));
  switch (*service) {
    case PhiSitePreviewService::kGmail:
      EachDict(dict, "accounts", [&](const base::DictValue& section) {
        PhiGmailAccountSection out;
        out.status = ParseStatus(section.FindDict("status"));
        out.account = ParseAccount(section.FindDict("account"));
        out.inbox_url = Str(section, "inboxUrl");
        out.compose_url = Str(section, "composeUrl");
        out.unread_count = section.FindInt("unreadCount").value_or(0);
        EachDict(section, "messages", [&](const base::DictValue& message) {
          PhiGmailMessage m;
          m.id = Str(message, "id");
          m.subject = Str(message, "subject");
          m.snippet = Str(message, "snippet");
          if (const base::DictValue* from = message.FindDict("from")) {
            m.from_name = Str(*from, "name");
            m.from_email = Str(*from, "email");
          }
          m.received_at = Str(message, "receivedAt");
          m.url = Str(message, "url");
          out.messages.push_back(std::move(m));
        });
        preview.gmail.push_back(std::move(out));
      });
      break;
    case PhiSitePreviewService::kNotion:
      EachDict(dict, "workspaces", [&](const base::DictValue& section) {
        PhiNotionWorkspaceSection out;
        out.status = ParseStatus(section.FindDict("status"));
        out.account = ParseAccount(section.FindDict("account"));
        if (const base::DictValue* workspace = section.FindDict("workspace")) {
          out.workspace_id = Str(*workspace, "id");
          out.workspace_name = Str(*workspace, "name");
          out.workspace_url = Str(*workspace, "url");
        }
        out.new_page_url = Str(section, "newPageUrl");
        EachDict(section, "pages", [&](const base::DictValue& page) {
          PhiNotionPage p;
          p.id = Str(page, "id");
          p.title = Str(page, "title");
          p.icon = ParseImage(page.FindDict("icon"));
          const std::string kind = Str(page, "kind");
          p.kind = kind == "database" ? PhiNotionPage::Kind::kDatabase
                   : kind == "page"   ? PhiNotionPage::Kind::kPage
                                      : PhiNotionPage::Kind::kOther;
          p.visited_at = Str(page, "visitedAt");
          p.url = Str(page, "url");
          out.pages.push_back(std::move(p));
        });
        preview.notion.push_back(std::move(out));
      });
      break;
    case PhiSitePreviewService::kLinear:
      EachDict(dict, "workspaces", [&](const base::DictValue& section) {
        PhiLinearWorkspaceSection out;
        out.status = ParseStatus(section.FindDict("status"));
        out.account = ParseAccount(section.FindDict("account"));
        if (const base::DictValue* org = section.FindDict("organization")) {
          out.organization_id = Str(*org, "id");
          out.organization_name = Str(*org, "name");
          out.url_key = Str(*org, "urlKey");
        }
        out.assigned = ParseIssueList(section.FindDict("assigned"));
        out.created = ParseIssueList(section.FindDict("created"));
        preview.linear.push_back(std::move(out));
      });
      break;
    case PhiSitePreviewService::kGoogleCalendar:
      EachDict(dict, "accounts", [&](const base::DictValue& section) {
        PhiCalendarAccountSection out;
        out.status = ParseStatus(section.FindDict("status"));
        out.account = ParseAccount(section.FindDict("account"));
        out.calendar_url = Str(section, "calendarUrl");
        out.new_event_url = Str(section, "newEventUrl");
        EachDict(section, "events", [&](const base::DictValue& event) {
          PhiCalendarEvent e;
          e.id = Str(event, "id");
          e.title = Str(event, "title");
          e.start = Str(event, "start");
          e.end = Str(event, "end");
          e.color = Str(event, "color");
          e.url = Str(event, "url");
          out.events.push_back(std::move(e));
        });
        preview.calendar.push_back(std::move(out));
      });
      break;
  }
  return preview;
}

int64_t DaysFromCivil(int y, unsigned m, unsigned d) {
  y -= m <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return static_cast<int64_t>(era) * 146097 + static_cast<int64_t>(doe) -
         719468;
}

constexpr ULONGLONG kEpochTicks = 116444736000000000ULL;

FILETIME MsToFileTime(int64_t ms) {
  const ULONGLONG ticks =
      static_cast<ULONGLONG>(std::max<int64_t>(ms, 0)) * 10000ULL + kEpochTicks;
  return {static_cast<DWORD>(ticks & 0xFFFFFFFF),
          static_cast<DWORD>(ticks >> 32)};
}

int64_t FileTimeToMs(const FILETIME& ft) {
  const ULONGLONG ticks =
      (static_cast<ULONGLONG>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
  return static_cast<int64_t>((ticks - kEpochTicks) / 10000ULL);
}

// `ms` as local wall-clock time.
bool LocalTimeOf(int64_t ms, SYSTEMTIME* local) {
  const FILETIME utc = MsToFileTime(ms);
  SYSTEMTIME st = {};
  return ::FileTimeToSystemTime(&utc, &st) &&
         ::SystemTimeToTzSpecificLocalTime(nullptr, &st, local);
}

// Local wall-clock time back to Unix ms (daylight saving included).
int64_t LocalToMs(const SYSTEMTIME& local) {
  SYSTEMTIME utc = {};
  FILETIME ft = {};
  if (!::TzSpecificLocalTimeToSystemTime(nullptr, &local, &utc) ||
      !::SystemTimeToFileTime(&utc, &ft)) {
    return 0;
  }
  return FileTimeToMs(ft);
}

}  // namespace

const char* PhiSitePreviewServiceName(PhiSitePreviewService service) {
  switch (service) {
    case PhiSitePreviewService::kGmail:
      return "gmail";
    case PhiSitePreviewService::kNotion:
      return "notion";
    case PhiSitePreviewService::kLinear:
      return "linear";
    case PhiSitePreviewService::kGoogleCalendar:
      return "googleCalendar";
  }
  return "";
}

std::optional<PhiSitePreviewService> PhiSitePreviewServiceFromName(
    const std::string& name) {
  for (PhiSitePreviewService service : kPhiSitePreviewServices) {
    if (name == PhiSitePreviewServiceName(service)) {
      return service;
    }
  }
  return std::nullopt;
}

bool PhiSitePreviewSettings::SiteOn(PhiSitePreviewService service) const {
  switch (service) {
    case PhiSitePreviewService::kGmail:
      return gmail;
    case PhiSitePreviewService::kNotion:
      return notion;
    case PhiSitePreviewService::kLinear:
      return linear;
    case PhiSitePreviewService::kGoogleCalendar:
      return google_calendar;
  }
  return false;
}

bool PhiSitePreviewSettings::FetchesAny() const {
  return enabled && !AllSitesOff();
}

bool PhiSitePreviewSettings::AllSitesOff() const {
  return !gmail && !notion && !linear && !google_calendar;
}

const PhiSitePreviewCapability* PhiSitePreviewCapabilities::For(
    const std::string& url) const {
  std::string host, path;
  if (!SplitUrl(url, &host, &path)) {
    return nullptr;
  }
  for (const PhiSitePreviewCapability& capability : services) {
    if (!capability.service) {
      continue;
    }
    for (const PhiSitePreviewUrlRule& rule : capability.match) {
      if (host == rule.host &&
          (rule.path_prefix.empty() ||
           path.compare(0, rule.path_prefix.size(), rule.path_prefix) == 0)) {
        return &capability;
      }
    }
  }
  return nullptr;
}

bool PhiParseSitePreviewDescribe(const std::string& json,
                                 PhiSitePreviewDescribeResult* out) {
  const std::optional<base::DictValue> dict =
      base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  if (!dict || !dict->FindString("requestId") ||
      !dict->FindString("capabilitiesVersion") || !dict->FindList("services")) {
    return false;
  }
  out->request_id = Str(*dict, "requestId");
  out->capabilities.version = Str(*dict, "capabilitiesVersion");
  out->capabilities.services.clear();
  EachDict(*dict, "services", [&](const base::DictValue& item) {
    PhiSitePreviewCapability capability;
    capability.service = PhiSitePreviewServiceFromName(Str(item, "service"));
    EachDict(item, "match", [&](const base::DictValue& rule) {
      PhiSitePreviewUrlRule out_rule;
      out_rule.host = Lower(Str(rule, "host"));
      out_rule.path_prefix = Str(rule, "pathPrefix");
      if (!out_rule.host.empty()) {
        capability.match.push_back(std::move(out_rule));
      }
    });
    if (const base::ListValue* sections = item.FindList("sections")) {
      for (const base::Value& section : *sections) {
        if (const std::string* name = section.GetIfString()) {
          capability.sections.push_back(*name);
        }
      }
    }
    out->capabilities.services.push_back(std::move(capability));
  });
  return true;
}

bool PhiParseSitePreviewQuery(const std::string& json,
                              PhiSitePreviewQueryResult* out) {
  const std::optional<base::DictValue> dict =
      base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  if (!dict || !dict->FindString("requestId")) {
    return false;
  }
  out->request_id = Str(*dict, "requestId");
  out->capabilities_version = Str(*dict, "capabilitiesVersion");
  out->error = Str(*dict, "error");
  out->preview.reset();
  if (const base::DictValue* preview = dict->FindDict("preview")) {
    out->preview = ParsePreview(*preview);
  }
  return true;
}

std::optional<PhiSitePreview> PhiParseSitePreviewJson(const std::string& json) {
  const std::optional<base::DictValue> dict =
      base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  if (!dict) {
    return std::nullopt;
  }
  return ParsePreview(*dict);
}

std::optional<int64_t> PhiParseIso8601Ms(const std::string& text) {
  // YYYY-MM-DDTHH:MM:SS[.fff][Z|±HH:MM]
  int y = 0, mo = 0, d = 0, h = 0, mi = 0, s = 0;
  if (text.size() < 19 || text[4] != '-' || text[7] != '-' ||
      (text[10] != 'T' && text[10] != 't' && text[10] != ' ') ||
      text[13] != ':' || text[16] != ':') {
    return std::nullopt;
  }
  const auto num = [&](size_t at, size_t len, int* out) {
    int value = 0;
    for (size_t i = at; i < at + len; ++i) {
      if (text[i] < '0' || text[i] > '9') {
        return false;
      }
      value = value * 10 + (text[i] - '0');
    }
    *out = value;
    return true;
  };
  if (!num(0, 4, &y) || !num(5, 2, &mo) || !num(8, 2, &d) ||
      !num(11, 2, &h) || !num(14, 2, &mi) || !num(17, 2, &s) || mo < 1 ||
      mo > 12 || d < 1 || d > 31) {
    return std::nullopt;
  }
  size_t at = 19;
  int frac_ms = 0;
  if (at < text.size() && text[at] == '.') {
    ++at;
    int digits = 0;
    while (at < text.size() && text[at] >= '0' && text[at] <= '9') {
      if (digits < 3) {
        frac_ms = frac_ms * 10 + (text[at] - '0');
      }
      ++digits;
      ++at;
    }
    for (int i = digits; i < 3; ++i) {
      frac_ms *= 10;
    }
  }
  int offset_min = 0;
  if (at < text.size()) {
    if (text[at] == 'Z' || text[at] == 'z') {
      ++at;
    } else if ((text[at] == '+' || text[at] == '-') && at + 6 <= text.size() &&
               text[at + 3] == ':') {
      int oh = 0, om = 0;
      if (!num(at + 1, 2, &oh) || !num(at + 4, 2, &om)) {
        return std::nullopt;
      }
      offset_min = (oh * 60 + om) * (text[at] == '-' ? -1 : 1);
      at += 6;
    } else {
      return std::nullopt;
    }
  } else {
    return std::nullopt;  // A time with no zone is not the protocol's.
  }
  const int64_t days = DaysFromCivil(y, static_cast<unsigned>(mo),
                                     static_cast<unsigned>(d));
  const int64_t seconds = days * 86400 + h * 3600 + mi * 60 + s -
                          static_cast<int64_t>(offset_min) * 60;
  return seconds * 1000 + frac_ms;
}

int64_t PhiSitePreviewNowMs() {
  FILETIME ft = {};
  ::GetSystemTimeAsFileTime(&ft);
  return FileTimeToMs(ft);
}

PhiSitePreviewActivity PhiSitePreviewActivityOf(const PhiSitePreview* preview,
                                                int64_t now_ms) {
  PhiSitePreviewActivity activity;
  if (!preview) {
    return activity;
  }
  constexpr int64_t kWindowMs = 3600 * 1000;
  const int64_t since = now_ms - kWindowMs;
  switch (preview->service) {
    case PhiSitePreviewService::kGmail: {
      int count = 0;
      bool older = false;
      for (const PhiGmailAccountSection& section : preview->gmail) {
        if (!section.status.ok()) {
          continue;
        }
        for (const PhiGmailMessage& message : section.messages) {
          const std::optional<int64_t> at = PhiParseIso8601Ms(message.received_at);
          if (at && *at >= since) {
            ++count;
          }
        }
        older = older || section.unread_count > 0;
      }
      if (count > 0) {
        activity.kind = PhiSitePreviewActivity::Kind::kRecentUnreadMail;
        activity.count = count;
      } else if (older) {
        activity.kind = PhiSitePreviewActivity::Kind::kOlderUnreadMail;
      }
      break;
    }
    case PhiSitePreviewService::kLinear: {
      // An issue both assigned to and created by the user counts once.
      std::set<std::string> updated;
      for (const PhiLinearWorkspaceSection& section : preview->linear) {
        if (!section.status.ok()) {
          continue;
        }
        for (const PhiLinearIssueList* list :
             {&section.assigned, &section.created}) {
          for (const PhiLinearIssue& issue : list->issues) {
            const std::optional<int64_t> at = PhiParseIso8601Ms(issue.updated_at);
            if (at && *at >= since) {
              updated.insert(issue.id);
            }
          }
        }
      }
      if (!updated.empty()) {
        activity.kind = PhiSitePreviewActivity::Kind::kRecentlyUpdatedIssues;
        activity.count = static_cast<int>(updated.size());
      }
      break;
    }
    case PhiSitePreviewService::kGoogleCalendar: {
      int count = 0;
      for (const PhiCalendarAccountSection& section : preview->calendar) {
        if (!section.status.ok()) {
          continue;
        }
        for (const PhiCalendarEvent& event : section.events) {
          const std::optional<int64_t> start = PhiParseIso8601Ms(event.start);
          if (start && *start >= now_ms && *start < now_ms + kWindowMs) {
            ++count;
          }
        }
      }
      if (count > 0) {
        activity.kind = PhiSitePreviewActivity::Kind::kUpcomingEvents;
        activity.count = count;
      }
      break;
    }
    case PhiSitePreviewService::kNotion:
      break;
  }
  return activity;
}

std::wstring PhiSitePreviewActivityText(
    const PhiSitePreviewActivity& activity) {
  switch (activity.kind) {
    case PhiSitePreviewActivity::Kind::kNone:
      return std::wstring();
    case PhiSitePreviewActivity::Kind::kRecentUnreadMail:
      return PhiStrF("sidebar.bookmarkCell.siteActivity.gmail",
                     {PhiFormatNumber(static_cast<long long>(activity.count))});
    case PhiSitePreviewActivity::Kind::kOlderUnreadMail:
      return PhiStr("sidebar.bookmarkCell.siteActivity.gmailOlder");
    case PhiSitePreviewActivity::Kind::kRecentlyUpdatedIssues:
      return PhiStrN("sidebar.bookmarkCell.siteActivity.linear", activity.count);
    case PhiSitePreviewActivity::Kind::kUpcomingEvents:
      return PhiStrN("sidebar.bookmarkCell.siteActivity.calendar",
                     activity.count);
  }
  return std::wstring();
}

PhiCalendarLayout PhiLayoutCalendar(const std::vector<PhiCalendarEvent>& events,
                                    int64_t now_ms,
                                    int hours) {
  PhiCalendarLayout layout;
  layout.hours = hours;
  SYSTEMTIME local = {};
  if (!LocalTimeOf(now_ms, &local)) {
    return layout;
  }
  const int now_hour = local.wHour;
  local.wHour = local.wMinute = local.wSecond = local.wMilliseconds = 0;
  const int64_t day_start = LocalToMs(local);
  // The next local midnight: 36 h on is always tomorrow, whatever DST does.
  SYSTEMTIME tomorrow = {};
  int64_t day_end = day_start + 86400000;
  if (LocalTimeOf(day_start + 36 * 3600000LL, &tomorrow)) {
    tomorrow.wHour = tomorrow.wMinute = tomorrow.wSecond =
        tomorrow.wMilliseconds = 0;
    day_end = LocalToMs(tomorrow);
  }
  SYSTEMTIME window = local;
  window.wHour = static_cast<WORD>(std::min(now_hour, 24 - hours));
  layout.window_start_ms = LocalToMs(window);
  const int64_t window_end = layout.window_end_ms();

  struct Timed {
    size_t index;
    int64_t start;
    int64_t end;
  };
  std::vector<Timed> timed;
  for (size_t i = 0; i < events.size(); ++i) {
    const std::optional<int64_t> start = PhiParseIso8601Ms(events[i].start);
    const std::optional<int64_t> end = PhiParseIso8601Ms(events[i].end);
    if (!start || !end || *end <= *start || *start >= day_end ||
        *end <= now_ms) {
      continue;
    }
    timed.push_back({i, *start, *end});
  }
  std::stable_sort(timed.begin(), timed.end(),
                   [](const Timed& a, const Timed& b) { return a.start < b.start; });
  // Shorter events are drawn 30 minutes long so their titles fit.
  constexpr int64_t kMinimumMs = 30 * 60 * 1000;
  std::vector<int64_t> column_ends;
  for (const Timed& event : timed) {
    if (event.start >= window_end || event.end <= layout.window_start_ms) {
      continue;
    }
    const int64_t block_start = std::max(event.start, layout.window_start_ms);
    const int64_t block_end =
        std::min(std::max(event.end, block_start + kMinimumMs), window_end);
    size_t column = 0;
    while (column < column_ends.size() && column_ends[column] > block_start) {
      ++column;
    }
    if (column == column_ends.size()) {
      column_ends.push_back(block_end);
    } else {
      column_ends[column] = block_end;
    }
    layout.blocks.push_back(
        {event.index, block_start, block_end, static_cast<int>(column)});
  }
  layout.columns = std::max<int>(1, static_cast<int>(column_ends.size()));
  return layout;
}

}  // namespace phi_client
