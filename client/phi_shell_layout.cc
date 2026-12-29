// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_shell_layout.h"

#include <algorithm>

namespace phi_client {

using namespace shell_metrics;  // The metric names, unqualified.

SidebarRect CreateSpaceSidebarRect(const SidebarRect& sidebar, int body_top) {
  if (sidebar.empty()) return {};
  const int top = std::clamp(body_top, sidebar.top, sidebar.bottom);
  return {sidebar.left, top, sidebar.right, sidebar.bottom};
}

const char* PhiLayoutModeName(PhiLayoutMode mode) {
  switch (mode) {
    case PhiLayoutMode::kBalanced:
      return "balanced";
    case PhiLayoutMode::kComfortable:
      return "comfortable";
    case PhiLayoutMode::kPerformance:
      break;
  }
  return "performance";
}

bool PhiLayoutModeFromName(const std::string& name, PhiLayoutMode* out) {
  if (name == "performance") {
    *out = PhiLayoutMode::kPerformance;
  } else if (name == "balanced") {
    *out = PhiLayoutMode::kBalanced;
  } else if (name == "comfortable") {
    *out = PhiLayoutMode::kComfortable;
  } else {
    return false;
  }
  return true;
}

int ShellScaled(int design_units, int dpi) {
  // MulDiv's rounding (to nearest, halves away from zero), so the host test
  // and the box agree on every odd DPI.
  const long long n = static_cast<long long>(design_units) * dpi;
  return static_cast<int>(n >= 0 ? (n + 48) / 96 : (n - 48) / 96);
}

bool PerformanceExtensionsInShelf(int field_width_dip, int pinned_count) {
  if (pinned_count <= 0) {
    return false;
  }
  // The trailing stack place_omnibox lays out, from the field's right end:
  // the Extensions button kFieldSlotInset in, the icons 2 dip before it and
  // 2 apart, the three hover-only slots 2 before them and 2 apart.
  const int icons = pinned_count * kFieldSlot + (pinned_count - 1) * 2;
  const int trailing = kFieldSlotInset + kFieldSlot + 2 + icons + 2 +
                       3 * kFieldSlot + 2 * 2;
  const int text = field_width_dip - trailing - kFieldTextInset;
  return text < kFieldMinTextBesideExtensions;
}

ShellLayout ComputeShellLayout(const ShellLayoutInputs& in) {
  const auto scaled = [&](int design) { return ShellScaled(design, in.dpi); };
  ShellLayout out;
  out.mode = in.mode;
  const bool performance = out.mode == PhiLayoutMode::kPerformance;
  const bool horizontal = out.mode == PhiLayoutMode::kComfortable;
  out.chip_size = kSpaceChip;
  out.client = {0, 0, in.client_width, in.client_height};
  // Carried on EVERY path: the strip reads this flag to decide whether it
  // lays out a pip at all.
  out.spaces_switch = in.spaces_switch;
  if (in.content_fullscreen) {
    // Content fullscreen: the hosted child owns every pixel of the shell;
    // every chrome rect stays empty.
    out.content = out.client;
    return out;
  }
  const int w = in.client_width;
  const int h = in.client_height;
  const int sidebar = scaled(in.sidebar_dip);
  const bool hide_sidebar = in.sidebar_hidden;
  // Performance's pinned icons leave the field for the sidebar shelf, all
  // together, once they would squeeze its text (PHI-2357). The field is the
  // sidebar less its edge insets, docked or on the floating panel.
  const bool ext_in_shelf =
      performance && !hide_sidebar &&
      PerformanceExtensionsInShelf(
          in.sidebar_dip - 2 * kEdgeInset,
          std::max(in.ext_pinned_count, in.field_ext_count));
  out.ext_in_shelf = ext_in_shelf;
  const int inset = scaled(kEdgeInset);
  const int btn = scaled(kNavButton);
  const int btn_gap = scaled(kNavGroupSpacing);
  const int cap = scaled(kCaptionButtonWidth);
  // The page margin (GitHub #13): the card stands `margin` in from the
  // window's edges. The vertical layout's rows stand on it too — the pane's
  // address row and the sidebar's header row share one line — while
  // comfortable's tab strip keeps the window's top edge and only the card
  // under it (toolbar and page) is inset.
  const int margin = in.page_margin_dip > 0 ? scaled(in.page_margin_dip) : 0;
  out.page_margin = margin;
  const int row_top = horizontal ? 0 : margin;
  const int card_right = w - margin;

  // The caption row: the vertical layout's address row (44) or the
  // horizontal layout's strip row (40). Its trailing end holds minimize /
  // maximize / close, square, at the window's top-right corner (the card's,
  // with a page margin in the vertical layout).
  const int tb = scaled(horizontal ? kStripRowHeight + in.row_growth_dip
                                   : kAddressRowHeight);
  out.title_bar = {0, 0, w, row_top + tb};
  // Performance's window buttons live in a drawer at the window's top-right
  // corner (PHI-2238): only its lip shows over the page until the pointer
  // reaches it. The sidebar keeps its rows where they were.
  const int caption_row = scaled(kPerformanceCaptionRowHeight);
  const int sidebar_top = row_top;
  const int cap_right = horizontal ? w : card_right;
  out.caption_close = {cap_right - cap, row_top, cap_right, row_top + tb};
  out.caption_max = {cap_right - 2 * cap, row_top, cap_right - cap,
                     row_top + tb};
  out.caption_min = {cap_right - 3 * cap, row_top, cap_right - 2 * cap,
                     row_top + tb};

  // A 32 dip control centred on `mid`, its right edge at `right`.
  const auto control_r = [&](int right, int mid) {
    return SidebarRect{right - btn, mid - btn / 2, right, mid + btn / 2};
  };
  const auto control_l = [&](int left, int mid) {
    return SidebarRect{left, mid - btn / 2, left + btn, mid + btn / 2};
  };
  // The seam between the row's last control and the caption buttons,
  // centred in kBandTrailingGap on the control's own line.
  const auto place_band_divider = [&](const SidebarRect& last) {
    const int mid = (last.top + last.bottom) / 2;
    const int half = scaled(kBandDividerHeight) / 2;
    const int x = (last.right + out.caption_min.left) / 2;
    out.band_divider = {x, mid - half, x + scaled(1), mid + half};
  };
  // The tool cluster, built right-to-left from `right` on `mid`: ⋯ app
  // menu · Extensions · the pinned-extension slots. No Downloads button
  // (Jixiang, 2026-09-20): downloads live in the sidebar's bottom bar, the
  // app menu and Ctrl+J. Returns the cluster's left edge.
  // With the navigation at the top (balanced, comfortable) the Chat capsule
  // trails the cluster, the Mac's HeaderTrailingArea; performance keeps it
  // in the sidebar's bottom bar (the Mac's SidebarBottomBar).
  const bool chat_shown = in.ai_enabled || in.chat_button;
  // Comfortable's toolbar honours its own Chat switch (the Mac's
  // showsTopBarChat); balanced's address row keeps the capsule regardless.
  const bool cluster_chat = chat_shown && (!horizontal || in.top_bar_chat);
  // Pinned-extension slots: how many of `in.field_ext_count`, `slot` wide
  // and `gap` apart, fit in `room` px. The first ones stay; the last pinned
  // goes first (the Mac's HeaderTrailingArea.widthFit).
  const auto ext_fit = [&](int room, int slot, int gap) {
    int n = 0;
    while (n < in.field_ext_count && (n + 1) * slot + n * gap <= room) {
      ++n;
    }
    return n;
  };
  const auto place_cluster = [&](int right, int mid, int ext_count) {
    out.field_ext_strip = SidebarRect{};
    out.field_ext_shown = 0;
    if (cluster_chat) {
      const int pill_h = scaled(kPillHeight);
      out.chat = {right - scaled(in.chat_width_dip), mid - pill_h / 2, right,
                  mid + pill_h / 2};
      right = out.chat.left - scaled(kGroupGap);
    }
    out.app_menu = control_r(right, mid);
    out.extensions = control_r(out.app_menu.left - btn_gap, mid);
    int left = out.extensions.left;
    if (ext_count > 0) {
      const int slot = scaled(kExtSlot);
      const int gap = scaled(kExtSlotGap);
      const int strip_w = ext_count * slot + (ext_count - 1) * gap;
      out.field_ext_strip = {left - btn_gap - strip_w, mid - slot / 2,
                             left - btn_gap, mid + slot / 2};
      out.field_ext_shown = ext_count;
      out.field_ext_slot = slot;
      out.field_ext_gap = gap;
      left = out.field_ext_strip.left;
    }
    return left;
  };
  // The omnibox text's floor in the top-row layouts: below it the pinned
  // slots give way, last first (the Mac's minimumAddressTextWidth rule).
  const int min_field = scaled(kFieldTextInset + kFieldMinText + 3 * kFieldSlot +
                               2 * 2 + 2 * kFieldSlotInset + 8);
  // The cluster from `right`, with as many pinned slots as leave the field
  // (from `field_left`) its floor — but never fewer than one: the first
  // pinned icon stays even where the field then dips under its floor
  // (Comfortable's narrowest window; Balanced's minimum width keeps room
  // for it), so pinning never leaves the row with nothing to show for it.
  // Returns the cluster's left edge.
  const auto place_cluster_fitting = [&](int right, int mid, int field_left) {
    const int bare_left = place_cluster(right, mid, 0);
    // The strip ends btn_gap before the Extensions button and the field
    // kGroupGap before the strip.
    const int room =
        bare_left - btn_gap - scaled(kGroupGap) - field_left - min_field;
    const int n = std::max(ext_fit(room, scaled(kExtSlot), scaled(kExtSlotGap)),
                           std::min(in.field_ext_count, 1));
    return n > 0 ? place_cluster(right, mid, n) : bare_left;
  };
  // The omnibox between `left` and `right` on `mid`, with its in-field
  // slots: the site-info slot leading; Reader (when offered), Copy link and
  // the site menu trailing, in the Mac's order.
  const auto place_omnibox = [&](int left, int right, int mid) {
    // The field grows with the text size, up to the row it stands in.
    const int field_h =
        std::min(scaled(kOmniboxHeight + in.row_growth_dip),
                 tb - scaled(4));
    out.url_field = {left, mid - field_h / 2, right, mid + field_h / 2};
    const int slot = scaled(kFieldSlot);
    const int slot_inset = scaled(kFieldSlotInset);
    out.page_icon = {left + slot_inset, mid - slot / 2, left + slot_inset + slot,
                     mid + slot / 2};
    int r = right - slot_inset;
    if (performance) {
      out.extensions = {r - slot, mid - slot / 2, r, mid + slot / 2};
      r = out.extensions.left - scaled(2);
    }
    // Performance's pinned-extension icons (the Mac SideAddressBar's
    // extensionIconsStackView): 24 dip slots, 2 apart, right beside the
    // Extensions button, which is always on show. Reader, Copy link and the
    // site menu are hover-only, so the icons stand AFTER them: had they led
    // the trio (the Mac's order, where the whole stack fades in together),
    // they would float mid-field with three empty slots before the button
    // while the pointer is away, and jump under the pointer as it reaches
    // the field. Room for all three is still held in front of the icons
    // (Reader's whether or not it is offered). Either every icon fits beside
    // the Mac's minimum text (kFieldMinTextBesideExtensions) and all of
    // them stand here, or none does: they all go to the sidebar shelf
    // (PerformanceExtensionsInShelf, PHI-2357). None spills into the
    // Extensions popover. The other layouts carry their strip in the tool
    // cluster.
    if (performance && in.field_ext_count > 0 && !ext_in_shelf) {
      const int gap = scaled(2);
      const int strip_right = r;
      const int n = in.field_ext_count;
      out.field_ext_strip = {strip_right - n * slot - (n - 1) * gap,
                             mid - slot / 2, strip_right, mid + slot / 2};
      out.field_ext_shown = n;
      out.field_ext_slot = slot;
      out.field_ext_gap = gap;
      r = out.field_ext_strip.left - gap;
    }
    out.site_menu = {r - slot, mid - slot / 2, r, mid + slot / 2};
    r = out.site_menu.left - scaled(2);
    out.copy_link = {r - slot, mid - slot / 2, r, mid + slot / 2};
    r = out.copy_link.left - scaled(2);
    if (in.reader_offerable) {
      out.reader = {r - slot, mid - slot / 2, r, mid + slot / 2};
    }
  };
  // The Update reminder's pill, `in.update_dip` wide from `left`, centred
  // on `mid`.
  const auto update_l = [&](int left, int mid) {
    const int pill_h = scaled(kPillHeight);
    return SidebarRect{left, mid - pill_h / 2, left + scaled(in.update_dip),
                       mid + pill_h / 2};
  };
  // The sidebar header's Space row: with more than one Space, unless the
  // switcher sits at the bottom. The floating panel follows the docked
  // sidebar: with a single Space it has no pips to show either, and the row
  // it kept for its old pin button stood empty between the nav buttons and
  // the address field (PHI-2403, GitHub #41).
  const bool spaces_in_control = !horizontal && !in.spaces_bottom && in.spaces_switch &&
      !in.header_sidebar && (performance ? (!in.header_back && !in.header_forward && !in.header_reload)
                                          : !in.header_search);
  const bool header_row = !in.spaces_bottom && in.spaces_switch && !spaces_in_control;
  // The Space pips in a header band: 28 dip, 4 apart, from the band's
  // edge inset, the "+" trailing them.
  const auto place_spaces = [&](int left, int right, int top, int height) {
    const int pip = scaled(out.chip_size);
    out.spaces_strip = {left, top, right, top + height};
    const int chip_top = top + (height - pip) / 2;
    out.chips_left = left + scaled(kSpacesStripPad);
    out.chips_top = chip_top;
    int trailing = right - scaled(kSpacesStripPad);
    out.add_space = {trailing - pip, chip_top, trailing, chip_top + pip};
    out.chips_limit = out.add_space.left - scaled(kSpaceChipGap);
  };
  // The bookmark bar takes the content's first band when visible.
  const auto carve_bookmark_bar = [&](ShellLayout* l) {
    if (!in.bookmark_bar) {
      return;
    }
    const int bar_h = scaled(kBookmarkBarHeight);
    l->bookmark_bar = {l->content.left, l->content.top, l->content.right,
                       l->content.top + bar_h};
    l->content.top += bar_h;
  };

  if (horizontal) {
    // Chrome's stack (docs/windows-native-ui.md §4.1): the tab strip on the
    // tint shares the caption row with the window controls; the toolbar
    // runs the full width under it on the card ground; the page goes edge
    // to edge. The strip's controls sit on the STRIP's centre line: the
    // strip starts kHTabStripTop below the top edge and runs to the row's
    // bottom, where the active tab merges into the toolbar.
    const int strip_mid = (scaled(kHTabStripTop) + tb) / 2;
    // The Space chip leads the strip (§5.2: icon + name + chevron, 28 high,
    // its width measured by the shell), or the bare pip until measured.
    out.chips_left = inset;
    out.chips_top = strip_mid - scaled(kSpaceChip) / 2;
    const int chip_w = scaled(std::max(kSpaceChip, in.space_chip_dip));
    out.chips_limit = in.spaces_switch ? out.chips_left + chip_w
                                       : out.chips_left;
    // Tab search trails the strip, one gap before the divider and the
    // caption buttons.
    out.search_tabs = control_r(out.caption_min.left - scaled(kBandTrailingGap),
                                strip_mid);
    place_band_divider(out.search_tabs);
    // The Update reminder leads the strip's trailing controls (the Mac's
    // TabStripRightButtons order), and the tabs stop before it.
    int strip_right = out.search_tabs.left;
    if (in.update_dip > 0) {
      out.update = update_l(strip_right - btn_gap - scaled(in.update_dip),
                            strip_mid);
      strip_right = out.update.left;
    }
    // The "+" follows the last tab; the strip is full when the next tab
    // would need the room the button is holding.
    const int new_tab_gap = scaled(kTopBarSpacing);
    out.tabs_left = (in.spaces_switch ? out.chips_limit : inset) +
                    scaled(kHTabStripLeading);
    out.tabs_top = scaled(kHTabStripTop);
    out.tabs_limit = strip_right - new_tab_gap - btn - new_tab_gap;
    out.horizontal_tabs = true;

    // The toolbar: nav trio leading, the omnibox filling the middle, the
    // tool cluster trailing.
    const int toolbar_h = scaled(kToolbarRowHeight);
    out.top_bar = {margin, tb, card_right, tb + toolbar_h};
    const int mid = tb + toolbar_h / 2;
    out.back = control_l(margin + inset, mid);
    out.forward = control_l(out.back.right + btn_gap, mid);
    out.reload = control_l(out.forward.right + btn_gap, mid);
    int field_left = out.reload.right + scaled(kGroupGap);
    if (in.agent_chip_dip > 0) {
      // The agent chip (§5.10): 28 high, after the trio, before the field.
      const int chip_h = scaled(28);
      out.agent_chip = {field_left, mid - chip_h / 2,
                        field_left + scaled(in.agent_chip_dip),
                        mid + chip_h / 2};
      field_left = out.agent_chip.right + scaled(kGroupGap);
    }
    // Pinned slots give way, last first, below the field's floor.
    const int cluster_left =
        place_cluster_fitting(card_right - inset, mid, field_left);
    place_omnibox(field_left, cluster_left - scaled(kGroupGap), mid);
    out.content = {margin, out.top_bar.bottom, card_right, h - margin};
    out.pane = {margin, out.top_bar.top, card_right, h - margin};
    carve_bookmark_bar(&out);
    return out;
  }

  // Performance keeps the browser's chrome in the sidebar and the page at
  // the window's full height. The window buttons are the drawer's
  // (PhiCaptionBand): its rects are the buttons fully pulled out at the
  // window's top-right corner, over the page; at rest only the drawer's lip
  // shows there (PHI-2238 — always out, they covered the site's own
  // top-right controls).
  if (performance) {
    out.sidebar = {0, 0, sidebar, h};
    const int pane_left = hide_sidebar ? margin : sidebar;
    const int pane_top = margin;
    if (in.floating_panel) {
      out.caption_min = out.caption_max = out.caption_close = SidebarRect{};
    } else {
      out.caption_min = {w - 3 * cap, 0, w - 2 * cap, caption_row};
      out.caption_max = {w - 2 * cap, 0, w - cap, caption_row};
      out.caption_close = {w - cap, 0, w, caption_row};
    }
    out.pane = out.content = {pane_left, pane_top, card_right, h - margin};
    carve_bookmark_bar(&out);
    const int mid = sidebar_top + tb / 2;
    if (!hide_sidebar) {
      int left = inset;
      if (in.header_sidebar) { out.sidebar_toggle = control_l(left, mid); left = out.sidebar_toggle.right + btn_gap; }
      if (in.header_back) { out.back = control_l(left, mid); left = out.back.right + btn_gap; }
      if (in.header_forward) { out.forward = control_l(left, mid); left = out.forward.right + btn_gap; }
      if (in.header_reload) { out.reload = control_l(left, mid); }
      out.app_menu = control_r(sidebar - inset, mid);
      const int address_top = sidebar_top + tb + (header_row ? tb : 0);
      place_omnibox(inset, sidebar - inset, address_top + tb / 2);
    }
  } else {
  // The vertical layout (§4.2): the sidebar stands on the tint with its
  // own header row; the page pane runs flush to the window's top, right
  // and bottom (or stands the page margin in from them) and carries the
  // address row with the window buttons.
  const int pane_left = hide_sidebar ? margin : sidebar;
  out.sidebar = {0, 0, sidebar, h};
  out.top_bar = {pane_left, row_top, card_right, row_top + tb};
  out.content = {pane_left, row_top + tb, card_right, h - margin};
  out.pane = {pane_left, row_top, card_right, h - margin};
  carve_bookmark_bar(&out);
  const int mid = row_top + tb / 2;
  if (hide_sidebar) {
    // Keep both controls reachable while the sidebar is tucked away.
    out.sidebar_toggle = control_l(pane_left + inset, mid);
    out.search_tabs = control_l(out.sidebar_toggle.right + btn_gap, mid);
    int nav_left = out.search_tabs.right + scaled(kGroupGap);
    if (in.update_dip > 0) {
      out.update = update_l(out.search_tabs.right + btn_gap, mid);
      nav_left = out.update.right + scaled(kGroupGap);
    }
    out.back = control_l(nav_left, mid);
  } else {
    out.app_icon = control_l(inset, mid);
    int right = sidebar - inset;
    if (in.header_sidebar) { out.sidebar_toggle = control_r(right, mid); right = out.sidebar_toggle.left - btn_gap; }
    if (in.header_search) { out.search_tabs = control_r(right, mid); right = out.search_tabs.left - btn_gap; }
    // The header's Update reminder, before search — unless the sidebar is
    // too narrow for it beside the app mark.
    if (in.update_dip > 0 && in.sidebar_dip > kUpdatePillMinSidebar) {
      const SidebarRect pill = update_l(
          right - scaled(in.update_dip), mid);
      if (pill.left >= out.app_icon.right + btn_gap) {
        out.update = pill;
      }
    }
    out.back = control_l(pane_left + inset, mid);
  }
  out.forward = control_l(out.back.right + btn_gap, mid);
  out.reload = control_l(out.forward.right + btn_gap, mid);
  // Trailing: the divider before the caption buttons, then the cluster.
  int cluster_right = out.caption_min.left - scaled(kBandTrailingGap);
  {
    // The omnibox fills what is left, minus the reserved drag gutter —
    // after the agent chip (§5.10) when one is up.
    int field_left = out.reload.right + scaled(kGroupGap);
    if (in.agent_chip_dip > 0) {
      const int chip_h = scaled(28);
      out.agent_chip = {field_left, mid - chip_h / 2,
                        field_left + scaled(in.agent_chip_dip),
                        mid + chip_h / 2};
      field_left = out.agent_chip.right + scaled(kGroupGap);
    }
    // The divider centres between the cluster's last control and the
    // caption buttons: place the cluster, then the seam. Below the minimum
    // text width the pinned-extension slots give way one at a time, the
    // last pinned first (the Mac's minimumAddressTextWidth rule and
    // HeaderTrailingArea's collapse order), then the field simply gets
    // narrow. The window's minimum width keeps room for the first one
    // (ShellMinClientWidthForField).
    const int cluster_left =
        place_cluster_fitting(cluster_right, mid, field_left);
    place_band_divider(chat_shown ? out.chat : out.app_menu);
    // The field runs up to the cluster at the ordinary group gap: no
    // reserved drag run (Jixiang, 2026-09-20) — the row's controls take
    // their clicks and the window drags from the sidebar's pip row.
    int field_right = cluster_left - scaled(kGroupGap);
    if (field_right < field_left + scaled(kFieldSlot)) {
      field_right = field_left + scaled(kFieldSlot);
    }
    place_omnibox(field_left, field_right, mid);
  }

  }

  // The persistent app header sits above the optional Space strip, then
  // pins, bookmarks, new tab, tabs and the bottom bar.
  if (!hide_sidebar && header_row) {
    place_spaces(0, sidebar, sidebar_top + tb, tb);
  } else if (!hide_sidebar && spaces_in_control) {
    const int left = performance ? 0 : out.app_icon.right + btn_gap;
    int right = performance ? out.app_menu.left - btn_gap : sidebar;
    if (!performance && out.update.right > out.update.left) right = out.update.left - btn_gap;
    if (right > left) place_spaces(left, right, sidebar_top, tb);
  }
  // No section labels (§4.2): the bands follow each other 8 dip apart;
  // only the agent Space's "<Agent>'s tabs" cue keeps a label row.
  const int label_h = scaled(kSectionLabelHeight);
  const int label_inset = scaled(kSectionLabelInset);
  const int gap = scaled(kSectionGap);
  const int address_row_bottom = sidebar_top + tb + (header_row ? tb : 0) +
                                 (performance ? tb : 0);
  const int pinned_rows = in.pinned_row_count;
  const int pinned_height =
      pinned_rows > 0 ? 2 * scaled(kPinnedGap) +
                            pinned_rows * scaled(kPinnedCellHeight) +
                            (pinned_rows - 1) * scaled(kPinnedGap)
      : in.pinned_drop_zone ? scaled(kPinnedDropZoneHeight)
                            : 0;
  // Performance's extension shelf (PHI-2357; the Mac's PinnedTabLayout
  // section 0): under the address row, its tiles 8 dip below the row, the
  // pinned grid's own 8 dip top inset standing as the Mac's 8 between the
  // two sections — or, without a pinned band under it, the Mac's 8 dip
  // bottom inset. Not scrolled with the stored bands: it belongs to the
  // address row's icons. Everything under it moves down by its height.
  int sidebar_header_bottom = address_row_bottom;
  if (ext_in_shelf && !in.ext_shelf_hidden && in.field_ext_count > 0) {
    ExtensionShelfMetrics shelf;
    shelf.sidebar_dip = in.sidebar_dip;
    shelf.origin_x = inset;
    shelf.origin_y = address_row_bottom + scaled(kExtShelfGap);
    shelf.row_width_px = sidebar - 2 * inset;
    shelf.gap_px = scaled(kExtShelfGap);
    shelf.tile_height_px = scaled(kExtShelfTileHeight);
    ExtensionShelfPlacement placed =
        LayoutExtensionShelf(in.field_ext_count, shelf);
    const int shelf_h = scaled(kExtShelfGap) + placed.height +
                        (pinned_height > 0 ? 0 : scaled(kExtShelfGap));
    out.ext_shelf = {0, address_row_bottom, sidebar,
                     address_row_bottom + shelf_h};
    out.ext_shelf_columns = placed.columns;
    out.ext_shelf_rows = placed.rows;
    out.ext_shelf_tiles = std::move(placed.tiles);
    sidebar_header_bottom = out.ext_shelf.bottom;
  }
  // The bottom bar's top, up front: the stored bands' cap is a share of the
  // room between the header and it. Chat rides in the bar in performance
  // only (the Mac's barHostsChat), unless the user hid it there. A bar with
  // nothing to show takes no row (the Mac's d496ea70): the tab list and
  // its sticky New Tab row reach the sidebar's bottom edge.
  const bool bar_chat = chat_shown && performance && in.bottom_chat;
  const bool bar_empty = !in.bottom_profile && !in.bottom_downloads &&
                         !in.bottom_archive && !in.ai_enabled &&
                         !in.bottom_feedback && !bar_chat;
  const int bar_h = bar_empty ? 0 : scaled(kBottomBarHeight);
  const int bar_top = h - scaled(kBottomSpacer) - bar_h;
  // The bottom Space switcher (the Mac's SidebarSpacesStripFooter) stands
  // on the bottom bar, under the Mini Player: the media card keeps its own
  // room above the switcher rather than covering it.
  int switcher_top = bar_top;
  if (in.spaces_bottom && in.spaces_switch && !hide_sidebar) {
    switcher_top = bar_top - scaled(kBottomSpacesRowHeight);
    out.spaces_bottom = true;
    out.spaces_strip = {0, switcher_top, sidebar, bar_top};
    out.chips_left = scaled(kBottomSpacesInset);
    out.chips_limit = sidebar - scaled(kBottomSpacesInset);
    out.chips_top = switcher_top;
    out.add_space = SidebarRect{};
  }
  // The Mini Player's card sits on the bottom bar (the Mac's media player
  // container above SidebarBottomBar); everything above it measures to its
  // top. Its height animates, so the input carries the current one.
  const int media_top =
      hide_sidebar ? bar_top
                   : switcher_top - scaled(std::max(0, in.media_card_dip));
  int y = sidebar_header_bottom;
  out.pinned_label = SidebarRect{};
  out.favorites = {0, y, sidebar, y + pinned_height};
  y = out.favorites.bottom;
  const int bookmark_rows =
      in.bookmark_row_count > 0 ? in.bookmark_row_count
      : in.bookmark_drop_zone   ? 1
                                : 0;
  const int bookmarks_height = bookmark_rows * scaled(kTabRowHeight + in.row_growth_dip + kTabRowGap);
  out.bookmarks_label = SidebarRect{};
  if (bookmark_rows > 0 && pinned_height > 0) {
    y += gap;
  }
  const int bookmarks_top = y;
  out.bookmarks =
      bookmark_rows > 0 ? SidebarRect{inset, bookmarks_top, sidebar - inset,
                                      bookmarks_top + bookmarks_height}
                        : SidebarRect{};
  y = bookmarks_top + bookmarks_height;
  // The cap: the two stored bands scroll inside one viewport once they
  // would take the tab list's usual minimum room ("+ New Tab" and
  // kMinTabListRows rows). In a short Performance sidebar, a full tab row
  // takes priority over the stored bands' usual 2/5 share. The view scrolls
  // the stored bands inside the resulting viewport.
  out.stored_band = SidebarRect{};
  if (y > sidebar_header_bottom) {
    const int room = media_top - scaled(kFavoritesSpacer) - sidebar_header_bottom;
    const int list_chrome = scaled(kTabsSeparatorHeight) +
                            (in.owned_tabs_label ? label_h : 0) +
                            scaled(kNewTabRowHeight + in.row_growth_dip);
    const int list_floor =
        list_chrome + kMinTabListRows * scaled(kTabRowHeight + in.row_growth_dip + kTabRowGap);
    int stored_cap = std::max(room * 2 / 5, room - list_floor);
    if (performance) {
      const int one_row = scaled(kTabRowHeight + in.row_growth_dip) +
                          (in.new_tab_row_at_bottom ? 0 : scaled(kTabRowGap));
      stored_cap = std::min(stored_cap, room - list_chrome - one_row);
    }
    stored_cap = std::max(0, stored_cap);
    const int visible = std::min(y - sidebar_header_bottom, stored_cap);
    out.stored_band = {0, sidebar_header_bottom, sidebar,
                       sidebar_header_bottom + visible};
    y = out.stored_band.bottom;
  }
  // The separator row heads the tab list, stored bands or not (the Mac's
  // outline puts SeparatorCellView before its first tab item): it stands
  // where the band gap was.
  out.tabs_separator = {inset, y, sidebar - inset,
                        y + scaled(kTabsSeparatorHeight)};
  y = out.tabs_separator.bottom;
  if (in.owned_tabs_label) {
    out.tabs_label = {label_inset, y, sidebar - label_inset, y + label_h};
    y += label_h;
  } else {
    out.tabs_label = SidebarRect{};
  }
  out.new_tab_row_at_bottom = in.new_tab_row_at_bottom;
  if (in.new_tab_row_at_bottom) {
    // The list leads; the row's sticky place is set below, once the list's
    // bottom edge is known.
    out.tabs_top = y;
  } else {
    out.new_tab_row = {inset, y, sidebar - inset, y + scaled(kNewTabRowHeight + in.row_growth_dip)};
    out.tabs_top = out.new_tab_row.bottom + scaled(kTabRowGap);
  }

  // The bottom bar: the user's item order (default: the profile button,
  // downloads, the memory chip while the AI suite is on and Archive leading;
  // then the spacer; then the Feedback pill and the Chat capsule trailing,
  // as the Mac's SidebarBottomBar). Items before the spacer pack from the
  // left edge, the ones after it from the right edge. A hidden item leaves
  // no slot.
  out.bottom_bar = {0, bar_top, sidebar, bar_top + bar_h};
  out.media_card = media_top < switcher_top
                       ? SidebarRect{0, media_top, sidebar, switcher_top}
                       : SidebarRect{};
  const int bar_mid = bar_top + bar_h / 2;
  std::vector<ShellBottomItem> order;
  for (const int value : in.bottom_order) {
    if (value >= 0 && value < kShellBottomItemCount) {
      order.push_back(static_cast<ShellBottomItem>(value));
    }
  }
  if (order.size() != static_cast<size_t>(kShellBottomItemCount)) {
    order = ShellBottomOrderFromString(std::string());
  }
  const auto item_shown = [&](ShellBottomItem item, bool with_archive) {
    switch (item) {
      case ShellBottomItem::kProfile:
        return in.bottom_profile;
      case ShellBottomItem::kDownloads:
        return in.bottom_downloads;
      case ShellBottomItem::kMemory:
        return in.ai_enabled;
      case ShellBottomItem::kArchive:
        return in.bottom_archive && with_archive;
      case ShellBottomItem::kFeedback:
        return in.bottom_feedback;
      case ShellBottomItem::kChat:
        return bar_chat;
      case ShellBottomItem::kSpacer:
        return false;
    }
    return false;
  };
  int chat_width = scaled(in.chat_width_dip);
  const auto item_width = [&](ShellBottomItem item) {
    switch (item) {
      case ShellBottomItem::kChat:
        return chat_width;
      case ShellBottomItem::kFeedback:
        return scaled(kFeedbackPillWidth);
      default:
        return btn;
    }
  };
  const auto item_rect = [&](ShellBottomItem item, int left) {
    const int w = item_width(item);
    const bool pill = item == ShellBottomItem::kChat ||
                      item == ShellBottomItem::kFeedback;
    const int h = pill ? scaled(kPillHeight) : btn;
    return SidebarRect{left, bar_mid - h / 2, left + w, bar_mid - h / 2 + h};
  };
  const auto place_items = [&](bool with_archive, SidebarRect* rects,
                               int* left_end, int* right_start) {
    const auto spacer = std::find(order.begin(), order.end(),
                                  ShellBottomItem::kSpacer);
    int x = inset;
    for (auto it = order.begin(); it != spacer; ++it) {
      if (item_shown(*it, with_archive)) {
        rects[static_cast<int>(*it)] = item_rect(*it, x);
        x += item_width(*it) + btn_gap;
      }
    }
    int r = sidebar - inset;
    for (auto it = order.end(); it != spacer + 1;) {
      --it;
      if (item_shown(*it, with_archive)) {
        rects[static_cast<int>(*it)] = item_rect(*it, r - item_width(*it));
        r -= item_width(*it) + btn_gap;
      }
    }
    *left_end = x - btn_gap;
    *right_start = r + btn_gap;
  };
  SidebarRect rects[kShellBottomItemCount] = {};
  int left_end = inset;
  int right_start = sidebar - inset;
  place_items(/*with_archive=*/true, rects, &left_end, &right_start);
  if (in.bottom_archive && left_end + btn_gap > right_start) {
    // The Archive button goes where it fits: at the narrowest sidebar the
    // groups would run into each other (the other items do not make room).
    for (SidebarRect& rect : rects) {
      rect = SidebarRect{};
    }
    place_items(/*with_archive=*/false, rects, &left_end, &right_start);
  }
  // A localized Chat label can still push the groups together after
  // Archive drops out. Let the existing text painter ellipsize the label
  // while keeping the gap between hit targets, in any button order.
  const int overflow = left_end + btn_gap - right_start;
  if (bar_chat && overflow > 0) {
    chat_width = std::max(scaled(kChatWidth), chat_width - overflow);
    place_items(/*with_archive=*/false, rects, &left_end, &right_start);
  }
  out.sidebar_profile = rects[static_cast<int>(ShellBottomItem::kProfile)];
  out.sidebar_downloads = rects[static_cast<int>(ShellBottomItem::kDownloads)];
  out.memory = rects[static_cast<int>(ShellBottomItem::kMemory)];
  out.sidebar_archive = rects[static_cast<int>(ShellBottomItem::kArchive)];
  out.feedback = rects[static_cast<int>(ShellBottomItem::kFeedback)];
  if (performance) {
    out.chat = rects[static_cast<int>(ShellBottomItem::kChat)];
  }
  out.bottom_spacer = {std::min(left_end, right_start), bar_top,
                       std::max(left_end, right_start), bar_top + bar_h};

  out.tabs_left = inset;
  out.tabs_limit = media_top - scaled(kFavoritesSpacer);
  if (in.new_tab_row_at_bottom) {
    out.new_tab_row = {inset, out.tabs_limit - scaled(kNewTabRowHeight + in.row_growth_dip),
                       sidebar - inset, out.tabs_limit};
  }
  if (hide_sidebar) {
    const SidebarRect zero = {};
    out.favorites = zero;
    out.ext_shelf = zero;
    out.ext_shelf_tiles.clear();
    out.ext_shelf_columns = 0;
    out.ext_shelf_rows = 0;
    out.bookmarks = zero;
    out.stored_band = zero;
    out.tabs_separator = zero;
    out.pinned_label = zero;
    out.bookmarks_label = zero;
    out.tabs_label = zero;
    out.new_tab_row = zero;
    out.bottom_bar = zero;
    out.media_card = zero;
    out.sidebar_profile = zero;
    out.sidebar_downloads = zero;
    out.sidebar_archive = zero;
    out.memory = zero;
    out.bottom_spacer = zero;
    out.feedback = zero;
    if (performance) {
      out.chat = zero;  // The header's capsule stays with the header.
    }
    out.tabs_limit = out.tabs_top;  // No tab rows either.
  }
  return out;
}

const char* ShellBottomItemName(ShellBottomItem item) {
  switch (item) {
    case ShellBottomItem::kProfile:
      return "profile";
    case ShellBottomItem::kDownloads:
      return "downloads";
    case ShellBottomItem::kMemory:
      return "memory";
    case ShellBottomItem::kArchive:
      return "archive";
    case ShellBottomItem::kSpacer:
      return "spacer";
    case ShellBottomItem::kFeedback:
      return "feedback";
    case ShellBottomItem::kChat:
      return "chat";
  }
  return "";
}

std::vector<ShellBottomItem> ShellBottomOrderFromString(
    const std::string& stored) {
  std::vector<ShellBottomItem> order;
  size_t start = 0;
  while (start <= stored.size()) {
    size_t end = stored.find(',', start);
    if (end == std::string::npos) {
      end = stored.size();
    }
    const std::string name = stored.substr(start, end - start);
    for (int i = 0; i < kShellBottomItemCount; ++i) {
      const auto item = static_cast<ShellBottomItem>(i);
      if (name == ShellBottomItemName(item) &&
          std::find(order.begin(), order.end(), item) == order.end()) {
        order.push_back(item);
      }
    }
    start = end + 1;
  }
  // Items the string lacks take their place after their predecessor in the
  // default order (or lead, with none).
  for (int i = 0; i < kShellBottomItemCount; ++i) {
    const auto item = static_cast<ShellBottomItem>(i);
    if (std::find(order.begin(), order.end(), item) != order.end()) {
      continue;
    }
    size_t position = 0;
    for (int j = i - 1; j >= 0; --j) {
      const auto it = std::find(order.begin(), order.end(),
                                static_cast<ShellBottomItem>(j));
      if (it != order.end()) {
        position = static_cast<size_t>(it - order.begin()) + 1;
        break;
      }
    }
    order.insert(order.begin() + static_cast<ptrdiff_t>(position), item);
  }
  return order;
}

std::string ShellBottomOrderToString(
    const std::vector<ShellBottomItem>& order) {
  std::string out;
  for (const ShellBottomItem item : order) {
    if (!out.empty()) {
      out += ',';
    }
    out += ShellBottomItemName(item);
  }
  return out;
}

int ShellMinClientWidthForField(const ShellLayoutInputs& in) {
  if (in.mode != PhiLayoutMode::kBalanced || in.content_fullscreen) {
    return 0;
  }
  // Lay the row out wide enough for nothing to give way, then the fixed
  // part is everything but the field.
  // With anything pinned the row also keeps the first pinned icon's slot,
  // so the narrowest window still shows one (the rest give way, last
  // first, as the field reaches its floor).
  ShellLayoutInputs wide = in;
  wide.client_width = 1 << 16;
  wide.field_ext_count = std::min(in.field_ext_count, 1);
  wide.agent_chip_dip = 0;
  const ShellLayout row = ComputeShellLayout(wide);
  const int field = row.url_field.right - row.url_field.left;
  if (field <= 0) {
    return 0;
  }
  return wide.client_width - field + ShellScaled(kAddressFieldReserve, in.dpi);
}

}  // namespace phi_client
