// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_downloads_model.h"

#include <commctrl.h>
#include <commoncontrols.h>  // IImageList, for SHGetImageList.
#include <shellapi.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <optional>
#include <utility>

#include "base/compiler_specific.h"
#include "base/json/json_reader.h"
#include "base/strings/utf_string_conversions.h"
#include "base/values.h"
#include "client/phi_dwrite.h"
#include "client/phi_i18n.h"
#include "client/phi_util.h"

namespace phi_client {

std::vector<PhiDownloadRow> PhiParseDownloadsJson(const std::string& json) {
  std::vector<PhiDownloadRow> rows;
  std::optional<base::Value> parsed =
      base::JSONReader::Read(json, base::JSON_PARSE_RFC);
  if (!parsed || !parsed->is_list()) {
    return rows;
  }
  for (const base::Value& value : parsed->GetList()) {
    const base::DictValue* dict = value.GetIfDict();
    if (!dict) {
      continue;
    }
    PhiDownloadRow row;
    row.id = dict->FindInt("id").value_or(0);
    // A row can arrive before the framework has a name for it (an in-flight
    // download whose target is still being chosen); the row shape is the
    // framework's, not ours, so never assume the key.
    if (const std::string* name = dict->FindString("name")) {
      row.name = base::UTF8ToWide(*name);
    }
    if (const std::string* host = dict->FindString("host")) {
      row.host = base::UTF8ToWide(*host);
    }
    if (const std::string* path = dict->FindString("path")) {
      row.path = base::UTF8ToWide(*path);
    }
    if (const std::string* url = dict->FindString("url")) {
      row.url = base::UTF8ToWide(*url);
    }
    if (const std::string* state = dict->FindString("state")) {
      row.state = *state;
    }
    row.paused = dict->FindBool("paused").value_or(false);
    row.exists = dict->FindBool("exists").value_or(true);
    row.received = dict->FindDouble("received").value_or(0);
    row.total = dict->FindDouble("total").value_or(0);
    row.speed = dict->FindDouble("speed").value_or(0);
    row.end_time = dict->FindDouble("endTime").value_or(0);
    if (const std::string* danger = dict->FindString("danger")) {
      row.danger = *danger;
    }
    rows.push_back(std::move(row));
  }
  return rows;
}

std::vector<PhiDownloadAction> PhiDownloadActionsFor(
    const PhiDownloadRow& row) {
  // Safe Browsing states first (the Mac popover's keep/discard): a warning
  // offers Keep + Discard, a block offers Discard only. "remove" IS the
  // discard — Chromium's bubble does the same (cancel + delete the
  // temporary file). Scanning rows keep the normal actions. Glyphs are
  // escapes: private-use characters do not survive every editor round-trip.
  if (row.danger == "warning") {
    return {{"keep", L'',
             "downloads.item.safetyWarning.keepButtonTooltip"},
            {"remove", L'',
             "downloads.item.safetyWarning.discardButtonTooltip"}};
  }
  if (row.danger == "blocked" || row.danger == "policyBlocked") {
    return {{"remove", L'',
             "downloads.item.blocked.discardButtonTooltip"}};
  }
  if (row.state == "in_progress") {
    return {{"copy", L'\uE71B',
             "downloads.item.inProgress.copyLinkButtonTooltip"},
            {row.paused ? "resume" : "pause",
             row.paused ? L'' : L'',
             row.paused ? "downloads.item.resumeButtonTooltip"
                        : "downloads.item.pauseButtonTooltip"},
            {"cancel", L'', "downloads.item.cancelButtonTooltip"}};
  }
  if (row.state == "complete") {
    return {{"copy", L'\uE71B',
             "downloads.item.completed.copyLinkButtonTooltip"},
            {"show", L'', "downloads.item.showInFolderButtonTooltip",
             row.exists},
            {"remove", L'\uE711',
             "downloads.item.completed.removeButtonTooltip"}};
  }
  if (row.state == "interrupted") {
    // Retry (DownloadItemRow's, for a failed download): the framework's
    // "resume" restarts an interrupted item, from where it stopped when
    // the server allows it. MDL2 Refresh.
    return {{"copy", L'\uE71B',
             "downloads.item.interrupted.copyLinkButtonTooltip"},
            {"resume", L'', "downloads.item.retryButtonTooltip"},
            {"remove", L'\uE711',
             "downloads.item.interrupted.removeButtonTooltip"}};
  }
  return {{"copy", L'\uE71B',
           "downloads.item.interrupted.copyLinkButtonTooltip"},
          {"remove", L'\uE711',
           "downloads.item.interrupted.removeButtonTooltip"}};
}

bool PhiDownloadCanOpen(const PhiDownloadRow& row) {
  return row.state == "complete" && row.exists && row.danger == "normal";
}

bool PhiDownloadFailed(const PhiDownloadRow& row) {
  return row.state == "cancelled" || row.state == "interrupted" ||
         (row.state == "complete" && !row.exists);
}

const char* PhiDownloadStatusKey(const PhiDownloadRow& row) {
  if (row.danger == "warning") {
    return "downloads.dangerous";
  }
  if (row.danger == "blocked") {
    return "download.safety.short.blocked";
  }
  if (row.danger == "policyBlocked") {
    return "downloads.blockedByPolicy";
  }
  if (row.danger == "scanning") {
    return "download.safety.short.scanning";
  }
  if (row.state == "cancelled") {
    return "downloads.item.status.cancelled";
  }
  if (row.state == "interrupted") {
    return "downloads.item.status.failed";
  }
  if (row.state == "complete" && !row.exists) {
    return "downloads.item.status.deleted";
  }
  return nullptr;
}

std::wstring PhiFormatDownloadBytes(double bytes) {
  // The unit names are catalog keys rather than literals. The FIGURE is
  // still built with std::to_wstring, which is C-locale: a German user reads
  // "9.3 MB" where the system writes "9,3 MB". The fix is
  // PhiFormatNumber(bytes, 1) — deliberately NOT made here, because
  // GetNumberFormatEx also groups, so "1023 B" would become "1,023 B" and
  // this change is required to render identically in English. It is on the
  // list for the pass that converts the rest of the downloads surfaces.
  static constexpr std::array<const char*, 4> kUnitKeys = {
      "downloads.b", "downloads.kb", "downloads.mb", "downloads.gb"};
  size_t unit = 0;
  while (bytes >= 1024.0 && unit + 1 < kUnitKeys.size()) {
    bytes /= 1024.0;
    ++unit;
  }
  const double rounded = unit == 0 ? bytes : std::round(bytes * 10.0) / 10.0;
  std::wstring text = std::to_wstring(rounded);
  const size_t dot = text.find(L'.');
  if (dot != std::wstring::npos) {
    text.resize(unit == 0 ? dot : dot + 2);
  }
  return text + L" " + PhiStr(kUnitKeys[unit]);
}

std::wstring PhiFormatDownloadRelative(double unix_seconds) {
  // The ladder itself is PhiRelativeSpanFor (phi_util.h) so its boundaries
  // are pinned by a host test; this function only names the strings.
  const auto now = static_cast<double>(::time(nullptr));
  const auto delta = static_cast<long long>(now - unix_seconds);
  const PhiRelativeSpan span = PhiRelativeSpanFor(delta);
  switch (span.unit) {
    case PhiRelativeUnit::kJustNow:
      return PhiStr("downloads.item.completedTime.justNow");
    case PhiRelativeUnit::kMinutes:
      return PhiStrN("downloads.item.completedTime.minutesAgo", span.count);
    case PhiRelativeUnit::kHours:
      return PhiStrN("downloads.item.completedTime.hoursAgo", span.count);
    case PhiRelativeUnit::kToday:
      return PhiStr("downloads.item.completedTime.today");
    case PhiRelativeUnit::kYesterday:
      return PhiStr("downloads.item.completedTime.yesterday");
    case PhiRelativeUnit::kDays:
      return PhiStrN("downloads.item.completedTime.daysAgo", span.count);
    case PhiRelativeUnit::kAbsolute:
      break;
  }
  // The locale's own short date: correct for every locale and narrower
  // than an English month name.
  return PhiFormatDate(static_cast<int64_t>(unix_seconds) * 1000,
                       PhiDateStyle::kShortDate);
}

namespace {

// The system image list a `px` icon comes from.
int ShellImageListFor(int px) {
  return px <= 32 ? SHIL_LARGE : px <= 48 ? SHIL_EXTRALARGE : SHIL_JUMBO;
}

HICON ShellIconFromList(int sys_index, int list_id) {
  IImageList* list = nullptr;
  if (FAILED(::SHGetImageList(list_id, IID_PPV_ARGS(&list))) || !list) {
    return nullptr;
  }
  HICON icon = nullptr;
  if (FAILED(list->GetIcon(sys_index, ILD_TRANSPARENT, &icon))) {
    icon = nullptr;
  }
  list->Release();
  return icon;
}

// The widest side of `bgra`'s opaque content.
int ContentExtent(const std::vector<unsigned char>& bgra,
                  int width,
                  int height) {
  int left = width, top = height, right = -1, bottom = -1;
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      if (bgra[(static_cast<size_t>(y) * width + x) * 4 + 3] != 0) {
        left = std::min(left, x);
        right = std::max(right, x);
        top = std::min(top, y);
        bottom = std::max(bottom, y);
      }
    }
  }
  return right < 0 ? 0 : std::max(right - left, bottom - top) + 1;
}

}  // namespace

