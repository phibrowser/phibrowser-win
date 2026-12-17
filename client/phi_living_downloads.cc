// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_living_downloads.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <string_view>
#include <utility>

#include "base/auto_reset.h"
#include "base/json/json_writer.h"
#include "base/no_destructor.h"
#include "base/strings/utf_string_conversions.h"
#include "base/values.h"
#include "chrome/browser/phinomenon/phi_framework/phi_framework_api.h"
#include "client/phi_dwrite.h"
#include "client/phi_i18n.h"
#include "client/phi_popover.h"
#include "client/phi_util.h"

namespace phi_client {

namespace {

// LivingDownloadItemView's metrics, DIP: 12 padding all round, a 40 icon,
// 12 between icon, text and actions; 13 medium name over an 11 line; the
// ring is the 32 actionButtonSize; the plain buttons 28 with 4 between.
constexpr int kPad = 12;
constexpr int kIcon = 40;
constexpr int kGap = 12;
constexpr int kRing = 32;
constexpr int kButton = 28;
constexpr int kButtonGap = 4;
constexpr int kButtonRadius = 6;
constexpr int kNameSize = 13;
constexpr int kSubSize = 11;
constexpr int kGlyphSize = 12;
constexpr int kRingGlyphSize = 10;
// CircularProgressButton's lineWidth 2.5, at DIP.
constexpr double kRingLine = 2.5;

// MDL2: Cancel (✕), Link, OpenFolderHorizontal, Refresh, Accept, Delete.
constexpr wchar_t kGlyphClose = 0xE711;
constexpr wchar_t kGlyphLink = 0xE71B;
constexpr wchar_t kGlyphFolder = 0xE838;
constexpr wchar_t kGlyphRetry = 0xE72C;
constexpr wchar_t kGlyphKeep = 0xE73E;
constexpr wchar_t kGlyphDiscard = 0xE74D;

// The Mac's orange for a paused ring and a warning, its red for a block.
constexpr PhiColor kOrange = PhiRgb(0xF0, 0x8A, 0x00);
constexpr PhiColor kRed = PhiRgb(0xE0, 0x3E, 0x36);

enum HitKey { kHitBody = 1, kHitAction = 100 };

struct CardAction {
  const char* verb;  // Act()'s verb: a framework verb, "copy", "dismiss",
                     // "discard".
  wchar_t glyph;
  const char* name_key;
};

// LivingDownloadItemView.actionArea, per state (the ring is not here: a
// running, normal download's ✕ is drawn inside it).
std::vector<CardAction> ActionsFor(const PhiDownloadRow& row) {
  if (row.danger == "scanning") {
    return {{"cancel", kGlyphDiscard,
             "downloads.livingItem.safetyScan.cancelButtonTooltip"}};
  }
  if (row.danger == "warning") {
    return {{"keep", kGlyphKeep,
             "downloads.livingItem.safetyWarning.keepButtonTooltip"},
            {"discard", kGlyphDiscard,
             "downloads.livingItem.safetyWarning.discardButtonTooltip"}};
  }
  if (row.danger == "blocked" || row.danger == "policyBlocked") {
    return {{"discard", kGlyphDiscard,
             "downloads.livingItem.blocked.discardButtonTooltip"}};
  }
  if (row.state == "in_progress") {
    return {{"cancel", kGlyphClose, "downloads.item.cancelButtonTooltip"}};
  }
  if (row.state == "complete") {
    return {{"copy", kGlyphLink, "downloads.livingItem.copyLinkButtonTooltip"},
            {"show", kGlyphFolder, "downloads.item.showInFolderButtonTooltip"},
            {"dismiss", kGlyphClose,
             "downloads.livingItem.completed.dismissButtonTooltip"}};
  }
  if (row.state == "interrupted") {
    return {{"resume", kGlyphRetry, "downloads.livingItem.retryButtonTooltip"},
            {"dismiss", kGlyphClose,
             "downloads.livingItem.interrupted.dismissButtonTooltip"}};
  }
  return {{"dismiss", kGlyphClose,
           "downloads.livingItem.cancelled.dismissButtonTooltip"}};
}

bool Ends(const PhiDownloadRow& row) {
  return row.state != "in_progress";
}

double Progress(const PhiDownloadRow& row) {
  return row.total > 0 ? std::clamp(row.received / row.total, 0.0, 1.0) : 0.0;
}

std::map<UINT_PTR, PhiLivingDownloads*>& Ticks() {
  static base::NoDestructor<std::map<UINT_PTR, PhiLivingDownloads*>> ticks;
  return *ticks;
}

// The ring's arc, clockwise from twelve o'clock over `fraction` of the
// circle, `line` px wide and hugging the inside of a `size` px square:
// premultiplied BGRA, 4 x 4 samples a pixel.
std::vector<unsigned char> ArcPixels(int size,
                                     double line,
                                     double fraction,
                                     PhiColor ink) {
  std::vector<unsigned char> out(static_cast<size_t>(size) * size * 4, 0);
  const double c = size / 2.0;
  const double outer = c;
  const double inner = c - line;
  const double sweep = fraction * 2 * std::numbers::pi;
  for (int y = 0; y < size; ++y) {
    for (int x = 0; x < size; ++x) {
      int hits = 0;
      for (int sy = 0; sy < 4; ++sy) {
        for (int sx = 0; sx < 4; ++sx) {
          const double px = x + (sx + 0.5) / 4 - c;
          const double py = y + (sy + 0.5) / 4 - c;
          const double r = std::sqrt(px * px + py * py);
          if (r > outer || r < inner) {
            continue;
          }
          double a = std::atan2(px, -py);  // 0 at twelve, clockwise.
          if (a < 0) {
            a += 2 * std::numbers::pi;
          }
          if (a <= sweep) {
            ++hits;
          }
        }
      }
      if (!hits) {
        continue;
      }
      const int alpha = hits * 255 / 16;
      unsigned char* p = &out[(static_cast<size_t>(y) * size + x) * 4];
      p[0] = static_cast<unsigned char>(GetBValue(ink) * alpha / 255);
      p[1] = static_cast<unsigned char>(GetGValue(ink) * alpha / 255);
      p[2] = static_cast<unsigned char>(GetRValue(ink) * alpha / 255);
      p[3] = static_cast<unsigned char>(alpha);
    }
  }
  return out;
}

}  // namespace

// One card: a non-activating owned popover in the stack.
class PhiLivingDownloadCard : public PhiPopover {
 public:
  PhiLivingDownloadCard(PhiLivingDownloads* owner, int id)
      : manager_(owner), id_(id) {}
  ~PhiLivingDownloadCard() override = default;

