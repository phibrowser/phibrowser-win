// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_site_preview_card.h"

#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <map>
#include <optional>
#include <utility>
#include <vector>

#include "base/strings/utf_string_conversions.h"
#include "client/phi_dwrite.h"
#include "client/phi_fluent.h"
#include "client/phi_i18n.h"
#include "client/phi_popover.h"
#include "client/phi_sidebar_view.h"
#include "client/phi_theme.h"
#include "client/phi_util.h"

namespace phi_client {

namespace {

using Microsoft::WRL::ComPtr;

// The Mac's TabPreviewView site card and SitePreviewView metrics, in DIP.
constexpr int kWidth = 340;
constexpr int kVerticalPad = 6;   // Around the scrolling content.
constexpr int kMaxContent = 295;  // Five Gmail messages; taller scrolls.
constexpr int kRowPadX = 12;
constexpr int kRowPadY = 6;
constexpr int kText = 12;
constexpr int kSmallText = 11;
constexpr int kTinyText = 10;
constexpr int kLoadingHeight = 60;
constexpr int kIconSize = 16;
constexpr int kStateIcon = 13;
constexpr int kRowGap = 8;
constexpr int kPlusDiameter = 30;
constexpr int kPlusMargin = 8;
constexpr int kScreenMargin = 4;
// The Calendar timeline (SitePreviewCalendarTimeline).
constexpr int kHourHeight = 36;
constexpr int kMinLabelWidth = 52;
constexpr int kLabelLeading = 12;
constexpr int kLabelTrailing = 8;
constexpr int kTimelineInset = 6;

constexpr UINT kShowDelayMs = 500;  // The tab preview's cold delay.
constexpr ULONGLONG kExitGraceMs = 300;
constexpr ULONGLONG kWarmGraceMs = 300;
constexpr UINT kPointerCheckMs = 100;
constexpr int kPlusKey = 1 << 20;

COLORREF HexColor(const std::string& hex, COLORREF fallback) {
  if (hex.size() != 7 || hex[0] != '#') {
    return fallback;
  }
  unsigned value = 0;
  for (size_t i = 1; i < 7; ++i) {
    const char c = hex[i];
    value <<= 4;
    if (c >= '0' && c <= '9') {
      value |= static_cast<unsigned>(c - '0');
    } else if (c >= 'a' && c <= 'f') {
      value |= static_cast<unsigned>(c - 'a' + 10);
    } else if (c >= 'A' && c <= 'F') {
      value |= static_cast<unsigned>(c - 'A' + 10);
    } else {
      return fallback;
    }
  }
  return RGB((value >> 16) & 0xFF, (value >> 8) & 0xFF, value & 0xFF);
}

// "5 min ago" and the like (the Mac's RelativeDateTimeFormatter, short),
// with the downloads popover's strings.
std::wstring RelativeText(const std::string& timestamp, int64_t now_ms) {
  const std::optional<int64_t> at = PhiParseIso8601Ms(timestamp);
  if (!at) {
    return std::wstring();
  }
  const int64_t seconds = std::max<int64_t>(0, (now_ms - *at) / 1000);
  if (seconds < 60) {
    return PhiStr("downloads.item.completedTime.justNow");
  }
  if (seconds < 3600) {
    return PhiStrN("downloads.item.completedTime.minutesAgo", seconds / 60);
  }
  if (seconds < 86400) {
    return PhiStrN("downloads.item.completedTime.hoursAgo", seconds / 3600);
  }
  return PhiStrN("downloads.item.completedTime.daysAgo", seconds / 86400);
}

// A data: icon (PNG, JPEG, GIF, ICO, WebP — whatever WIC reads) as `px`
// premultiplied BGRA. Empty when it cannot be decoded (an SVG): the row
// draws its fallback glyph.
std::vector<unsigned char> DecodeIcon(const std::string& bytes, int px) {
  std::vector<unsigned char> out;
  ComPtr<IWICImagingFactory> factory;
  if (bytes.empty() || px <= 0 ||
      FAILED(::CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                                CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))) {
    return out;
  }
  ComPtr<IWICStream> stream;
  ComPtr<IWICBitmapDecoder> decoder;
  ComPtr<IWICBitmapFrameDecode> frame;
  ComPtr<IWICBitmapScaler> scaler;
  ComPtr<IWICFormatConverter> converter;
  if (FAILED(factory->CreateStream(&stream)) ||
      FAILED(stream->InitializeFromMemory(
          reinterpret_cast<BYTE*>(const_cast<char*>(bytes.data())),
          static_cast<DWORD>(bytes.size()))) ||
      FAILED(factory->CreateDecoderFromStream(
          stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) ||
      FAILED(decoder->GetFrame(0, &frame)) ||
      FAILED(factory->CreateBitmapScaler(&scaler)) ||
      FAILED(scaler->Initialize(frame.Get(), static_cast<UINT>(px),
                                static_cast<UINT>(px),
                                WICBitmapInterpolationModeFant)) ||
      FAILED(factory->CreateFormatConverter(&converter)) ||
      FAILED(converter->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA,
                                   WICBitmapDitherTypeNone, nullptr, 0.0,
                                   WICBitmapPaletteTypeCustom))) {
    return out;
  }
  out.resize(static_cast<size_t>(px) * px * 4);
  if (FAILED(converter->CopyPixels(nullptr, static_cast<UINT>(px * 4),
                                   static_cast<UINT>(out.size()),
                                   out.data()))) {
    out.clear();
  }
  return out;
}

std::map<UINT_PTR, PhiSitePreviewCard*>& ShowTimers() {
  static std::map<UINT_PTR, PhiSitePreviewCard*> timers;
  return timers;
}

bool ButtonsHeld() {
  return (::GetAsyncKeyState(VK_LBUTTON) & 0x8000) ||
         (::GetAsyncKeyState(VK_RBUTTON) & 0x8000) ||
         (::GetAsyncKeyState(VK_MBUTTON) & 0x8000);
}

}  // namespace