HICON PhiShellIconForPath(const std::wstring& path, int px) {
  SHFILEINFOW info = {};
  if (!::SHGetFileInfoW(path.c_str(), FILE_ATTRIBUTE_NORMAL, &info,
                        sizeof(info),
                        SHGFI_SYSICONINDEX | SHGFI_USEFILEATTRIBUTES)) {
    return nullptr;
  }
  const int list_id = ShellImageListFor(px);
  HICON icon = ShellIconFromList(info.iIcon, list_id);
  if (icon && list_id == SHIL_JUMBO) {
    // A type with no large art gets its 48 px (or 32 px) icon in the top
    // corner of a transparent 256 px square: scaled to `px` that is a small
    // icon off-centre. The 48 px list is the better source then.
    std::vector<unsigned char> bgra;
    int width = 0, height = 0;
    if (!PhiIconToBgra(icon, &bgra, &width, &height) ||
        ContentExtent(bgra, width, height) * 2 < width) {
      ::DestroyIcon(icon);
      icon = ShellIconFromList(info.iIcon, SHIL_EXTRALARGE);
    }
  }
  return icon;
}

bool PhiIconToBgra(HICON icon,
                   std::vector<unsigned char>* bgra,
                   int* width,
                   int* height) {
  ICONINFO info = {};
  if (!icon || !::GetIconInfo(icon, &info)) {
    return false;
  }
  bool ok = false;
  BITMAP bitmap = {};
  if (info.hbmColor &&
      ::GetObjectW(info.hbmColor, sizeof(bitmap), &bitmap) &&
      bitmap.bmWidth > 0 && bitmap.bmHeight > 0) {
    const int w = bitmap.bmWidth;
    const int h = bitmap.bmHeight;
    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;  // Top-down.
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    std::vector<unsigned char> pixels(static_cast<size_t>(w) * h * 4);
    HDC screen = ::GetDC(nullptr);
    if (screen && ::GetDIBits(screen, info.hbmColor, 0, h, pixels.data(),
                              &bmi, DIB_RGB_COLORS) == h) {
      bool has_alpha = false;
      for (size_t i = 3; i < pixels.size(); i += 4) {
        if (pixels[i] != 0) {
          has_alpha = true;
          break;
        }
      }
      if (!has_alpha) {
        // An icon without an alpha channel: its AND mask says which pixels
        // are transparent (set bits).
        std::vector<unsigned char> mask(pixels.size());
        if (info.hbmMask && ::GetDIBits(screen, info.hbmMask, 0, h,
                                        mask.data(), &bmi,
                                        DIB_RGB_COLORS) == h) {
          for (size_t i = 0; i < pixels.size(); i += 4) {
            pixels[i + 3] = mask[i] ? 0 : 255;
          }
        } else {
          for (size_t i = 3; i < pixels.size(); i += 4) {
            pixels[i] = 255;
          }
        }
      }
      // GetDIBits gives straight alpha; the painters take premultiplied.
      for (size_t i = 0; i < pixels.size(); i += 4) {
        const int alpha = pixels[i + 3];
        for (int c = 0; c < 3; ++c) {
          pixels[i + c] =
              static_cast<unsigned char>((pixels[i + c] * alpha + 127) / 255);
        }
      }
      *bgra = std::move(pixels);
      *width = w;
      *height = h;
      ok = true;
    }
    if (screen) {
      ::ReleaseDC(nullptr, screen);
    }
  }
  if (info.hbmColor) {
    ::DeleteObject(info.hbmColor);
  }
  if (info.hbmMask) {
    ::DeleteObject(info.hbmMask);
  }
  return ok;
}