  bool Open(HWND owner, const PhiPalette& palette) {
    ClassSpec spec;
    spec.name = L"PhiLivingDownload";
    Options options;
    options.activate = false;
    options.foreground = false;
    options.dismiss_on_inactive = false;
    options.dismiss_on_escape = false;
    options.pop_in = false;
    Placement placement;
    placement.side = PhiPopoverSide::kExplicit;
    placement.clamp = false;
    if (!CreatePopover(spec, owner, SIZE{1, 1}, placement, options)) {
      return false;
    }
    SetPalette(palette);
    EnableTooltips(true);
    return true;
  }

  void Render(const PhiDownloadRow& row) {
    const bool relayout = row.state != row_.state ||
                          row.danger != row_.danger || row.name != row_.name ||
                          row.paused != row_.paused || hits().empty();
    row_ = row;
    if (relayout) {
      Layout();
      // The new hit list starts with nothing hovered: let the pointer that
      // is still there find its button again.
      POINT pt = {};
      RECT rc = {};
      if (::GetCursorPos(&pt) && ::ScreenToClient(hwnd(), &pt) &&
          ::GetClientRect(hwnd(), &rc) && ::PtInRect(&rc, pt)) {
        ::PostMessageW(hwnd(), WM_MOUSEMOVE, 0, MAKELPARAM(pt.x, pt.y));
      }
    }
    Invalidate();
  }

