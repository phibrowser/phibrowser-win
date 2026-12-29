// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "phi_sidebar_layout.h"

#include <algorithm>

namespace phi_client {

SidebarRect ClipStoredBand(const SidebarRect& frame,
                           const SidebarRect& viewport,
                           bool horizontal_tabs) {
  if (horizontal_tabs) return frame;
  const SidebarRect clipped = {std::max(frame.left, viewport.left),
                               std::max(frame.top, viewport.top),
                               std::min(frame.right, viewport.right),
                               std::min(frame.bottom, viewport.bottom)};
  return clipped.empty() ? SidebarRect{} : clipped;
}

int PinnedGridColumnLimit(int sidebar_dip) {
  const int decision = sidebar_dip - 8;
  return decision < 236 ? 3 : decision < 294 ? 4 : decision < 352 ? 5 : 6;
}

int PinnedGridColumns(const PinnedGridMetrics& m, int total_units) {
  const int avail = m.sidebar_dip - 2 * m.edge_inset_dip;
  int columns =
      std::max(1, std::min(PinnedGridColumnLimit(m.sidebar_dip), total_units));
  while (columns > 1 &&
         (avail - (columns - 1) * m.gap_dip) / columns < m.min_cell_width_dip) {
    --columns;
  }
  return columns;
}

PinnedGridPlacement LayoutPinnedGrid(const std::vector<int>& units,
                                     const PinnedGridMetrics& m) {
  PinnedGridPlacement out;
  int total_units = 0;
  for (const int u : units) total_units += std::max(1, u);
  out.columns = PinnedGridColumns(m, total_units);
  const int row_span =
      m.sidebar_px - 2 * m.edge_inset_px - (out.columns - 1) * m.gap_px;
  out.cells.reserve(units.size());
  int col = 0;
  int row_index = -1;
  for (const int u : units) {
    const int cu = std::min(std::max(1, u), out.columns);
    if (row_index < 0 || col + cu > out.columns) {
      ++row_index;
      col = 0;
    }
    const int y = m.origin_y + m.gap_px + row_index * (m.cell_height_px + m.gap_px);
    out.cells.push_back(
        {m.origin_x + col * m.gap_px + col * row_span / out.columns, y,
         m.origin_x + (col + cu - 1) * m.gap_px +
             (col + cu) * row_span / out.columns,
         y + m.cell_height_px});
    col += cu;
  }
  out.rows = units.empty() ? 0 : row_index + 1;
  return out;
}

int ExtensionShelfColumnLimit(int sidebar_dip) {
  // The Mac's columnDecisionWidth: the parent width less the right inset.
  const int decision = sidebar_dip - kExtShelfGap;
  return decision <= 250 ? 5 : decision <= 350 ? 7 : 10;
}

int ExtensionShelfColumns(int sidebar_dip, int count) {
  if (count <= 0) {
    return 0;
  }
  const int avail = std::max(0, sidebar_dip - 2 * kExtShelfGap);
  int columns = std::min(ExtensionShelfColumnLimit(sidebar_dip), count);
  // The Mac's metrics(for:): shrink while a stretched tile would dip under
  // its minimum, compared exactly (its widths are fractional points).
  while (columns > 1 &&
         avail - (columns - 1) * kExtShelfGap <
             columns * kExtShelfTileMinWidth) {
    --columns;
  }
  return std::max(columns, 1);
}

int ExtensionShelfRows(int sidebar_dip, int count) {
  const int columns = ExtensionShelfColumns(sidebar_dip, count);
  return columns > 0 ? (count + columns - 1) / columns : 0;
}

ExtensionShelfPlacement LayoutExtensionShelf(int count,
                                             const ExtensionShelfMetrics& m) {
  ExtensionShelfPlacement out;
  out.columns = ExtensionShelfColumns(m.sidebar_dip, count);
  if (out.columns <= 0) {
    return out;
  }
  out.rows = (count + out.columns - 1) / out.columns;
  out.height = out.rows * m.tile_height_px + (out.rows - 1) * m.gap_px;
  // The tiles share the row's room less its gaps; each column's edges are
  // cut from that share so the row ends exactly at the inset, whatever the
  // remainder (the Mac lays them out in fractional points).
  const int span = std::max(0, m.row_width_px - (out.columns - 1) * m.gap_px);
  out.tiles.reserve(static_cast<size_t>(count));
  for (int i = 0; i < count; ++i) {
    const int col = i % out.columns;
    const int row = i / out.columns;
    const int top = m.origin_y + row * (m.tile_height_px + m.gap_px);
    out.tiles.push_back({m.origin_x + col * m.gap_px + col * span / out.columns,
                         top,
                         m.origin_x + col * m.gap_px +
                             (col + 1) * span / out.columns,
                         top + m.tile_height_px});
  }
  return out;
}

ListPlacement LayoutList(const std::vector<ListItem>& items,
                         const ListMetrics& m) {
  ListPlacement out;
  out.rects.reserve(items.size());
  int y = m.top - m.scroll;
  for (const ListItem& item : items) {
    if (item.hidden) {
      out.rects.push_back({});
      out.unclipped.push_back({});
      continue;
    }
    const int h = item.kind == ListItem::Kind::kHeader ? m.header_height
                                                       : m.row_height;
    SidebarRect rect = {m.left, y, m.right, y + h};
    out.unclipped.push_back(rect);
    y += h + item.pad_below + m.row_gap;
    out.content_height += h + item.pad_below + m.row_gap;
    if (m.clip &&
        (m.viewport_bottom <= m.viewport_top ||
         rect.bottom <= m.viewport_top || rect.top >= m.viewport_bottom)) {
      rect = {};  // Scrolled out of the viewport.
    }
    out.rects.push_back(rect);
  }
  out.bottom = y;
  if (m.clip) {
    const int viewport = std::max(0, m.viewport_bottom - m.viewport_top);
    out.scroll_max = std::max(0, out.content_height - viewport);
  }
  return out;
}

StripWidths SolveStripWidths(int resting_count,
                             bool has_active,
                             int room,
                             int ideal_rest,
                             int ideal_active,
                             int active_min,
                             int floor,
                             int overflow_room) {
  StripWidths w{ideal_rest, has_active ? ideal_active : 0};
  if (resting_count * w.rest + w.active <= room) {
    return w;  // Everything fits at its ideal width.
  }
  if (has_active) {
    // 1. The active tab gives up the room it has over a resting tab first.
    w.active = std::max(ideal_rest, room - resting_count * ideal_rest);
    if (resting_count * w.rest + w.active <= room) {
      return w;
    }
  }
  // 2. Every tab shares the room evenly (TabStripLayoutEngine's "medium
  // pressure"), the active one included, down to the active tab's minimum.
  const int count = resting_count + (has_active ? 1 : 0);
  const int even = count > 0 ? room / count : ideal_rest;
  if (!has_active || even >= active_min) {
    w.rest = std::max(floor, even);
    w.active = has_active ? w.rest : 0;
    return w;
  }
  // 3. Tight: the active tab keeps its minimum and the resting tabs shrink
  // toward the floor; past it the strip's window (SolveStripWindow) takes
  // over. A strip narrower than the minimum gives the active tab what
  // there is, never less than the floor.
  w.active = std::max(floor, std::min(active_min, room));
  if (resting_count > 0) {
    // If even the smallest resting tabs force overflow, the chevron
    // must still leave room for the active tab (PHI-2564). Group chips
    // can scroll away, so use the full viewport less the chevron here.
    if (w.active + resting_count * floor > room) {
      w.active = std::max(floor, std::min(w.active, overflow_room));
    }
    w.rest = std::max(floor, (room - w.active) / resting_count);
  }
  return w;
}

StripWindow SolveStripWindow(const std::vector<StripSpan>& items,
                             int left,
                             int limit,
                             int chevron_room,
                             int first,
                             int reveal) {
  const int count = static_cast<int>(items.size());
  // The index past the last item that fits from `from` inside `edge`.
  const auto fit_end = [&](int from, int edge) {
    int x = left;
    int i = from;
    for (; i < count; ++i) {
      const StripSpan& item = items[static_cast<size_t>(i)];
      const int right = x + item.lead + item.width;
      if (right > edge) {
        break;
      }
      x = right + item.trail;
    }
    return i;
  };
  StripWindow out;
  out.overflow = fit_end(0, limit) < count;
  out.limit = out.overflow ? limit - chevron_room : limit;
  if (!out.overflow) {
    out.end = count;
    return out;
  }
  out.first_max = std::max(0, count - 1);
  while (out.first_max > 0 && fit_end(out.first_max - 1, out.limit) == count) {
    --out.first_max;
  }
  out.first = std::max(0, std::min(first, out.first_max));
  if (reveal >= 0 && reveal < count) {
    if (reveal < out.first) {
      out.first = reveal;
    }
    while (out.first < reveal && fit_end(out.first, out.limit) <= reveal) {
      ++out.first;
    }
  }
  out.end = fit_end(out.first, out.limit);
  return out;
}

int SolveStripChipWidth(int label_px,
                        int count_px,
                        bool collapsed,
                        const StripChipMetrics& m) {
  int width = m.leading + m.dot + m.dot_to_label + label_px + m.label_slack +
              m.label_right_pad;
  width += m.count_to_label + count_px + 2 * m.count_h_pad;
  if (collapsed) {
    // The mosaic always reserves its room when collapsed, titled or not: it
    // is the preview of what the chip hides.
    width += m.count_to_label + m.mosaic;
  }
  width += m.collapse_gap + m.collapse_control;
  return std::min(width, m.max_width);
}

StripChipPlacement PlaceStripChip(const SidebarRect& chip,
                                  int count_px,
                                  int count_height_px,
                                  bool collapsed,
                                  const StripChipMetrics& m) {
  StripChipPlacement out;
  const int mid = (chip.top + chip.bottom) / 2;
  out.dot = {chip.left + m.leading, mid - m.dot / 2,
             chip.left + m.leading + m.dot, mid - m.dot / 2 + m.dot};
  const int collapse_left =
      chip.right - m.label_right_pad - m.collapse_control;
  out.collapse = {collapse_left, mid - m.collapse_control / 2,
                  collapse_left + m.collapse_control,
                  mid - m.collapse_control / 2 + m.collapse_control};
  int trailing = collapse_left - m.collapse_gap;
  if (collapsed) {
    out.mosaic = {trailing - m.mosaic, mid - m.mosaic / 2, trailing,
                  mid - m.mosaic / 2 + m.mosaic};
    trailing = out.mosaic.left - m.count_to_label;
  }
  const int w = count_px + 2 * m.count_h_pad;
  const int h = count_height_px + 2 * m.count_v_pad;
  out.count = {trailing - w, mid - h / 2, trailing, mid - h / 2 + h};
  const int label_right = out.count.left - m.count_to_label;
  const int label_left = chip.left + m.leading + m.dot + m.dot_to_label;
  out.label = {label_left, chip.top, std::max(label_left, label_right),
               chip.bottom};
  return out;
}

std::vector<SidebarRect> StripMosaicCells(const SidebarRect& mosaic,
                                          int cell,
                                          int gap,
                                          int margin) {
  std::vector<SidebarRect> cells;
  for (int i = 0; i < 4; ++i) {
    const int left = mosaic.left + margin + (i % 2) * (cell + gap);
    const int top = mosaic.top + margin + (i / 2) * (cell + gap);
    cells.push_back({left, top, left + cell, top + cell});
  }
  return cells;
}

std::vector<StripMosaicSlot> StripMosaicFill(int member_count) {
  std::vector<StripMosaicSlot> slots(4);
  if (member_count <= 0) {
    return slots;
  }
  if (member_count <= 4) {
    for (int i = 0; i < member_count; ++i) {
      slots[static_cast<size_t>(i)] = {StripMosaicCell::kFavicon, i, 0};
    }
    return slots;
  }
  for (int i = 0; i < 3; ++i) {
    slots[static_cast<size_t>(i)] = {StripMosaicCell::kFavicon, i, 0};
  }
  slots[3] = {StripMosaicCell::kOverflow, -1, member_count - 3};
  return slots;
}

}  // namespace phi_client