// ---------------------------------------------------------------------------
// The card: its rows (rebuilt from the store's entry), Paint(), hits and the
// pointer watch. Placement and showing are PhiPopover's.
class PhiSitePreviewCard::Card : public PhiPopover {
 public:
  Card(PhiSitePreviewCard* owner, PhiSitePreviewHost* host)
      : owner_(owner), host_(host) {}

  bool Open(const PhiSitePreviewTarget& target, const RECT& anchor) {
    target_ = target;
    anchor_ = anchor;
    ClassSpec spec;
    spec.name = L"PhiSitePreview";
    Options options;
    // Takes clicks, never the keyboard: the Mac's panel never becomes key.
    options.activate = false;
    options.foreground = false;
    options.dismiss_on_inactive = false;
    options.pop_in = false;
    Placement placement;
    placement.side = PhiPopoverSide::kExplicit;
    placement.clamp = false;
    placement.anchor = {anchor.left, anchor.top, anchor.left, anchor.top};
    if (!CreatePopover(spec, host_->SitePreviewOwner(), SIZE{1, 1}, placement,
                       options)) {
      return false;
    }
    // Rows are named for UI Automation; only the + button shows its name
    // as a tooltip (the Mac's .help), so tooltips follow the pointer onto
    // it (OnHover).
    EnableTooltips(false);
    SetPalette(host_->SitePreviewPalette());
    Rebuild();
    MoveTo(Frame());
    BuildHits();
    pointer_timer_ = NewTimer();
    pointer_timer_.Start(kPointerCheckMs);
    Show();
    return true;
  }

  const PhiSitePreviewTarget& target() const { return target_; }

  // The store changed: rows, size and placement follow the new data.
  void Refresh() {
    if (!alive()) {
      return;
    }
    Rebuild();
    scroll_ = std::clamp(scroll_, 0, MaxScroll());
    MoveTo(Frame());
    BuildHits();
    Invalidate();
  }

 public:
  bool closing_ = false;

 private:
  enum class Kind {
    kLoading,
    kNote,
    kLink,
    kGmail,
    kNotion,
    kListTitle,
    kSectionTitle,
    kIssue,
    kCalendar,
  };

  struct Row {
    Kind kind = Kind::kNote;
    int top = 0;  // Content coordinates (unscrolled), device pixels.
    int height = 0;
    std::string url;  // Clickable when set.
    std::wstring text;
    std::wstring detail;  // Gmail subject; issue identifier.
    std::wstring third;   // Gmail snippet; issue state name.
    std::wstring time;
    // Notion page icon.
    PhiSitePreviewImage::Kind icon_kind = PhiSitePreviewImage::Kind::kNone;
    std::wstring emoji;
    std::vector<unsigned char> bgra;
    bool database = false;
    // Linear issue state.
    PhiLinearIssue::StateType state = PhiLinearIssue::StateType::kUnknown;
    COLORREF color = 0;
    // The calendar section (into preview_->calendar).
    size_t section = 0;
  };

  // --- Model ---------------------------------------------------------------
  const PhiSitePreviewStore::Entry* Entry() const {
    PhiSitePreviewStore* store = PhiSitePreviewStore::Get();
    return store ? store->Find(target_.key) : nullptr;
  }

  int LineHeight(int size, int weight) {
    HDC dc = ::GetDC(hwnd());
    HGDIOBJ old = ::SelectObject(dc, fonts().Get(size, weight));
    TEXTMETRICW tm = {};
    ::GetTextMetricsW(dc, &tm);
    ::SelectObject(dc, old);
    ::ReleaseDC(hwnd(), dc);
    return tm.tmHeight;
  }