  SIZE size() const { return size_; }

  // Puts the card's top-left at `x`, `y` (screen) and shows it.
  void PlaceAt(LONG x, LONG y) {
    Placement placement;
    placement.side = PhiPopoverSide::kExplicit;
    placement.clamp = false;
    placement.anchor = {x, y, x, y};
    Reposition(placement, size_);
    if (!::IsWindowVisible(hwnd())) {
      Show();
    }
  }

  void Hide() {
    if (alive()) {
      ::ShowWindow(hwnd(), SW_HIDE);
    }
    if (pointer_in_) {  // A hidden window gets no leave.
      pointer_in_ = false;
      manager_->SetHovered(id_, false);
    }
  }

  // The buttons, for the layout verb: verb and card-client rect.
  void ButtonsJson(base::ListValue& out) const {
    for (const PhiHit& hit : hits()) {
      if (hit.key < kHitAction) {
        continue;
      }
      const size_t index = static_cast<size_t>(hit.key - kHitAction);
      if (index >= actions_.size()) {
        continue;
      }
      base::DictValue button;
      button.Set("verb", actions_[index].verb);
      button.Set("name", base::WideToUTF8(hit.name));
      button.Set("x", static_cast<int>(hit.bounds.left));
      button.Set("y", static_cast<int>(hit.bounds.top));
      button.Set("width", static_cast<int>(hit.bounds.right - hit.bounds.left));
      button.Set("height",
                 static_cast<int>(hit.bounds.bottom - hit.bounds.top));
      out.Append(std::move(button));
    }
  }