PhiDownloadIconCache::PhiDownloadIconCache() = default;

PhiDownloadIconCache::~PhiDownloadIconCache() {
  Clear();
}

PhiDownloadIconCache::Entry* PhiDownloadIconCache::EntryFor(
    const std::wstring& path,
    int px) {
  const size_t dot = path.find_last_of(L'.');
  const std::wstring ext = dot == std::wstring::npos ? L"" : path.substr(dot);
  const std::wstring key =
      ext + L"|" + std::to_wstring(ShellImageListFor(px));
  auto found = icons_.find(key);
  if (found != icons_.end()) {
    return &found->second;
  }
  HICON icon = PhiShellIconForPath(L"file" + ext, px);
  if (!icon) {
    SHFILEINFOW info = {};
    ::SHGetFileInfoW((L"file" + ext).c_str(), FILE_ATTRIBUTE_NORMAL, &info,
                     sizeof(info),
                     SHGFI_ICON | SHGFI_LARGEICON | SHGFI_USEFILEATTRIBUTES);
    icon = info.hIcon;
  }
  Entry& entry = icons_[key];
  entry.icon = icon;
  return &entry;
}

HICON PhiDownloadIconCache::IconFor(const std::wstring& path, int px) {
  return EntryFor(path, px)->icon;
}