  void Rebuild() {
    rows_.clear();
    create_url_.clear();
    create_title_.clear();
    const PhiSitePreviewStore::Entry* entry = Entry();
    preview_ = entry && entry->preview ? entry->preview : std::nullopt;
    now_ms_ = PhiSitePreviewNowMs();
    const int text_h = LineHeight(kText, FW_NORMAL);
    const int pad_y = Scaled(kRowPadY);
    const int note_h = pad_y * 2 + text_h;
    int y = 0;
    const auto add = [&](Row row) {
      row.top = y;
      y += row.height;
      rows_.push_back(std::move(row));
    };
    const auto note = [&](const wchar_t* text) {
      Row row;
      row.kind = Kind::kNote;
      row.text = text;
      row.height = note_h;
      add(std::move(row));
    };
    const auto link = [&](const wchar_t* text, const std::string& url) {
      Row row;
      row.kind = Kind::kLink;
      row.text = text;
      row.url = url;
      row.height = note_h;
      add(std::move(row));
    };
    // A section's own status: its rows, a sign-in row or a failure note.
    const auto section_ok = [&](const PhiSitePreviewStatus& status) {
      if (status.state == PhiSitePreviewStatus::State::kSignedOut) {
        link(PhiStr("sitePreview.signIn"), status.sign_in_url);
        return false;
      }
      if (status.state == PhiSitePreviewStatus::State::kError) {
        note(PhiStr("sitePreview.loadFailed"));
        return false;
      }
      return true;
    };

    if (!preview_) {
      if (entry && entry->failed) {
        note(PhiStr("sitePreview.loadFailed"));
      } else {
        Row row;
        row.kind = Kind::kLoading;
        row.height = Scaled(kLoadingHeight);
        add(std::move(row));
      }
      content_height_ = y;
      return;
    }
    const PhiSitePreview& preview = *preview_;
    if (preview.status.state == PhiSitePreviewStatus::State::kSignedOut) {
      link(PhiStr("sitePreview.signIn"), preview.status.sign_in_url);
      content_height_ = y;
      return;
    }
    if (preview.status.state == PhiSitePreviewStatus::State::kError) {
      note(PhiStr("sitePreview.loadFailed"));
      content_height_ = y;
      return;
    }
    const int small_h = LineHeight(kSmallText, FW_NORMAL);
    const int bold_h = LineHeight(kText, FW_SEMIBOLD);
    switch (preview.service) {
      case PhiSitePreviewService::kGmail:
        for (const PhiGmailAccountSection& section : preview.gmail) {
          if (create_url_.empty() && !section.compose_url.empty()) {
            create_url_ = section.compose_url;
            create_title_ = PhiStr("sitePreview.gmail.compose");
          }
          if (!section_ok(section.status)) {
            continue;
          }
          if (section.messages.empty()) {
            note(PhiStr("sitePreview.gmail.empty"));
            continue;
          }
          for (const PhiGmailMessage& message : section.messages) {
            Row row;
            row.kind = Kind::kGmail;
            row.url = message.url.empty() ? section.inbox_url : message.url;
            row.text = base::UTF8ToWide(message.from_name.empty()
                                            ? message.from_email
                                            : message.from_name);
            row.detail = message.subject.empty()
                             ? std::wstring(PhiStr("sitePreview.gmail.noSubject"))
                             : base::UTF8ToWide(message.subject);
            row.third = base::UTF8ToWide(message.snippet);
            row.time = RelativeText(message.received_at, now_ms_);
            row.height = pad_y * 2 + bold_h + Scaled(1) + text_h +
                         (row.third.empty() ? 0 : Scaled(1) + text_h);
            add(std::move(row));
          }
        }
        break;
      case PhiSitePreviewService::kNotion: {
        const bool titled = preview.notion.size() > 1;
        // + creates in the hovered workspace, or the first that allows it.
        const PhiNotionWorkspaceSection* create = nullptr;
        for (const PhiNotionWorkspaceSection& section : preview.notion) {
          if (section.new_page_url.empty()) {
            continue;
          }
          if (!create || (section.account.matches_url &&
                          !create->account.matches_url)) {
            create = &section;
          }
        }
        if (create) {
          create_url_ = create->new_page_url;
          create_title_ = PhiStr("sitePreview.notion.newPage");
        }
        for (const PhiNotionWorkspaceSection& section : preview.notion) {
          if (titled) {
            Row row;
            row.kind = Kind::kSectionTitle;
            row.text = base::UTF8ToWide(section.workspace_name);
            row.url = section.workspace_url;
            row.height = pad_y * 2 + LineHeight(kSmallText, FW_SEMIBOLD);
            add(std::move(row));
          }
          if (!section_ok(section.status)) {
            continue;
          }
          if (section.pages.empty()) {
            note(PhiStr("sitePreview.notion.empty"));
            continue;
          }
          for (const PhiNotionPage& page : section.pages) {
            Row row;
            row.kind = Kind::kNotion;
            row.url = page.url;
            row.text = page.title.empty()
                           ? std::wstring(PhiStr("sitePreview.notion.untitled"))
                           : base::UTF8ToWide(page.title);
            row.time = RelativeText(page.visited_at, now_ms_);
            row.database = page.kind == PhiNotionPage::Kind::kDatabase;
            row.icon_kind = page.icon.kind;
            if (page.icon.kind == PhiSitePreviewImage::Kind::kEmoji) {
              row.emoji = base::UTF8ToWide(page.icon.value);
            } else if (page.icon.kind == PhiSitePreviewImage::Kind::kData) {
              row.bgra = DecodeIcon(page.icon.value, Scaled(kIconSize));
            }
            row.height = pad_y * 2 + std::max(Scaled(kIconSize), text_h);
            add(std::move(row));
          }
        }
        break;
      }
      case PhiSitePreviewService::kLinear: {
        const bool titled = preview.linear.size() > 1;
        for (const PhiLinearWorkspaceSection& section : preview.linear) {
          if (titled) {
            Row row;
            row.kind = Kind::kSectionTitle;
            row.text = base::UTF8ToWide(section.organization_name);
            row.url = "https://linear.app/" + section.url_key;
            row.height = pad_y * 2 + LineHeight(kSmallText, FW_SEMIBOLD);
            add(std::move(row));
          }
          if (!section_ok(section.status)) {
            continue;
          }
          const auto list = [&](const wchar_t* title,
                                const PhiLinearIssueList& issues) {
            if (!issues.present) {
              return;
            }
            Row header;
            header.kind = Kind::kListTitle;
            header.text = title;
            header.url = issues.url;
            header.height = pad_y * 2 + LineHeight(kSmallText, FW_MEDIUM);
            add(std::move(header));
            if (issues.issues.empty()) {
              note(PhiStr("sitePreview.linear.empty"));
            }
            for (const PhiLinearIssue& issue : issues.issues) {
              Row row;
              row.kind = Kind::kIssue;
              row.url = issue.url;
              row.text = base::UTF8ToWide(issue.title);
              row.detail = base::UTF8ToWide(issue.identifier);
              row.third = base::UTF8ToWide(issue.state_name);
              row.state = issue.state_type;
              row.color = HexColor(issue.state_color, palette().label_dim);
              row.height = pad_y * 2 + std::max(Scaled(kStateIcon), text_h);
              add(std::move(row));
            }
          };
          list(PhiStr("sitePreview.linear.assigned"), section.assigned);
          list(PhiStr("sitePreview.linear.created"), section.created);
        }
        break;
      }
      case PhiSitePreviewService::kGoogleCalendar:
        for (size_t i = 0; i < preview.calendar.size(); ++i) {
          const PhiCalendarAccountSection& section = preview.calendar[i];
          if (create_url_.empty() && !section.new_event_url.empty()) {
            create_url_ = section.new_event_url;
            create_title_ = PhiStr("sitePreview.calendar.newEvent");
          }
          if (!section_ok(section.status)) {
            continue;
          }
          Row row;
          row.kind = Kind::kCalendar;
          row.section = i;
          row.height = Scaled(6 * kHourHeight + kTimelineInset * 2);
          add(std::move(row));
        }
        break;
    }
    (void)small_h;
    content_height_ = y;
  }