 protected:
  void Paint(HDC dc, const RECT&) override {
    const PhiPalette& p = palette();
    RECT rc = {};
    ::GetClientRect(hwnd(), &rc);
    HBRUSH ground = ::CreateSolidBrush(p.flyout);
    ::FillRect(dc, &rc, ground);
    ::DeleteObject(ground);
    ::SetBkMode(dc, TRANSPARENT);

    icons_.Draw(dc, icon_rect_, row_.path.empty() ? row_.name : row_.path,
                Scaled(kIcon));

    HGDIOBJ old = ::SelectObject(dc, fonts().Get(kNameSize, FW_MEDIUM));
    ::SetTextColor(dc, p.label);
    RECT name = name_rect_;
    const std::wstring& title = row_.name.empty() ? row_.url : row_.name;
    ::DrawTextW(dc, title.c_str(), -1, &name,
                DT_LEFT | DT_BOTTOM | DT_SINGLELINE | DT_PATH_ELLIPSIS |
                    DT_NOPREFIX);

    ::SelectObject(dc, fonts().Get(kSubSize, FW_NORMAL));
    RECT sub = sub_rect_;
    if (row_.danger != "normal") {
      const char* key = PhiDownloadStatusKey(row_);
      ::SetTextColor(dc, row_.danger == "warning" || row_.danger == "scanning"
                             ? kOrange
                             : kRed);
      ::DrawTextW(dc, key ? PhiStr(key) : L"", -1, &sub,
                  DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS |
                      DT_NOPREFIX);
    } else if (!row_.host.empty()) {  // A data: or blob: download has none.
      ::SetTextColor(dc, p.label_dim);
      const std::wstring from =
          PhiStrF("downloads.item.sourceHostLabel", {row_.host});
      ::DrawTextW(dc, from.c_str(), -1, &sub,
                  DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS |
                      DT_NOPREFIX);
    }

    const bool ring = row_.state == "in_progress" && row_.danger == "normal";
    for (const PhiHit& hit : hits()) {
      if (hit.key < kHitAction) {
        continue;
      }
      const size_t index = static_cast<size_t>(hit.key - kHitAction);
      const RECT box = PhiToRect(hit.bounds);
      const bool hot = hovered() >= 0 && &hits()[hovered()] == &hit;
      if (ring) {
        PaintRing(dc, box, hot);
      } else if (hot) {
        PhiFillRoundRectAA(dc, box, Scaled(kButtonRadius), p.hover_strong);
      }
      ::SelectObject(dc, fonts().Get(PhiFontDesc{
                             ring ? kRingGlyphSize : kGlyphSize, FW_NORMAL,
                             L"Segoe MDL2 Assets"}));
      ::SetTextColor(dc, hot ? p.label : p.label_dim);
      wchar_t glyph[2] = {actions_[index].glyph, 0};
      RECT g = box;
      PhiDrawTextAA(dc, glyph, 1, &g,
                    DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    ::SelectObject(dc, old);

    if (!dwm_rounded()) {
      HPEN pen = ::CreatePen(PS_SOLID, 1, p.border);
      HGDIOBJ old_pen = ::SelectObject(dc, pen);
      HGDIOBJ old_brush = ::SelectObject(dc, ::GetStockObject(NULL_BRUSH));
      ::Rectangle(dc, rc.left, rc.top, rc.right, rc.bottom);
      ::SelectObject(dc, old_brush);
      ::SelectObject(dc, old_pen);
      ::DeleteObject(pen);
    }
  }

  // The pointer on the card, whole: tracked from the raw messages, because
  // a relayout (the download finishing) clears the hit list and with it
  // the base's hover, and the leave that follows would then never reach
  // OnHover. The base still sees every message.
  LRESULT OnMessage(UINT message,
                    WPARAM wparam,
                    LPARAM lparam,
                    bool* handled) override {
    if (message == WM_MOUSEMOVE && !pointer_in_) {
      pointer_in_ = true;
      manager_->SetHovered(id_, true);
    } else if (message == WM_MOUSELEAVE && pointer_in_) {
      pointer_in_ = false;
      manager_->SetHovered(id_, false);
    }
    return PhiPopover::OnMessage(message, wparam, lparam, handled);
  }

  void OnClick(int hit, POINT pt) override {
    if (hit < 0 || hit >= static_cast<int>(hits().size())) {
      return;
    }
    const int key = hits()[hit].key;
    if (key >= kHitAction) {
      const size_t index = static_cast<size_t>(key - kHitAction);
      if (index < actions_.size()) {
        manager_->Act(id_, actions_[index].verb);  // May remove this card.
      }
      return;
    }
    // LivingDownloadItemView's onTapGesture(count: 2): open a finished,
    // safe file.
    const ULONGLONG now = ::GetTickCount64();
    const bool second =
        now - last_click_ <= ::GetDoubleClickTime() &&
        std::abs(pt.x - last_click_pt_.x) <= ::GetSystemMetrics(SM_CXDOUBLECLK) &&
        std::abs(pt.y - last_click_pt_.y) <= ::GetSystemMetrics(SM_CYDOUBLECLK);
    last_click_ = second ? 0 : now;
    last_click_pt_ = pt;
    if (second && PhiDownloadCanOpen(row_)) {
      manager_->Act(id_, "open");
    }
  }

  void OnDpiChanged(UINT) override {
    icons_.Clear();
    Layout();
    manager_->Place();
  }

  PhiPalette QueryPalette() const override { return manager_->Palette(); }

 private:
  void PaintRing(HDC dc, const RECT& box, bool hot) {
    const PhiPalette& p = palette();
    const PhiColor ink = row_.paused ? kOrange : p.accent;
    const int size = box.right - box.left;
    const double line = kRingLine * dpi() / 96.0;
    if (hot) {
      PhiFillEllipseAA(dc, box, p.hover_strong);
    }
    PhiStrokeEllipseAA(dc, box, PhiBlend(ink, p.flyout, 38),
                       std::max(1, static_cast<int>(std::lround(line))));
    const double fraction = Progress(row_);
    if (fraction > 0) {
      const std::vector<unsigned char> arc =
          ArcPixels(size, line, fraction, ink);
      PhiBlendBgra(dc, box, arc.data(), size, size);
    }
  }

  // Measures the card at the window's dpi and rebuilds the hit list.
  void Layout() {
    actions_ = ActionsFor(row_);
    const bool ring = row_.state == "in_progress" && row_.danger == "normal";
    const int width = Scaled(PhiLivingDownloads::kCardWidth);
    const int pad = Scaled(kPad);
    const int height = pad * 2 + Scaled(kIcon);
    const int mid = height / 2;
    icon_rect_ = {pad, pad, pad + Scaled(kIcon), pad + Scaled(kIcon)};

    ClearHits();
    AddHit(RECT{0, 0, width, height}, kHitBody,
           row_.name.empty() ? row_.url : row_.name, PhiHitRole::kListItem);
    int right = width - pad;
    std::vector<RECT> boxes(actions_.size());
    for (size_t i = actions_.size(); i-- > 0;) {
      const int side = Scaled(ring ? kRing : kButton);
      boxes[i] = {right - side, mid - side / 2, right, mid - side / 2 + side};
      right -= side + Scaled(kButtonGap);
    }
    for (size_t i = 0; i < actions_.size(); ++i) {
      AddHit(boxes[i], kHitAction + static_cast<int>(i),
             PhiStr(actions_[i].name_key), PhiHitRole::kButton);
    }
    const int text_left = icon_rect_.right + Scaled(kGap);
    const int text_right =
        (actions_.empty() ? width - pad : boxes.front().left - Scaled(kGap));
    name_rect_ = {text_left, pad, text_right, mid - Scaled(2)};
    sub_rect_ = {text_left, mid + Scaled(2), text_right, height - pad};
    size_ = {width, height};
  }

  // Back-pointer to the stack that owns this card and outlives it.
  RAW_PTR_EXCLUSION PhiLivingDownloads* manager_;
  int id_;
  PhiDownloadRow row_;
  std::vector<CardAction> actions_;
  PhiDownloadIconCache icons_;
  RECT icon_rect_ = {};
  RECT name_rect_ = {};
  RECT sub_rect_ = {};
  SIZE size_ = {1, 1};
  bool pointer_in_ = false;
  ULONGLONG last_click_ = 0;
  POINT last_click_pt_ = {};
};

PhiLivingDownloads::PhiLivingDownloads(HWND owner,
                                       phi_framework::PhiFramework* framework,
                                       PaletteProvider palette,
                                       ContentProvider content)
    : owner_(owner),
      framework_(framework),
      palette_(std::move(palette)),
      content_(std::move(content)) {}

PhiLivingDownloads::~PhiLivingDownloads() {
  if (tick_) {
    ::KillTimer(nullptr, tick_);
    Ticks().erase(tick_);
  }
  for (Item& item : items_) {
    if (item.card && item.card->alive()) {
      item.card->Destroy();
    }
  }
  for (auto& card : graveyard_) {
    if (card->alive()) {
      card->Destroy();
    }
  }
}

PhiPalette PhiLivingDownloads::Palette() const {
  return palette_ ? palette_() : PhiPalette();
}

void PhiLivingDownloads::Update(int64_t source,
                                const std::vector<PhiDownloadRow>& rows) {
  hidden_ = false;
  if (!seeded_ || source != source_) {
    // LivingDownloadsManager listens to one profile's downloads; a window
    // that moves to a Space on another profile starts over from that
    // profile's newest id, and keeps the cards it can still find there.
    max_id_ = -1;
    for (const PhiDownloadRow& row : rows) {
      max_id_ = std::max(max_id_, row.id);
    }
    std::erase_if(items_, [&](Item& item) {
      const bool kept =
          std::any_of(rows.begin(), rows.end(), [&](const PhiDownloadRow& r) {
            return r.id == item.row.id && r.url == item.row.url;
          });
      if (!kept && item.card) {
        item.card->Hide();
        graveyard_.push_back(std::move(item.card));
      }
      return !kept;
    });
    source_ = source;
    seeded_ = true;
  }
  // New downloads, oldest first: each one's card goes at the bottom.
  std::vector<const PhiDownloadRow*> fresh;
  for (const PhiDownloadRow& row : rows) {
    if (row.id > max_id_) {
      fresh.push_back(&row);
    }
  }
  std::sort(fresh.begin(), fresh.end(),
            [](const PhiDownloadRow* a, const PhiDownloadRow* b) {
              return a->id < b->id;
            });
  for (const PhiDownloadRow* row : fresh) {
    max_id_ = std::max(max_id_, row->id);
    Item item;
    item.row = *row;
    items_.push_back(std::move(item));
  }
  // Fresh data for the rest; a download gone from the list (removed from
  // history) takes its card with it (the Mac's .removed / .destroyed).
  std::erase_if(items_, [&](Item& item) {
    const auto it =
        std::find_if(rows.begin(), rows.end(),
                     [&](const PhiDownloadRow& r) { return r.id == item.row.id; });
    if (it == rows.end()) {
      if (item.card) {
        item.card->Hide();
        graveyard_.push_back(std::move(item.card));
      }
      return true;
    }
    item.row = *it;
    return false;
  });
  for (Item& item : items_) {
    ArmDismiss(item);
  }
  ExpireDue();
}

// static
void PhiLivingDownloads::ArmDismiss(Item& item) {
  // LivingDownloadItem: the timer runs once the download has ended with a
  // normal safety state and the pointer is not on the card; a warning or a
  // hover holds it, and leaving starts the whole duration again.
  if (Ends(item.row) && item.row.danger == "normal" && !item.hovered) {
    if (!item.dismiss_at) {
      item.dismiss_at = ::GetTickCount64() + kDismissMs;
    }
  } else {
    item.dismiss_at = 0;
  }
}

void PhiLivingDownloads::ExpireDue() {
  if (!in_card_call_) {
    // The window goes before the object: ~PhiWindow leaves its HWND alive,
    // and a hidden card still gets messages (the WM_MOUSELEAVE its hide
    // posts, a theme or settings broadcast). PhiWindow::Thunk would hand
    // those to the freed card: a CFG fail-fast, 0xc0000409 / 0xa, seen on
    // gmk right after Dismiss and Cancel (three dumps on 2026-12-17).
    for (auto& card : graveyard_) {
      if (card->alive()) {
        card->Destroy();
      }
    }
    graveyard_.clear();
  }
  const ULONGLONG now = ::GetTickCount64();
  std::erase_if(items_, [&](Item& item) {
    if (!item.dismiss_at || now < item.dismiss_at) {
      return false;
    }
    if (item.card) {
      item.card->Hide();
      graveyard_.push_back(std::move(item.card));
    }
    return true;
  });
  Present();
  ArmTick();
}

void PhiLivingDownloads::ArmTick() {
  const bool want = !items_.empty() || !graveyard_.empty();
  if (want && !tick_) {
    tick_ = ::SetTimer(nullptr, 0, kTickMs, &PhiLivingDownloads::TickProc);
    if (tick_) {
      Ticks()[tick_] = this;
    }
  } else if (!want && tick_) {
    ::KillTimer(nullptr, tick_);
    Ticks().erase(tick_);
    tick_ = 0;
  }
}

// static
void CALLBACK PhiLivingDownloads::TickProc(HWND, UINT, UINT_PTR id, DWORD) {
  const auto it = Ticks().find(id);
  if (it != Ticks().end()) {
    it->second->ExpireDue();
  }
}

void PhiLivingDownloads::Present() {
  if (hidden_ || !owner_ || !::IsWindow(owner_)) {
    return;
  }
  for (Item& item : items_) {
    if (!item.card) {
      item.card = std::make_unique<PhiLivingDownloadCard>(this, item.row.id);
      if (!item.card->Open(owner_, Palette())) {
        item.card.reset();
        continue;
      }
    }
    item.card->Render(item.row);
  }
  Place();
}

void PhiLivingDownloads::Place() {
  if (hidden_) {
    return;
  }
  const RECT content = content_ ? content_() : RECT{};
  if (content.right <= content.left || content.bottom <= content.top) {
    for (Item& item : items_) {
      if (item.card) {
        item.card->Hide();
      }
    }
    return;
  }
  // Bottom-trailing, newest at the bottom: lay the stack out upwards from
  // the last card.
  LONG bottom = content.bottom;
  bool first = true;
  for (auto it = items_.rbegin(); it != items_.rend(); ++it) {
    PhiLivingDownloadCard* card = it->card.get();
    if (!card || !card->alive()) {
      continue;
    }
    const SIZE size = card->size();
    bottom -= first ? card->Scaled(kEdgeInset) : card->Scaled(kSpacing);
    first = false;
    const LONG x = content.right - card->Scaled(kEdgeInset) - size.cx;
    const LONG y = bottom - size.cy;
    card->PlaceAt(x, y);
    bottom = y;
  }
}

void PhiLivingDownloads::HideAll() {
  hidden_ = true;
  for (Item& item : items_) {
    if (item.card) {
      item.card->Hide();
    }
  }
}

void PhiLivingDownloads::SetHovered(int id, bool hovered) {
  for (Item& item : items_) {
    if (item.row.id == id) {
      item.hovered = hovered;
      ArmDismiss(item);
    }
  }
}

void PhiLivingDownloads::Remove(int id) {
  std::erase_if(items_, [&](Item& item) {
    if (item.row.id != id) {
      return false;
    }
    if (item.card) {
      item.card->Hide();
      graveyard_.push_back(std::move(item.card));
    }
    return true;
  });
  Place();
  ArmTick();
}

void PhiLivingDownloads::Act(int id, const std::string& verb) {
  const auto it = std::find_if(items_.begin(), items_.end(),
                               [&](const Item& item) { return item.row.id == id; });
  if (it == items_.end()) {
    return;
  }
  const PhiDownloadRow row = it->row;
  const base::AutoReset<bool> in_call(&in_card_call_, true);
  if (verb == "dismiss") {
    Remove(id);
    return;
  }
  if (verb == "copy") {
    PhiCopyTextToClipboard(owner_, row.url);
    return;
  }
  if (!framework_) {
    return;
  }
  // LivingDownloadsManager: cancel and discard also take the card away;
  // discard is the framework's "remove" (cancel, delete the file, drop the
  // entry), as in the popover.
  const char* framework_verb = verb == "discard" ? "remove" : verb.c_str();
  framework_->DownloadAction(source_, static_cast<uint32_t>(row.id),
                             framework_verb);
  if (verb == "cancel" || verb == "discard") {
    Remove(id);
  }
}

std::string PhiLivingDownloads::StateJson() const {
  base::ListValue cards;
  const ULONGLONG now = ::GetTickCount64();
  for (const Item& item : items_) {
    base::DictValue card;
    card.Set("id", item.row.id);
    card.Set("state", item.row.state);
    card.Set("danger", item.row.danger);
    card.Set("name", base::WideToUTF8(item.row.name));
    card.Set("hovered", item.hovered);
    card.Set("dismissInMs",
             item.dismiss_at
                 ? static_cast<int>(item.dismiss_at > now ? item.dismiss_at - now
                                                          : 0)
                 : -1);
    const bool shown = item.card && item.card->alive() &&
                       ::IsWindowVisible(item.card->hwnd());
    card.Set("visible", shown);
    if (item.card && item.card->alive()) {
      card.Set("hwnd", static_cast<double>(
                           reinterpret_cast<uintptr_t>(item.card->hwnd())));
      RECT r = {};
      ::GetWindowRect(item.card->hwnd(), &r);
      base::DictValue rect;
      rect.Set("x", static_cast<int>(r.left));
      rect.Set("y", static_cast<int>(r.top));
      rect.Set("width", static_cast<int>(r.right - r.left));
      rect.Set("height", static_cast<int>(r.bottom - r.top));
      card.Set("rect", std::move(rect));
      base::ListValue buttons;
      item.card->ButtonsJson(buttons);
      card.Set("buttons", std::move(buttons));
    }
    cards.Append(std::move(card));
  }
  std::string json;
  base::JSONWriter::Write(cards, &json);
  return json;
}

}  // namespace phi_client