void PhiDownloadIconCache::Draw(HDC dc,
                                const RECT& rect,
                                const std::wstring& path,
                                int px) {
  Entry* entry = EntryFor(path, px);
  if (!entry->icon) {
    return;
  }
  if (entry->bgra.empty() &&
      !PhiIconToBgra(entry->icon, &entry->bgra, &entry->width,
                     &entry->height)) {
    entry->width = entry->height = 0;
  }
  const int own = entry->width;
  const int draw = own > 0 && std::abs(own - px) <= 3 ? own : px;
  const int x = (rect.left + rect.right - draw) / 2;
  const int y = (rect.top + rect.bottom - draw) / 2;
  if (own > 0 && draw != own) {
    // Another size than the list's: resample the pixels (48 px at 125 %
    // down to 38, 256 px down to 80 at 200 %) instead of a GDI stretch.
    const RECT dest = {x, y, x + draw, y + draw};
    if (PhiDrawBgra(dc, dest, entry->bgra.data(), entry->width,
                    entry->height)) {
      return;
    }
  }
  ::DrawIconEx(dc, x, y, entry->icon, draw, draw, 0, nullptr, DI_NORMAL);
}

void PhiDownloadIconCache::Clear() {
  for (auto& [key, entry] : icons_) {
    if (entry.icon) {
      ::DestroyIcon(entry.icon);
    }
  }
  icons_.clear();
}

bool PhiCopyTextToClipboard(HWND owner, const std::wstring& text) {
  const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
  HGLOBAL handle = ::GlobalAlloc(GMEM_MOVEABLE, bytes);
  if (!handle) return false;
  void* target = ::GlobalLock(handle);
  if (!target) {
    ::GlobalFree(handle);
    return false;
  }
  // SAFETY: the allocation above is exactly `bytes` long.
  UNSAFE_BUFFERS(::memcpy(target, text.c_str(), bytes));
  ::GlobalUnlock(handle);
  if (!::OpenClipboard(owner)) {
    ::GlobalFree(handle);
    return false;
  }
  const bool copied = ::EmptyClipboard() &&
                      ::SetClipboardData(CF_UNICODETEXT, handle) != nullptr;
  ::CloseClipboard();
  if (!copied) ::GlobalFree(handle);
  return copied;
}

}  // namespace phi_client