  // --- Geometry ------------------------------------------------------------
  int ViewHeight() const {
    return std::min(content_height_, Scaled(kMaxContent));
  }
  int MaxScroll() const { return std::max(0, content_height_ - ViewHeight()); }
  int ViewTop() const { return Scaled(kVerticalPad); }
  RECT ViewRect() const {
    RECT rc = {};
    ::GetClientRect(hwnd(), &rc);
    return {rc.left, ViewTop(), rc.right, ViewTop() + ViewHeight()};
  }
  RECT RowRect(const Row& row) const {
    RECT rc = {};
    ::GetClientRect(hwnd(), &rc);
    const int top = ViewTop() + row.top - scroll_;
    return {rc.left, top, rc.right, top + row.height};
  }
  RECT PlusRect() const {
    const RECT view = ViewRect();
    const int d = Scaled(kPlusDiameter);
    const int margin = Scaled(kPlusMargin);
    // Bottom-trailing inset, or vertically centred when the content is too
    // short for the margin above it (the Mac's 14fce4af).
    const int top = (view.bottom - view.top) >= d + 2 * margin
                        ? view.bottom - margin - d
                        : (view.top + view.bottom) / 2 - d / 2;
    return {view.right - margin - d, top, view.right - margin, top + d};
  }

  RECT WorkArea() const {
    MONITORINFO info = {sizeof(info)};
    if (::GetMonitorInfoW(::MonitorFromRect(&anchor_, MONITOR_DEFAULTTONEAREST),
                          &info)) {
      return info.rcWork;
    }
    return {0, 0, ::GetSystemMetrics(SM_CXSCREEN),
            ::GetSystemMetrics(SM_CYSCREEN)};
  }

  // The snapshot card's attachments (CustomTooltipGeometry): beside the
  // row, top aligned, flipped to the other side when it does not fit; or
  // centred under the cell, flipped above it. Then clamped on screen.
  RECT Frame() const {
    const int width = Scaled(kWidth);
    const int height = ViewHeight() + 2 * Scaled(kVerticalPad);
    const RECT work = WorkArea();
    const int margin = Scaled(kScreenMargin);
    int x = 0, y = 0;
    if (target_.below) {
      x = (anchor_.left + anchor_.right) / 2 - width / 2;
      y = anchor_.bottom;
      if (y + height > work.bottom - margin &&
          anchor_.top - height >= work.top + margin) {
        y = anchor_.top - height;
      }
    } else {
      x = anchor_.right;
      y = anchor_.top;
      if (x + width > work.right - margin &&
          anchor_.left - width >= work.left + margin) {
        x = anchor_.left - width;
      }
    }
    x = std::clamp(x, static_cast<int>(work.left) + margin,
                   std::max(static_cast<int>(work.left) + margin,
                            static_cast<int>(work.right) - margin - width));
    y = std::clamp(y, static_cast<int>(work.top) + margin,
                   std::max(static_cast<int>(work.top) + margin,
                            static_cast<int>(work.bottom) - margin - height));
    return {x, y, x + width, y + height};
  }

  // The row, the card, and the band between them along the row: the path a
  // pointer takes into the card.
  bool HoverRegionContains(POINT pt) const {
    RECT card = {};
    ::GetWindowRect(hwnd(), &card);
    if (::PtInRect(&anchor_, pt) || ::PtInRect(&card, pt)) {
      return true;
    }
    RECT band = {};
    if (target_.below) {
      band = {anchor_.left,
              card.top >= anchor_.bottom ? anchor_.bottom : card.bottom,
              anchor_.right,
              card.top >= anchor_.bottom ? card.top : anchor_.top};
    } else {
      band = {card.left >= anchor_.right ? anchor_.right : card.right,
              anchor_.top,
              card.left >= anchor_.right ? card.left : anchor_.left,
              anchor_.bottom};
    }
    return pt.x >= band.left && pt.x <= band.right && pt.y >= band.top &&
           pt.y <= band.bottom;
  }

  // --- Hits ----------------------------------------------------------------
  void BuildHits() {
    ClearHits();
    if (!alive()) {
      return;
    }
    const RECT view = ViewRect();
    for (size_t i = 0; i < rows_.size(); ++i) {
      const Row& row = rows_[i];
      if (row.kind == Kind::kCalendar) {
        for (size_t b = 0; b < calendar_blocks_.size(); ++b) {
          const CalendarBlock& block = calendar_blocks_[b];
          if (block.row != i) {
            continue;
          }
          RECT r = block.rect;
          ::OffsetRect(&r, 0, -scroll_);
          if (::IntersectRect(&r, &r, &view)) {
            AddHit(r, static_cast<int>(1000 + b), block.name,
                   PhiHitRole::kListItem);
          }
        }
        continue;
      }
      RECT r = RowRect(row);
      if (!::IntersectRect(&r, &r, &view)) {
        continue;
      }
      std::wstring name = row.text;
      if (!row.detail.empty()) {
        name += L" " + row.detail;
      }
      AddHit(r, static_cast<int>(i), name,
             row.url.empty() ? PhiHitRole::kText : PhiHitRole::kListItem);
    }
    if (!create_url_.empty()) {
      AddHit(PlusRect(), kPlusKey, create_title_, PhiHitRole::kButton);
    }
  }

  // --- Paint ---------------------------------------------------------------
  COLORREF Ground() const { return palette().flyout; }
  COLORREF Wash() const {
    return PhiBlendOver(palette().ink, Ground(), palette().dark ? 18 : 15);
  }

  void Paint(HDC dc, const RECT&) override {
    const PhiPalette& colors = palette();
    RECT rc = {};
    ::GetClientRect(hwnd(), &rc);
    HBRUSH ground = ::CreateSolidBrush(Ground());
    ::FillRect(dc, &rc, ground);
    ::DeleteObject(ground);
    if (!dwm_rounded()) {
      HBRUSH rim = ::CreateSolidBrush(colors.border);
      ::FrameRect(dc, &rc, rim);
      ::DeleteObject(rim);
    }
    ::SetBkMode(dc, TRANSPARENT);
    const RECT view = ViewRect();
    const int saved = ::SaveDC(dc);
    ::IntersectClipRect(dc, view.left, view.top, view.right, view.bottom);
    calendar_blocks_.clear();
    const int hovered_key =
        hovered() >= 0 ? hits_[static_cast<size_t>(hovered())].key : -1;
    for (size_t i = 0; i < rows_.size(); ++i) {
      const Row& row = rows_[i];
      const RECT r = RowRect(row);
      if (row.kind == Kind::kCalendar) {
        PaintCalendar(dc, i, r, hovered_key);
        continue;
      }
      if (r.bottom <= view.top || r.top >= view.bottom) {
        continue;
      }
      if (!row.url.empty() && hovered_key == static_cast<int>(i)) {
        HBRUSH wash = ::CreateSolidBrush(Wash());
        ::FillRect(dc, &r, wash);
        ::DeleteObject(wash);
      }
      PaintRow(dc, row, r);
    }
    ::RestoreDC(dc, saved);
    // The calendar's blocks are known only after painting; keep the hits
    // in step without a second layout pass.
    if (calendar_hits_dirty_) {
      calendar_hits_dirty_ = false;
      BuildHits();
    }
    if (MaxScroll() > 0) {
      const int track = view.bottom - view.top - Scaled(4);
      const int content = track + MaxScroll();
      const int thumb = std::max(Scaled(20), track * track / content);
      const int thumb_top = view.top + Scaled(2) +
                            (track - thumb) * scroll_ / std::max(1, MaxScroll());
      const RECT bar = {view.right - Scaled(6), thumb_top,
                        view.right - Scaled(3), thumb_top + thumb};
      PhiFillRoundRectAA(dc, bar, Scaled(2),
                         PhiBlendOver(colors.ink, Ground(), 90));
    }
    if (!create_url_.empty()) {
      PaintPlus(dc, hovered_key == kPlusKey);
    }
  }

  void Text(HDC dc,
            const std::wstring& text,
            RECT r,
            int size,
            int weight,
            COLORREF ink,
            UINT align = DT_LEFT) {
    ::SelectObject(dc, fonts().Get(size, weight));
    ::SetTextColor(dc, ink);
    PhiDrawTextAA(dc, text.c_str(), -1, &r,
                  align | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS |
                      DT_NOPREFIX);
  }

  int TextWidth(HDC dc, const std::wstring& text, int size, int weight) {
    ::SelectObject(dc, fonts().Get(size, weight));
    SIZE extent = {};
    ::GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()),
                            &extent);
    return extent.cx;
  }

  void PaintRow(HDC dc, const Row& row, const RECT& r) {
    const PhiPalette& colors = palette();
    const int pad_x = Scaled(kRowPadX);
    const int pad_y = Scaled(kRowPadY);
    RECT inner = {r.left + pad_x, r.top + pad_y, r.right - pad_x,
                  r.bottom - pad_y};
    switch (row.kind) {
      case Kind::kLoading: {
        // The Mac's small ProgressView: a ring of fading dots.
        const int cx = (r.left + r.right) / 2;
        const int cy = (r.top + r.bottom) / 2;
        const int radius = Scaled(7);
        const int dot = std::max(2, Scaled(3));
        const int phase = static_cast<int>((::GetTickCount64() / 100) % 8);
        for (int i = 0; i < 8; ++i) {
          static constexpr double kCos[8] = {0, 0.7071, 1, 0.7071, 0, -0.7071, -1, -0.7071};
          static constexpr double kSin[8] = {-1, -0.7071, 0, 0.7071, 1, 0.7071, 0, -0.7071};
          const int x = cx + static_cast<int>(kCos[i] * radius);
          const int y = cy + static_cast<int>(kSin[i] * radius);
          const int age = (phase - i + 8) % 8;
          const int alpha = 230 - age * 25;
          const RECT d = {x - dot / 2, y - dot / 2, x - dot / 2 + dot,
                          y - dot / 2 + dot};
          PhiFillEllipseAA(dc, d, PhiBlendOver(colors.label_dim, Ground(), alpha));
        }
        break;
      }
      case Kind::kNote:
        Text(dc, row.text, inner, kText, FW_NORMAL, colors.label_dim);
        break;
      case Kind::kLink:
        Text(dc, row.text, inner, kText, FW_NORMAL, colors.accent);
        break;
      case Kind::kSectionTitle:
        Text(dc, row.text, inner, kSmallText, FW_SEMIBOLD, colors.label);
        break;
      case Kind::kListTitle:
        Text(dc, row.text, inner, kSmallText, FW_MEDIUM, colors.label_dim);
        break;
      case Kind::kGmail: {
        const int bold_h = LineHeight(kText, FW_SEMIBOLD);
        const int text_h = LineHeight(kText, FW_NORMAL);
        int time_w = 0;
        if (!row.time.empty()) {
          time_w = TextWidth(dc, row.time, kSmallText, FW_NORMAL);
          RECT t = {inner.right - time_w, inner.top + Scaled(1), inner.right,
                    inner.top + bold_h};
          Text(dc, row.time, t, kSmallText, FW_NORMAL, colors.label_dim);
        }
        RECT sender = {inner.left, inner.top,
                       inner.right - (time_w ? time_w + Scaled(4) : 0),
                       inner.top + bold_h};
        Text(dc, row.text, sender, kText, FW_SEMIBOLD, colors.label);
        RECT subject = {inner.left, sender.bottom + Scaled(1), inner.right,
                        sender.bottom + Scaled(1) + text_h};
        Text(dc, row.detail, subject, kText, FW_NORMAL, colors.label);
        if (!row.third.empty()) {
          RECT snippet = {inner.left, subject.bottom + Scaled(1), inner.right,
                          subject.bottom + Scaled(1) + text_h};
          Text(dc, row.third, snippet, kText, FW_NORMAL, colors.label_dim);
        }
        break;
      }
      case Kind::kNotion: {
        const int mid = (inner.top + inner.bottom) / 2;
        const int icon = Scaled(kIconSize);
        const RECT slot = {inner.left, mid - icon / 2, inner.left + icon,
                           mid - icon / 2 + icon};
        bool drawn = false;
        if (!row.bgra.empty()) {
          drawn = PhiBlendBgra(dc, slot, row.bgra.data(), icon, icon);
        } else if (!row.emoji.empty()) {
          drawn = PhiDrawColorIcon(dc, slot, row.emoji, Scaled(13), colors.label);
        }
        if (!drawn) {
          PhiDrawIconGlyph(dc, slot,
                           row.database ? fluent::kTabs : fluent::kDocument,
                           Scaled(13), colors.label_dim);
        }
        const int text_h = LineHeight(kText, FW_NORMAL);
        int time_w = 0;
        if (!row.time.empty()) {
          time_w = TextWidth(dc, row.time, kSmallText, FW_NORMAL);
          const int small_h = LineHeight(kSmallText, FW_NORMAL);
          RECT t = {inner.right - time_w, mid - small_h / 2, inner.right,
                    mid - small_h / 2 + small_h};
          Text(dc, row.time, t, kSmallText, FW_NORMAL, colors.label_dim);
        }
        RECT title = {slot.right + Scaled(kRowGap), mid - text_h / 2,
                      inner.right - (time_w ? time_w + Scaled(4) : 0),
                      mid - text_h / 2 + text_h};
        Text(dc, row.text, title, kText, FW_NORMAL, colors.label);
        break;
      }
      case Kind::kIssue: {
        const int mid = (inner.top + inner.bottom) / 2;
        const int icon = Scaled(kStateIcon);
        const RECT slot = {inner.left, mid - icon / 2, inner.left + icon,
                           mid - icon / 2 + icon};
        PaintState(dc, slot, row.state, row.color);
        const int text_h = LineHeight(kText, FW_NORMAL);
        const int small_h = LineHeight(kSmallText, FW_NORMAL);
        int x = slot.right + Scaled(kRowGap);
        const int id_w = TextWidth(dc, row.detail, kText, FW_NORMAL);
        RECT id = {x, mid - text_h / 2, x + id_w, mid - text_h / 2 + text_h};
        Text(dc, row.detail, id, kText, FW_NORMAL, colors.label_dim);
        x = id.right + Scaled(kRowGap);
        const int state_w =
            row.third.empty() ? 0 : TextWidth(dc, row.third, kSmallText, FW_NORMAL);
        if (state_w) {
          RECT s = {inner.right - state_w, mid - small_h / 2, inner.right,
                    mid - small_h / 2 + small_h};
          Text(dc, row.third, s, kSmallText, FW_NORMAL, colors.label_dim);
        }
        RECT title = {x, mid - text_h / 2,
                      inner.right - (state_w ? state_w + Scaled(4) : 0),
                      mid - text_h / 2 + text_h};
        Text(dc, row.text, title, kText, FW_NORMAL, colors.label);
        break;
      }
      case Kind::kCalendar:
        break;
    }
  }

  // Linear's state glyphs, drawn from the state's type in its colour.
  void PaintState(HDC dc,
                  const RECT& r,
                  PhiLinearIssue::StateType type,
                  COLORREF color) {
    using T = PhiLinearIssue::StateType;
    const int stroke = std::max(1, Scaled(3) / 2);
    switch (type) {
      case T::kTriage:
      case T::kBacklog:
        PhiStrokeEllipseDashedAA(dc, r, color, stroke, Scaled(2), Scaled(2));
        break;
      case T::kUnstarted:
      case T::kUnknown:
        PhiStrokeEllipseAA(dc, r, color, stroke);
        break;
      case T::kStarted: {
        PhiStrokeEllipseAA(dc, r, color, stroke);
        RECT half = r;
        ::InflateRect(&half, -Scaled(3), -Scaled(3));
        const int saved = ::SaveDC(dc);
        ::IntersectClipRect(dc, (half.left + half.right) / 2, half.top,
                            half.right, half.bottom);
        PhiFillEllipseAA(dc, half, color);
        ::RestoreDC(dc, saved);
        break;
      }
      case T::kCompleted:
      case T::kCanceled:
        PhiFillEllipseAA(dc, r, color);
        PhiDrawIconGlyph(dc, r,
                         type == T::kCompleted ? fluent::kCheckMark
                                               : fluent::kCancel,
                         Scaled(8), Ground());
        break;
    }
  }

  void PaintPlus(HDC dc, bool hovered) {
    const PhiPalette& colors = palette();
    const RECT r = PlusRect();
    RECT shadow = r;
    ::OffsetRect(&shadow, 0, Scaled(1));
    PhiFillEllipseAA(dc, shadow, PhiBlendOver(RGB(0, 0, 0), Ground(), 30));
    const COLORREF fill = hovered ? PhiBlendOver(colors.ink, colors.card, 15)
                                  : static_cast<COLORREF>(colors.card);
    PhiFillEllipseAA(dc, r, fill);
    PhiStrokeEllipseAA(dc, r, PhiBlendOver(colors.ink, fill, 26), 1);
    PhiDrawIconGlyph(dc, r, fluent::kAdd, Scaled(13), colors.label);
  }

  // --- The Calendar timeline ---------------------------------------------
  struct CalendarBlock {
    size_t row = 0;
    RECT rect = {};  // Content-scrolled client coordinates at scroll 0.
    std::string url;
    std::wstring name;
  };

  void PaintCalendar(HDC dc, size_t row_index, const RECT& r, int hovered_key) {
    const PhiPalette& colors = palette();
    const Row& row = rows_[row_index];
    if (!preview_ || row.section >= preview_->calendar.size()) {
      return;
    }
    const PhiCalendarAccountSection& section = preview_->calendar[row.section];
    const PhiCalendarLayout layout = PhiLayoutCalendar(section.events, now_ms_);
    const int hour_h = Scaled(kHourHeight);
    const int top = r.top + Scaled(kTimelineInset);
    // Hour labels, measured so the column fits the widest in this locale.
    std::vector<std::wstring> labels;
    int widest = 0;
    for (int i = 0; i < layout.hours; ++i) {
      labels.push_back(PhiFormatDate(
          layout.window_start_ms + static_cast<int64_t>(i) * 3600000,
          PhiDateStyle::kHour));
      widest = std::max(widest, TextWidth(dc, labels.back(), kSmallText,
                                          FW_NORMAL));
    }
    const int label_w = std::max(
        Scaled(kMinLabelWidth),
        Scaled(kLabelLeading) + widest + Scaled(kLabelTrailing));
    const int width = r.right - r.left;
    const int events_w = width - label_w - Scaled(8);
    const auto y_of = [&](int64_t ms) {
      return top + static_cast<int>(
                       (ms - layout.window_start_ms) * hour_h / 3600000);
    };
    const COLORREF line = PhiBlendOver(colors.ink, Ground(), 20);
    const int small_h = LineHeight(kSmallText, FW_NORMAL);
    for (int i = 0; i < layout.hours; ++i) {
      const int y = top + i * hour_h;
      RECT rule = {r.left, y, r.right, y + std::max(1, Scaled(1))};
      HBRUSH brush = ::CreateSolidBrush(line);
      ::FillRect(dc, &rule, brush);
      ::DeleteObject(brush);
      RECT label = {r.left + Scaled(kLabelLeading), y + Scaled(1) + Scaled(3),
                    r.left + label_w, y + Scaled(4) + small_h};
      Text(dc, labels[static_cast<size_t>(i)], label, kSmallText, FW_NORMAL,
           colors.label_dim);
    }
    const int column_w = events_w / std::max(1, layout.columns);
    for (const PhiCalendarLayout::Block& block : layout.blocks) {
      const PhiCalendarEvent& event = section.events[block.event];
      const int y0 = y_of(block.start_ms) + Scaled(1);
      const int y1 = y_of(block.end_ms) - Scaled(1);
      const RECT box = {r.left + label_w + block.column * column_w, y0,
                        r.left + label_w + (block.column + 1) * column_w -
                            Scaled(2),
                        y1};
      CalendarBlock hit;
      hit.row = row_index;
      hit.rect = box;
      ::OffsetRect(&hit.rect, 0, scroll_);
      hit.url = event.url;
      hit.name = event.title.empty()
                     ? std::wstring(PhiStr("sitePreview.calendar.noTitle"))
                     : base::UTF8ToWide(event.title);
      const bool hot = hovered_key == static_cast<int>(1000 + calendar_blocks_.size());
      const COLORREF color = HexColor(event.color, colors.accent);
      PhiFillRoundRectAA(dc, box, Scaled(4),
                         PhiBlendOver(color, Ground(), hot ? 82 : 51));
      RECT bar = {box.left, box.top, box.left + Scaled(3), box.bottom};
      const int saved = ::SaveDC(dc);
      ::IntersectClipRect(dc, box.left, box.top, box.right, box.bottom);
      HBRUSH bar_brush = ::CreateSolidBrush(color);
      ::FillRect(dc, &bar, bar_brush);
      ::DeleteObject(bar_brush);
      RECT title = {bar.right + Scaled(5), box.top + Scaled(2),
                    box.right - Scaled(5), box.bottom};
      Text(dc, hit.name, title, kSmallText, FW_SEMIBOLD, colors.label);
      if (box.bottom - box.top >= Scaled(32)) {
        const std::optional<int64_t> start = PhiParseIso8601Ms(event.start);
        const std::optional<int64_t> end = PhiParseIso8601Ms(event.end);
        if (start && end) {
          const std::wstring span =
              PhiFormatDate(*start, PhiDateStyle::kShortTime) + L"–" +
              PhiFormatDate(*end, PhiDateStyle::kShortTime);
          RECT when = {title.left,
                       title.top + LineHeight(kSmallText, FW_SEMIBOLD) +
                           Scaled(1),
                       title.right, box.bottom};
          Text(dc, span, when, kTinyText, FW_NORMAL, colors.label_dim);
        }
      }
      ::RestoreDC(dc, saved);
      calendar_blocks_.push_back(std::move(hit));
    }
    if (now_ms_ >= layout.window_start_ms && now_ms_ <= layout.window_end_ms()) {
      const int y = y_of(now_ms_);
      const int dot = Scaled(8);
      const RECT circle = {r.left + label_w - Scaled(4), y - dot / 2,
                           r.left + label_w - Scaled(4) + dot, y - dot / 2 + dot};
      PhiFillEllipseAA(dc, circle, colors.accent);
      RECT rule = {circle.right - Scaled(1), y - Scaled(1), r.right,
                   y - Scaled(1) + std::max(2, Scaled(2))};
      HBRUSH brush = ::CreateSolidBrush(colors.accent);
      ::FillRect(dc, &rule, brush);
      ::DeleteObject(brush);
    }
    if (calendar_blocks_.size() != last_calendar_hits_) {
      last_calendar_hits_ = calendar_blocks_.size();
      calendar_hits_dirty_ = true;
    }
  }

  // --- Events --------------------------------------------------------------
  void OnHover(int hit, int) override {
    // The + button's name is its tooltip (the Mac's .help); the rows'
    // names are for UI Automation only.
    const bool on_plus =
        hit >= 0 && hits_[static_cast<size_t>(hit)].key == kPlusKey;
    if (on_plus != tooltips_enabled()) {
      EnableTooltips(on_plus);
    }
    Invalidate();
  }

  void OnClick(int hit, POINT) override {
    if (hit < 0) {
      return;
    }
    const int key = hits_[static_cast<size_t>(hit)].key;
    std::string url;
    if (key == kPlusKey) {
      url = create_url_;
    } else if (key >= 1000 && key - 1000 < static_cast<int>(calendar_blocks_.size())) {
      url = calendar_blocks_[static_cast<size_t>(key - 1000)].url;
    } else if (key >= 0 && key < static_cast<int>(rows_.size())) {
      url = rows_[static_cast<size_t>(key)].url;
    }
    if (url.empty()) {
      return;
    }
    // Everything after Close() runs on locals: the card is deleted.
    const PhiSitePreviewTarget target = target_;
    PhiSitePreviewHost* const host = host_;
    owner_->Close();
    host->SitePreviewOpen(target, url);
  }

  void OnWheel(int delta, POINT) override {
    const int step = Scaled(48);
    const int next =
        std::clamp(scroll_ - delta * step / WHEEL_DELTA, 0, MaxScroll());
    if (next == scroll_) {
      return;
    }
    scroll_ = next;
    BuildHits();
    Invalidate();
  }

  void OnTimerFired(UINT_PTR id) override {
    if (id != pointer_timer_.id()) {
      return;
    }
    CheckPointer();
  }

  // Every 100 ms: the row must still be there and the pointer on the row,
  // the card or the path between them, or a button held. Outside for more
  // than 0.3 s closes it.
  void CheckPointer() {
    RECT anchor = {};
    if (!host_->SitePreviewAnchor(target_, &anchor)) {
      owner_->Close();
      return;
    }
    anchor_ = anchor;
    if (!rows_.empty() && rows_.front().kind == Kind::kLoading) {
      Invalidate();  // The spinner turns.
    }
    POINT cursor = {};
    ::GetCursorPos(&cursor);
    if (ButtonsHeld() || HoverRegionContains(cursor)) {
      outside_since_ = 0;
      return;
    }
    const ULONGLONG now = ::GetTickCount64();
    if (!outside_since_) {
      outside_since_ = now;
    } else if (now - outside_since_ > kExitGraceMs) {
      owner_->Close();
    }
  }

  PhiPalette QueryPalette() const override {
    return host_->SitePreviewPalette();
  }

  void OnDpiChanged(UINT) override { Refresh(); }

  void OnNcDestroy() override { owner_->CardGone(this); }

  RAW_PTR_EXCLUSION PhiSitePreviewCard* const owner_;
  RAW_PTR_EXCLUSION PhiSitePreviewHost* const host_;
  PhiSitePreviewTarget target_;
  RECT anchor_ = {};
  std::optional<PhiSitePreview> preview_;
  int64_t now_ms_ = 0;
  std::vector<Row> rows_;
  int content_height_ = 0;
  int scroll_ = 0;
  std::string create_url_;
  std::wstring create_title_;
  std::vector<CalendarBlock> calendar_blocks_;
  size_t last_calendar_hits_ = 0;
  bool calendar_hits_dirty_ = false;
  Timer pointer_timer_;
  ULONGLONG outside_since_ = 0;
};

// ---------------------------------------------------------------------------

PhiSitePreviewCard::PhiSitePreviewCard(PhiSitePreviewHost* host) : host_(host) {}

PhiSitePreviewCard::~PhiSitePreviewCard() {
  StopShowTimer();
  Close();
}

bool PhiSitePreviewCard::presented() const {
  return card_ != nullptr;
}

HWND PhiSitePreviewCard::window() const {
  return card_ ? card_->hwnd() : nullptr;
}

bool PhiSitePreviewCard::Covers(const PhiSitePreviewTarget& target) const {
  return (card_ && target_ == target) || (has_pending_ && pending_ == target);
}

void PhiSitePreviewCard::SetHovering(const PhiSitePreviewTarget* target) {
  if (!target) {
    StopShowTimer();
    has_pending_ = false;
    suppressed_guid_.clear();
    return;
  }
  if (target->guid == suppressed_guid_) {
    return;  // Pressed: nothing until the pointer leaves the row.
  }
  suppressed_guid_.clear();
  if ((card_ && target_ == *target) || (has_pending_ && pending_ == *target)) {
    return;  // A repaint or a rebuild never restarts the delay.
  }
  StopShowTimer();
  pending_ = *target;
  has_pending_ = true;
  // While a card is up (or just closed), the next row takes it over at
  // once, as the tab preview's hand-off does.
  const bool warm = card_ || ::GetTickCount64() < warm_until_;
  show_timer_ = ::SetTimer(nullptr, 0, warm ? 1 : kShowDelayMs, &ShowTimerProc);
  if (show_timer_) {
    ShowTimers()[show_timer_] = this;
  }
}

void PhiSitePreviewCard::Cancel() {
  StopShowTimer();
  if (has_pending_) {
    suppressed_guid_ = pending_.guid;
  } else if (card_) {
    suppressed_guid_ = target_.guid;
  }
  has_pending_ = false;
  warm_until_ = 0;
  Close();
  warm_until_ = 0;
}

void PhiSitePreviewCard::Close() {
  if (!card_) {
    return;
  }
  Card* card = card_;
  if (card->closing_) {
    return;
  }
  card->closing_ = true;
  warm_until_ = ::GetTickCount64() + kWarmGraceMs;
  card->Dismiss();  // WM_NCDESTROY clears card_ and deletes it.
  card_ = nullptr;
}

void PhiSitePreviewCard::Refresh() {
  if (card_) {
    card_->Refresh();
  }
}

// static
void CALLBACK PhiSitePreviewCard::ShowTimerProc(HWND, UINT, UINT_PTR id, DWORD) {
  auto& timers = ShowTimers();
  const auto it = timers.find(id);
  if (it == timers.end()) {
    ::KillTimer(nullptr, id);
    return;
  }
  PhiSitePreviewCard* self = it->second;
  self->StopShowTimer();
  self->Present();
}

void PhiSitePreviewCard::StopShowTimer() {
  if (!show_timer_) {
    return;
  }
  ::KillTimer(nullptr, show_timer_);
  ShowTimers().erase(show_timer_);
  show_timer_ = 0;
}

void PhiSitePreviewCard::Present() {
  if (!has_pending_) {
    return;
  }
  has_pending_ = false;
  const PhiSitePreviewTarget target = pending_;
  RECT anchor = {};
  POINT cursor = {};
  ::GetCursorPos(&cursor);
  if (ButtonsHeld() || !host_->SitePreviewAnchor(target, &anchor) ||
      !::PtInRect(&anchor, cursor)) {
    return;
  }
  // Another row's card hands over to this one.
  Close();
  Card* card = new Card(this, host_);
  card->DeleteWhenDestroyed();
  card_ = card;
  target_ = target;
  if (!card->Open(target, anchor)) {
    if (card->alive()) {
      card->Destroy();
    } else {
      delete card;
    }
    card_ = nullptr;
    return;
  }
  host_->SitePreviewPresentationChanged();
}

void PhiSitePreviewCard::CardGone(Card* card) {
  if (card_ == card) {
    card_ = nullptr;
  }
  if (!card_) {
    host_->SitePreviewPresentationChanged();
  }
}

}  // namespace phi_client
