// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_icons.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <string_view>
#include <vector>

#include "base/compiler_specific.h"
#include "base/no_destructor.h"
#include "client/phi_agent_icons.h"
#include "client/phi_dwrite.h"
#include "base/strings/utf_string_conversions.h"

namespace phi_client {

const std::vector<PhiCatalogIcon>& PhiIconCatalogAll() {
  // Keep the shared catalog's ids, order and display stand-ins stable.
  // Every entry renders from its solid artwork mask, including the original
  // heavy letter, digit and punctuation shapes.
  static const base::NoDestructor<std::vector<PhiCatalogIcon>> icons({
      // Communication
      {"phi-icon-mail", "mail", 0xE715},              // Mail
      {"phi-icon-envelope-open", "envelope-open", 0xE000},
      {"phi-icon-at-symbol", "at-symbol", 0xE61B},
      {"phi-icon-paper-airplane", "paper-airplane", 0xE724},  // Send
      {"phi-icon-chat", "chat", 0xE90A},              // Comment
      {"phi-icon-chat-bubble-oval-left", "chat-bubble-oval-left", 0xE001},
      {"phi-icon-chat-bubble-left", "chat-bubble-left", 0xE002},
      {"phi-icon-chat-bubble-left-ellipsis", "chat-bubble-left-ellipsis", 0xE003},
      {"phi-icon-chat-bubble-left-right", "chat-bubble-left-right", 0xE618},
      {"phi-icon-chat-bubble-bottom-center", "chat-bubble-bottom-center", 0xE004},
      {"phi-icon-chat-bubble-bottom-center-text", "chat-bubble-bottom-center-text", 0xE005},
      {"phi-icon-phone", "phone", 0xE61C},
      {"phi-icon-phone-arrow-down-left", "phone-arrow-down-left", 0xE006},
      {"phi-icon-phone-arrow-up-right", "phone-arrow-up-right", 0xE007},
      {"phi-icon-phone-x-mark", "phone-x-mark", 0xE008},
      {"phi-icon-bell", "bell", 0xEA8F},              // Ringer
      {"phi-icon-bell-alert", "bell-alert", 0xE009},
      {"phi-icon-bell-snooze", "bell-snooze", 0xE00A},
      {"phi-icon-bell-slash", "bell-slash", 0xE00B},
      {"phi-icon-megaphone", "megaphone", 0xE61E},
      {"phi-icon-rss", "rss", 0xE736},
      // People and reactions
      {"phi-icon-user", "user", 0xE77B},              // Contact
      {"phi-icon-user-circle", "user-circle", 0xE00C},
      {"phi-icon-user-plus", "user-plus", 0xE00D},
      {"phi-icon-user-minus", "user-minus", 0xE00E},
      {"phi-icon-users", "users", 0xE619},
      {"phi-icon-user-group", "user-group", 0xE61A},
      {"phi-icon-identification", "identification", 0xE779},  // ContactInfo
      {"phi-icon-face-smile", "face-smile", 0xE60A},
      {"phi-icon-face-frown", "face-frown", 0xE00F},
      {"phi-icon-hand-thumb-up", "hand-thumb-up", 0xE609},
      {"phi-icon-hand-thumb-down", "hand-thumb-down", 0xE010},
      {"phi-icon-hand-raised", "hand-raised", 0xE011},
      // Favorites and everyday objects
      {"phi-icon-home", "home", 0xE600},
      {"phi-icon-home-modern", "home-modern", 0xE012},
      {"phi-icon-star", "star", 0xE601},
      {"phi-icon-heart", "heart", 0xE603},
      {"phi-icon-flag", "flag", 0xE602},
      {"phi-icon-bookmark", "bookmark", 0xE605},
      {"phi-icon-bookmark-square", "bookmark-square", 0xE013},
      {"phi-icon-bookmark-slash", "bookmark-slash", 0xE014},
      {"phi-icon-tag", "tag", 0xE606},
      {"phi-icon-trophy", "trophy", 0xE60B},
      {"phi-icon-rocket-launch", "rocket-launch", 0xE60C},
      {"phi-icon-fire", "fire", 0xE604},
      {"phi-icon-sparkles", "sparkles", 0xE734},
      {"phi-icon-sun", "sun", 0xE706},                // Brightness
      {"phi-icon-moon", "moon", 0xE708},              // QuietHours
      {"phi-icon-light-bulb", "light-bulb", 0xEA80},  // Lightbulb
      {"phi-icon-gift", "gift", 0xF133},              // GiftboxOpen
      {"phi-icon-gift-top", "gift-top", 0xE015},
      {"phi-icon-cake", "cake", 0xE728},
      // Work and organization
      {"phi-icon-briefcase", "briefcase", 0xE821},    // Work
      {"phi-icon-calendar", "calendar", 0xE016},
      {"phi-icon-calendar-days", "calendar-days", 0xE60D},
      {"phi-icon-calendar-date-range", "calendar-date-range", 0xE017},
      {"phi-icon-clock", "clock", 0xE60E},
      {"phi-icon-folder", "folder", 0xE610},
      {"phi-icon-folder-open", "folder-open", 0xE018},
      {"phi-icon-folder-plus", "folder-plus", 0xE019},
      {"phi-icon-folder-minus", "folder-minus", 0xE01A},
      {"phi-icon-folder-arrow-down", "folder-arrow-down", 0xE01B},
      {"phi-icon-inbox", "inbox", 0xE613},
      {"phi-icon-inbox-stack", "inbox-stack", 0xE01C},
      {"phi-icon-inbox-arrow-down", "inbox-arrow-down", 0xE01D},
      {"phi-icon-archive", "archive", 0xE7B8},        // Package
      {"phi-icon-archive-box-arrow-down", "archive-box-arrow-down", 0xE01E},
      {"phi-icon-archive-box-x-mark", "archive-box-x-mark", 0xE01F},
      {"phi-icon-clipboard", "clipboard", 0xE020},
      {"phi-icon-clipboard-document", "clipboard-document", 0xE021},
      {"phi-icon-clipboard-list", "clipboard-list", 0xF0E3},  // ClipboardList
      {"phi-icon-clipboard-document-check", "clipboard-document-check", 0xE612},
      {"phi-icon-paper-clip", "paper-clip", 0xE616},
      {"phi-icon-printer", "printer", 0xE022},
      // Documents and charts
      {"phi-icon-document", "document", 0xE023},
      {"phi-icon-document-text", "document-text", 0xE60F},
      {"phi-icon-document-duplicate", "document-duplicate", 0xE024},
      {"phi-icon-document-plus", "document-plus", 0xE025},
      {"phi-icon-document-minus", "document-minus", 0xE026},
      {"phi-icon-document-check", "document-check", 0xE027},
      {"phi-icon-document-magnifying-glass", "document-magnifying-glass", 0xE028},
      {"phi-icon-document-arrow-up", "document-arrow-up", 0xE029},
      {"phi-icon-document-arrow-down", "document-arrow-down", 0xE02A},
      {"phi-icon-document-chart-bar", "document-chart-bar", 0xE02B},
      {"phi-icon-document-currency-dollar", "document-currency-dollar", 0xE02C},
      {"phi-icon-document-currency-euro", "document-currency-euro", 0xE02D},
      {"phi-icon-document-currency-pound", "document-currency-pound", 0xE02E},
      {"phi-icon-document-currency-yen", "document-currency-yen", 0xE02F},
      {"phi-icon-document-currency-rupee", "document-currency-rupee", 0xE030},
      {"phi-icon-document-currency-bangladeshi", "document-currency-bangladeshi", 0xE031},
      {"phi-icon-table", "table", 0xE80A},
      {"phi-icon-chart-pie", "chart-pie", 0xEB05},    // PieSingle
      {"phi-icon-chart-bar", "chart-bar", 0xE617},
      {"phi-icon-chart-bar-square", "chart-bar-square", 0xE032},
      {"phi-icon-presentation-chart-line", "presentation-chart-line", 0xE9D2},  // AreaChart
      {"phi-icon-presentation-chart-bar", "presentation-chart-bar", 0xE033},
      // Reading and education
      {"phi-icon-book-open", "book-open", 0xE621},
      {"phi-icon-newspaper", "newspaper", 0xE620},
      {"phi-icon-academic-cap", "academic-cap", 0xE7BE},  // Education
      {"phi-icon-md-library", "md-library", 0xE8F1},  // Library
      {"phi-icon-language", "language", 0xE622},
      {"phi-icon-beaker", "beaker", 0xF196},          // Beaker
      // Places and travel
      {"phi-icon-map", "map", 0xE707},                // MapPin
      {"phi-icon-map-pin", "map-pin", 0xE642},
      {"phi-icon-globe-alt", "globe-alt", 0xE774},    // Globe
      {"phi-icon-globe-americas", "globe-americas", 0xE643},
      {"phi-icon-globe-europe-africa", "globe-europe-africa", 0xE644},
      {"phi-icon-globe-asia-australia", "globe-asia-australia", 0xE645},
      {"phi-icon-office-building", "office-building", 0xEC06},  // CityNext
      {"phi-icon-building-office-2", "building-office-2", 0xE034},
      {"phi-icon-building-storefront", "building-storefront", 0xE626},
      {"phi-icon-ticket", "ticket", 0xE8EC},
      {"phi-icon-truck", "truck", 0xE7C0},
      // Shopping and finance
      {"phi-icon-shopping-cart", "shopping-cart", 0xE624},
      {"phi-icon-shopping-bag", "shopping-bag", 0xE625},
      {"phi-icon-wallet", "wallet", 0xE628},
      {"phi-icon-credit-card", "credit-card", 0xE8C7},  // PaymentCard
      {"phi-icon-banknotes", "banknotes", 0xE627},
      {"phi-icon-currency-dollar", "currency-dollar", 0xE629},
      {"phi-icon-currency-euro", "currency-euro", 0xE62A},
      {"phi-icon-currency-pound", "currency-pound", 0xE035},
      {"phi-icon-currency-yen", "currency-yen", 0xE036},
      {"phi-icon-currency-rupee", "currency-rupee", 0xE037},
      {"phi-icon-currency-bangladeshi", "currency-bangladeshi", 0xE038},
      {"phi-icon-receipt-percent", "receipt-percent", 0xE62B},
      {"phi-icon-receipt-refund", "receipt-refund", 0xE039},
      {"phi-icon-percent-badge", "percent-badge", 0xE03A},
      {"phi-icon-calculator", "calculator", 0xE615},
      {"phi-icon-scale", "scale", 0xE62D},
      // Development and infrastructure
      {"phi-icon-code-bracket", "code-bracket", 0xE62E},
      {"phi-icon-code-bracket-square", "code-bracket-square", 0xE03B},
      {"phi-icon-command-line", "command-line", 0xE62F},
      {"phi-icon-variable", "variable", 0xE03C},
      {"phi-icon-bug-ant", "bug-ant", 0xE638},
      {"phi-icon-puzzle-piece", "puzzle-piece", 0xE63A},
      {"phi-icon-chip", "chip", 0xE7F8},
      {"phi-icon-database", "database", 0xE7C3},
      {"phi-icon-server", "server", 0xE83B},
      {"phi-icon-server-stack", "server-stack", 0xE03D},
      {"phi-icon-cloud", "cloud", 0xE753},            // Cloud
      {"phi-icon-cloud-arrow-up", "cloud-arrow-up", 0xE03E},
      {"phi-icon-cloud-arrow-down", "cloud-arrow-down", 0xE03F},
      // Devices and connectivity
      {"phi-icon-computer-desktop", "computer-desktop", 0xE631},
      {"phi-icon-device-mobile", "device-mobile", 0xE8EA},  // CellPhone
      {"phi-icon-device-tablet", "device-tablet", 0xE632},
      {"phi-icon-wifi", "wifi", 0xE633},
      {"phi-icon-signal", "signal", 0xE634},
      {"phi-icon-signal-slash", "signal-slash", 0xE040},
      {"phi-icon-battery-100", "battery-100", 0xE041},
      {"phi-icon-battery-50", "battery-50", 0xE042},
      {"phi-icon-battery-0", "battery-0", 0xE043},
      {"phi-icon-power", "power", 0xE044},
      {"phi-icon-lightning-bolt", "lightning-bolt", 0xE945},  // LightningBolt
      {"phi-icon-bolt-slash", "bolt-slash", 0xE045},
      // Media and playback
      {"phi-icon-camera", "camera", 0xE722},          // Camera
      {"phi-icon-photograph", "photograph", 0xE91B},  // Photo
      {"phi-icon-film", "film", 0xE714},              // Video
      {"phi-icon-gif", "gif", 0xE046},
      {"phi-icon-video-camera", "video-camera", 0xE61D},
      {"phi-icon-video-camera-slash", "video-camera-slash", 0xE047},
      {"phi-icon-tv", "tv", 0xE63B},
      {"phi-icon-radio", "radio", 0xE63C},
      {"phi-icon-music-note", "music-note", 0xEC4F},  // MusicNote
      {"phi-icon-microphone", "microphone", 0xE61F},
      {"phi-icon-speaker-wave", "speaker-wave", 0xE63D},
      {"phi-icon-speaker-x-mark", "speaker-x-mark", 0xE048},
      {"phi-icon-queue-list", "queue-list", 0xE049},
      {"phi-icon-play", "play", 0xE768},              // Play
      {"phi-icon-play-plain", "play-plain", 0xE04A},
      {"phi-icon-play-pause", "play-pause", 0xE04B},
      {"phi-icon-pause", "pause", 0xE04C},
      {"phi-icon-pause-circle", "pause-circle", 0xE04D},
      {"phi-icon-stop", "stop", 0xE04E},
      {"phi-icon-stop-circle", "stop-circle", 0xE04F},
      {"phi-icon-backward", "backward", 0xE050},
      {"phi-icon-forward", "forward", 0xE051},
      // Design and editing
      {"phi-icon-color-swatch", "color-swatch", 0xE790},  // Color
      {"phi-icon-paint-brush", "paint-brush", 0xE63E},
      {"phi-icon-eye-dropper", "eye-dropper", 0xE052},
      {"phi-icon-scissors", "scissors", 0xE63F},
      {"phi-icon-cursor-arrow-rays", "cursor-arrow-rays", 0xE641},
      {"phi-icon-cursor-arrow-ripple", "cursor-arrow-ripple", 0xE053},
      {"phi-icon-pencil", "pencil", 0xE054},
      {"phi-icon-pencil-square", "pencil-square", 0xE611},
      {"phi-icon-h1", "h1", 0xE055},
      {"phi-icon-h2", "h2", 0xE056},
      {"phi-icon-h3", "h3", 0xE057},
      {"phi-icon-bold", "bold", 0xE058},
      {"phi-icon-italic", "italic", 0xE059},
      {"phi-icon-underline", "underline", 0xE05A},
      {"phi-icon-strikethrough", "strikethrough", 0xE05B},
      {"phi-icon-list-bullet", "list-bullet", 0xE05C},
      {"phi-icon-numbered-list", "numbered-list", 0xE05D},
      {"phi-icon-hashtag", "hashtag", 0xE05E},
      {"phi-icon-link", "link", 0xE05F},
      {"phi-icon-link-slash", "link-slash", 0xE060},
      {"phi-icon-backspace", "backspace", 0xE061},
      {"phi-icon-slash", "slash", 0xE062},
      {"phi-icon-divide", "divide", 0xE063},
      {"phi-icon-equals", "equals", 0xE064},
      // Search and tools
      {"phi-icon-magnifying-glass", "magnifying-glass", 0xE065},
      {"phi-icon-search-circle", "search-circle", 0xE721},  // Search
      {"phi-icon-magnifying-glass-plus", "magnifying-glass-plus", 0xE066},
      {"phi-icon-magnifying-glass-minus", "magnifying-glass-minus", 0xE067},
      {"phi-icon-viewfinder-circle", "viewfinder-circle", 0xE068},
      {"phi-icon-qrcode", "qrcode", 0xED14},          // QRCode
      {"phi-icon-filter", "filter", 0xE71C},          // Filter
      {"phi-icon-adjustments-horizontal", "adjustments-horizontal", 0xE069},
      {"phi-icon-adjustments-vertical", "adjustments-vertical", 0xE06A},
      {"phi-icon-cog", "cog", 0xE713},                // Settings
      {"phi-icon-cog-8-tooth", "cog-8-tooth", 0xE06B},
      {"phi-icon-cog-plain", "cog-plain", 0xE06C},
      {"phi-icon-wrench", "wrench", 0xE06D},
      {"phi-icon-wrench-screwdriver", "wrench-screwdriver", 0xE639},
      // Privacy and security
      {"phi-icon-key", "key", 0xE636},
      {"phi-icon-lock-closed", "lock-closed", 0xE72E},  // Lock
      {"phi-icon-lock-open", "lock-open", 0xE06E},
      {"phi-icon-finger-print", "finger-print", 0xE635},
      {"phi-icon-shield-check", "shield-check", 0xE637},
      {"phi-icon-shield-exclamation", "shield-exclamation", 0xEA18},  // Shield
      {"phi-icon-eye", "eye", 0xE640},
      {"phi-icon-eye-slash", "eye-slash", 0xE06F},
      // Layout and menus
      {"phi-icon-window", "window", 0xE070},
      {"phi-icon-view-columns", "view-columns", 0xE071},
      {"phi-icon-rectangle-group", "rectangle-group", 0xE072},
      {"phi-icon-rectangle-stack", "rectangle-stack", 0xE614},
      {"phi-icon-squares-2x2", "squares-2x2", 0xE607},
      {"phi-icon-view-grid-add", "view-grid-add", 0xE8A9},  // ViewAll
      {"phi-icon-square-2-stack", "square-2-stack", 0xE073},
      {"phi-icon-square-3-stack-3d", "square-3-stack-3d", 0xE074},
      {"phi-icon-cube", "cube", 0xE630},
      {"phi-icon-cube-transparent", "cube-transparent", 0xE8B3},
      {"phi-icon-bars-2", "bars-2", 0xE075},
      {"phi-icon-bars-3", "bars-3", 0xE076},
      {"phi-icon-bars-4", "bars-4", 0xE077},
      {"phi-icon-bars-3-bottom-left", "bars-3-bottom-left", 0xE078},
      {"phi-icon-bars-3-center-left", "bars-3-center-left", 0xE079},
      {"phi-icon-bars-3-bottom-right", "bars-3-bottom-right", 0xE07A},
      {"phi-icon-bars-arrow-up", "bars-arrow-up", 0xE07B},
      {"phi-icon-bars-arrow-down", "bars-arrow-down", 0xE07C},
      {"phi-icon-ellipsis-horizontal", "ellipsis-horizontal", 0xE07D},
      {"phi-icon-ellipsis-horizontal-circle", "ellipsis-horizontal-circle", 0xE07E},
      {"phi-icon-ellipsis-vertical", "ellipsis-vertical", 0xE07F},
      // Actions and status
      {"phi-icon-share", "share", 0xE080},
      {"phi-icon-trash", "trash", 0xE081},
      {"phi-icon-plus", "plus", 0xE082},
      {"phi-icon-minus", "minus", 0xE083},
      {"phi-icon-plus-circle", "plus-circle", 0xE084},
      {"phi-icon-minus-circle", "minus-circle", 0xE085},
      {"phi-icon-check", "check", 0xE086},
      {"phi-icon-check-circle", "check-circle", 0xE087},
      {"phi-icon-check-badge", "check-badge", 0xE608},
      {"phi-icon-x-mark", "x-mark", 0xE088},
      {"phi-icon-x-circle", "x-circle", 0xE089},
      {"phi-icon-no-symbol", "no-symbol", 0xE08A},
      {"phi-icon-exclamation-circle", "exclamation-circle", 0xE08B},
      {"phi-icon-exclamation-triangle", "exclamation-triangle", 0xE08C},
      {"phi-icon-information-circle", "information-circle", 0xE08D},
      {"phi-icon-question-mark-circle", "question-mark-circle", 0xE08E},
      {"phi-icon-lifebuoy", "lifebuoy", 0xE623},
      // Arrows and chevrons
      {"phi-icon-arrow-left", "arrow-left", 0xE08F},
      {"phi-icon-arrow-right", "arrow-right", 0xE090},
      {"phi-icon-arrow-up", "arrow-up", 0xE091},
      {"phi-icon-arrow-down", "arrow-down", 0xE092},
      {"phi-icon-arrow-up-left", "arrow-up-left", 0xE093},
      {"phi-icon-arrow-up-right", "arrow-up-right", 0xE094},
      {"phi-icon-arrow-down-left", "arrow-down-left", 0xE095},
      {"phi-icon-arrow-down-right", "arrow-down-right", 0xE096},
      {"phi-icon-arrow-long-left", "arrow-long-left", 0xE097},
      {"phi-icon-arrow-long-right", "arrow-long-right", 0xE098},
      {"phi-icon-arrow-long-up", "arrow-long-up", 0xE099},
      {"phi-icon-arrow-long-down", "arrow-long-down", 0xE09A},
      {"phi-icon-arrow-left-circle", "arrow-left-circle", 0xE09B},
      {"phi-icon-arrow-right-circle", "arrow-right-circle", 0xE09C},
      {"phi-icon-arrow-up-circle", "arrow-up-circle", 0xE09D},
      {"phi-icon-arrow-down-circle", "arrow-down-circle", 0xE09E},
      {"phi-icon-arrow-trending-up", "arrow-trending-up", 0xE62C},
      {"phi-icon-arrow-trending-down", "arrow-trending-down", 0xE09F},
      {"phi-icon-arrows-right-left", "arrows-right-left", 0xE0A0},
      {"phi-icon-arrows-up-down", "arrows-up-down", 0xE0A1},
      {"phi-icon-arrows-pointing-in", "arrows-pointing-in", 0xE0A2},
      {"phi-icon-arrows-pointing-out", "arrows-pointing-out", 0xE0A3},
      {"phi-icon-arrow-path", "arrow-path", 0xE0A4},
      {"phi-icon-arrow-path-rounded-square", "arrow-path-rounded-square", 0xE0A5},
      {"phi-icon-arrow-up-tray", "arrow-up-tray", 0xE0A6},
      {"phi-icon-arrow-down-tray", "arrow-down-tray", 0xE0A7},
      {"phi-icon-arrow-up-on-square", "arrow-up-on-square", 0xE0A8},
      {"phi-icon-arrow-down-on-square", "arrow-down-on-square", 0xE0A9},
      {"phi-icon-arrow-up-on-square-stack", "arrow-up-on-square-stack", 0xE0AA},
      {"phi-icon-arrow-down-on-square-stack", "arrow-down-on-square-stack", 0xE0AB},
      {"phi-icon-arrow-top-right-on-square", "arrow-top-right-on-square", 0xE0AC},
      {"phi-icon-arrow-left-start-on-rectangle", "arrow-left-start-on-rectangle", 0xE0AD},
      {"phi-icon-arrow-left-end-on-rectangle", "arrow-left-end-on-rectangle", 0xE0AE},
      {"phi-icon-arrow-right-start-on-rectangle", "arrow-right-start-on-rectangle", 0xE0AF},
      {"phi-icon-arrow-right-end-on-rectangle", "arrow-right-end-on-rectangle", 0xE0B0},
      {"phi-icon-arrow-uturn-left", "arrow-uturn-left", 0xE0B1},
      {"phi-icon-arrow-uturn-right", "arrow-uturn-right", 0xE0B2},
      {"phi-icon-arrow-uturn-up", "arrow-uturn-up", 0xE0B3},
      {"phi-icon-arrow-uturn-down", "arrow-uturn-down", 0xE0B4},
      {"phi-icon-arrow-turn-up-left", "arrow-turn-up-left", 0xE0B5},
      {"phi-icon-arrow-turn-up-right", "arrow-turn-up-right", 0xE0B6},
      {"phi-icon-arrow-turn-down-left", "arrow-turn-down-left", 0xE0B7},
      {"phi-icon-arrow-turn-down-right", "arrow-turn-down-right", 0xE0B8},
      {"phi-icon-arrow-turn-left-up", "arrow-turn-left-up", 0xE0B9},
      {"phi-icon-arrow-turn-left-down", "arrow-turn-left-down", 0xE0BA},
      {"phi-icon-arrow-turn-right-up", "arrow-turn-right-up", 0xE0BB},
      {"phi-icon-arrow-turn-right-down", "arrow-turn-right-down", 0xE0BC},
      {"phi-icon-chevron-left", "chevron-left", 0xE0BD},
      {"phi-icon-chevron-right", "chevron-right", 0xE0BE},
      {"phi-icon-chevron-up", "chevron-up", 0xE0BF},
      {"phi-icon-chevron-down", "chevron-down", 0xE0C0},
      {"phi-icon-chevron-up-down", "chevron-up-down", 0xE0C1},
      {"phi-icon-chevron-double-left", "chevron-double-left", 0xE0C2},
      {"phi-icon-chevron-double-right", "chevron-double-right", 0xE0C3},
      {"phi-icon-chevron-double-up", "chevron-double-up", 0xE0C4},
      {"phi-icon-chevron-double-down", "chevron-double-down", 0xE0C5},
      // Characters
      {"phi-icon-number-1", "1", L'1'},
      {"phi-icon-number-2", "2", L'2'},
      {"phi-icon-number-3", "3", L'3'},
      {"phi-icon-number-4", "4", L'4'},
      {"phi-icon-number-5", "5", L'5'},
      {"phi-icon-number-6", "6", L'6'},
      {"phi-icon-number-7", "7", L'7'},
      {"phi-icon-number-8", "8", L'8'},
      {"phi-icon-number-9", "9", L'9'},
      {"phi-icon-number-0", "0", L'0'},
      {"phi-icon-letter-a", "A", L'A'},
      {"phi-icon-letter-b", "B", L'B'},
      {"phi-icon-letter-c", "C", L'C'},
      {"phi-icon-letter-d", "D", L'D'},
      {"phi-icon-letter-e", "E", L'E'},
      {"phi-icon-letter-f", "F", L'F'},
      {"phi-icon-letter-g", "G", L'G'},
      {"phi-icon-letter-h", "H", L'H'},
      {"phi-icon-letter-i", "I", L'I'},
      {"phi-icon-letter-j", "J", L'J'},
      {"phi-icon-letter-k", "K", L'K'},
      {"phi-icon-letter-l", "L", L'L'},
      {"phi-icon-letter-m", "M", L'M'},
      {"phi-icon-letter-n", "N", L'N'},
      {"phi-icon-letter-o", "O", L'O'},
      {"phi-icon-letter-p", "P", L'P'},
      {"phi-icon-letter-q", "Q", L'Q'},
      {"phi-icon-letter-r", "R", L'R'},
      {"phi-icon-letter-s", "S", L'S'},
      {"phi-icon-letter-t", "T", L'T'},
      {"phi-icon-letter-u", "U", L'U'},
      {"phi-icon-letter-v", "V", L'V'},
      {"phi-icon-letter-w", "W", L'W'},
      {"phi-icon-letter-x", "X", L'X'},
      {"phi-icon-letter-y", "Y", L'Y'},
      {"phi-icon-letter-z", "Z", L'Z'},
      {"phi-icon-question-mark", "?", 0xE897},        // Help
      {"phi-icon-exclamation-mark", "!", 0xE8C9},     // Important
      {"phi-icon-tilde", "~", L'~'},
      {"phi-icon-backtick", "`", L'`'},
  });
  return *icons;
}

std::string PhiIconCatalogGlyph(const std::string& id) {
  for (const PhiCatalogIcon& icon : PhiIconCatalogAll()) {
    if (id == icon.id) {
      const std::wstring wide(1, icon.glyph);
      return base::WideToUTF8(wide);
    }
  }
  return std::string();
}

const PhiIconInkBox& PhiCatalogInkBox(const PhiMacIcon& icon) {
  // Measured once per mask (keyed by its pixel buffer, which the catalog
  // owns for the process lifetime) — a 48x48 scan is nothing next to the
  // paint it saves from re-measuring.
  static base::NoDestructor<std::map<const unsigned char*, PhiIconInkBox>>
      boxes;
  auto it = boxes->find(icon.alpha);
  if (it != boxes->end()) {
    return it->second;
  }
  PhiIconInkBox box = {icon.width, icon.height, -1, -1};
  for (int y = 0; y < icon.height; ++y) {
    for (int x = 0; x < icon.width; ++x) {
      // SAFETY: `alpha` is a width*height array by construction, and x/y
      // walk it in bounds.
      if (UNSAFE_BUFFERS(icon.alpha[y * icon.width + x]) > 32) {
        box.left = std::min(box.left, x);
        box.top = std::min(box.top, y);
        box.right = std::max(box.right, x);
        box.bottom = std::max(box.bottom, y);
      }
    }
  }
  if (box.right < box.left || box.bottom < box.top) {
    box = {0, 0, icon.width - 1, icon.height - 1};  // Blank: fit the canvas.
  }
  return boxes->emplace(icon.alpha, box).first->second;
}

bool PhiIsPrivateGlyph(const std::wstring& text) {
  return !text.empty() && text.front() >= 0xE000 && text.front() <= 0xF8FF;
}

namespace {

// The artwork a stand-in glyph names: the Phi catalog's, or an agent
// brand mark's (phi_agent_icons.h) — the same draw sites serve both.
const PhiMacIcon* MaskForGlyph(const std::wstring& text) {
  if (const PhiMacIcon* mask = PhiCatalogMaskForGlyph(text)) {
    return mask;
  }
  return PhiAgentIconMaskForGlyph(text);
}

// The catalog entry a stand-in glyph names (null for an agent mark, an
// emoji or initials).
const PhiCatalogIcon* CatalogForGlyph(const std::wstring& text) {
  if (text.size() != 1) {
    return nullptr;
  }
  for (const PhiCatalogIcon& icon : PhiIconCatalogAll()) {
    if (icon.glyph == text.front()) {
      return &icon;
    }
  }
  return nullptr;
}

}  // namespace

bool PhiDrawCatalogArtwork(HDC dc,
                           const RECT& rc,
                           const std::wstring& text,
                           int px,
                           COLORREF ink) {
  const PhiMacIcon* mask = MaskForGlyph(text);
  if (!mask || px <= 0) {
    return false;
  }
  const std::vector<unsigned char> bgra = PhiTintedIconBgra(*mask, ink, px);
  const int x = rc.left + ((rc.right - rc.left) - px) / 2;
  const int y = rc.top + ((rc.bottom - rc.top) - px) / 2;
  const RECT dest = {x, y, x + px, y + px};
  return PhiBlendBgra(dc, dest, bgra.data(), px, px);
}

bool PhiDrawCatalogIcon(HDC dc,
                        const RECT& rc,
                        const std::wstring& text,
                        int ink_size,
                        COLORREF ink) {
  const PhiMacIcon* mask = MaskForGlyph(text);
  if (!mask || ink_size <= 0 || text.empty()) {
    return false;
  }
  const PhiIconInkBox& box = PhiCatalogInkBox(*mask);
  const int ink_w = box.right - box.left + 1;
  const int ink_h = box.bottom - box.top + 1;
  const int span = std::max(ink_w, ink_h);
  if (span <= 0) {
    return false;
  }
  int canvas = 0;
  const PhiCatalogIcon* catalog_icon = CatalogForGlyph(text);
  if (catalog_icon && std::string_view(catalog_icon->name).size() == 1) {
    // The catalog's letters, numbers and punctuation are TYPE, not pictures:
    // their imagesets hold a glyph at its own cap height (22 of the 48px
    // mask, the same for every one of them) inside the shared canvas, and
    // fitting THAT ink to an icon's span would set a "7" as tall as a cube.
    // They keep the canvas relation the Mac draws them with — a pictorial
    // icon covers about five eighths of it, and a fifth more again brings
    // the cap to about five sixths of an icon: type BESIDE the icons rather
    // than small print under them. Their stand-in glyph is the character
    // itself for letters and digits; the catalog name also identifies marks.
    canvas = ink_size * 48 / 25;
    // …with a floor. A mark drawn to that shared cap height can still be a
    // speck — the backtick's ink is five mask pixels — and a Space wearing
    // one would read as damage rather than as a character. Nothing in the
    // strip goes below half an icon.
    const double rendered = static_cast<double>(span) * canvas / mask->width;
    const double floor_span = ink_size * 0.55;
    if (rendered < floor_span) {
      canvas = static_cast<int>(
          std::lround(floor_span * mask->width / span));
    }
  } else {
    // The imagesets are 20x20 canvases holding a 16x16 drawing
    // (`translate(2 2) scale(0.8)` in every SVG), and each shape then covers
    // a different part of THAT: the cog fills it, the grid stops short.
    // Fitting the canvas to a slot therefore renders a row of unequal
    // icons. Fit the INK instead and they all read as one size — the Mac
    // reaches the same place from the other end, normalizing its agent
    // imagesets so every glyph's ink spans 42 of 54 and one ratio serves
    // them all (AgentDriverBadge.assetInkRatio).
    canvas = static_cast<int>(std::lround(static_cast<double>(ink_size) *
                                          mask->width / span));
  }
  canvas = std::max(1, canvas);
  const std::vector<unsigned char> bgra =
      PhiTintedIconBgra(*mask, ink, canvas);
  // Placed by the INK's centre, not the canvas's: a glyph is not always
  // centred in its imageset (the "7" sits a pixel to the left of its own),
  // and rounding the canvas into place instead would tilt it further.
  const double scale = static_cast<double>(canvas) / mask->width;
  const int x = (rc.left + rc.right) / 2 -
                static_cast<int>(std::lround((box.left + box.right + 1) / 2.0 *
                                             scale));
  const int y = (rc.top + rc.bottom) / 2 -
                static_cast<int>(std::lround((box.top + box.bottom + 1) / 2.0 *
                                             scale));
  const RECT dest = {x, y, x + canvas, y + canvas};
  return PhiBlendBgra(dc, dest, bgra.data(), canvas, canvas);
}

bool PhiFaviconLooksSame(const std::vector<unsigned char>& sharp,
                         int sharp_w,
                         int sharp_h,
                         const std::vector<unsigned char>& live,
                         int live_w,
                         int live_h) {
  if (sharp_w <= live_w || sharp_h <= live_h || live_w <= 0 || live_h <= 0 ||
      sharp.size() != static_cast<size_t>(sharp_w) * sharp_h * 4 ||
      live.size() != static_cast<size_t>(live_w) * live_h * 4) {
    return false;
  }
  // Only the same shape: a wide image squeezed into a square says nothing.
  if (static_cast<int64_t>(sharp_w) * live_h !=
      static_cast<int64_t>(sharp_h) * live_w) {
    return false;
  }
  // An exact area-weighted box filter, at any ratio: each live pixel covers
  // `ratio` sharp pixels per axis, the edge ones in part. (Point samples at a
  // ratio like 48 -> 32 differed from a real resample by up to 112 of 255,
  // and the threshold below would reject the same picture.)
  struct Tap {
    int index;
    double weight;
  };
  const auto taps_for = [](int sharp_px, int live_px) {
    const double ratio = static_cast<double>(sharp_px) / live_px;
    std::vector<std::vector<Tap>> taps(static_cast<size_t>(live_px));
    for (int out = 0; out < live_px; ++out) {
      const double from = out * ratio;
      const double to = (out + 1) * ratio;
      const int last = std::min(sharp_px, static_cast<int>(std::ceil(to)));
      for (int in = static_cast<int>(std::floor(from)); in < last; ++in) {
        const double overlap =
            std::min(to, in + 1.0) - std::max(from, static_cast<double>(in));
        if (overlap > 0) {
          taps[static_cast<size_t>(out)].push_back({in, overlap});
        }
      }
    }
    return taps;
  };
  const std::vector<std::vector<Tap>> taps_x = taps_for(sharp_w, live_w);
  const std::vector<std::vector<Tap>> taps_y = taps_for(sharp_h, live_h);
  const double area = (static_cast<double>(sharp_w) / live_w) *
                      (static_cast<double>(sharp_h) / live_h);
  int64_t total = 0;
  int largest = 0;
  for (int y = 0; y < live_h; ++y) {
    for (int x = 0; x < live_w; ++x) {
      double sum[4] = {0, 0, 0, 0};
      for (const Tap& ty : taps_y[static_cast<size_t>(y)]) {
        for (const Tap& tx : taps_x[static_cast<size_t>(x)]) {
          const size_t at =
              (static_cast<size_t>(ty.index) * sharp_w + tx.index) * 4;
          const double weight = ty.weight * tx.weight;
          for (int c = 0; c < 4; ++c) {
            sum[c] += sharp[at + c] * weight;
          }
        }
      }
      const size_t at = (static_cast<size_t>(y) * live_w + x) * 4;
      int diff = 0;
      for (int c = 0; c < 4; ++c) {
        const int averaged = static_cast<int>(sum[c] / area + 0.5);
        diff = std::max(diff, std::abs(averaged - live[at + c]));
      }
      total += diff;
      largest = std::max(largest, diff);
    }
  }
  const int pixels = live_w * live_h;
  // The same picture resampled two ways moves edge pixels a little (at most
  // 55 of 255 over Lanczos, bicubic, bilinear and box scalers, at 64 -> 32,
  // 64/48/32 -> 16, 48 -> 32, 64 -> 48, 96 -> 32); a changed picture flips
  // some pixel almost entirely (a badge digit 6 -> 8: at least 73 at 16 px,
  // 185 at 32 px). A COUNT of changed pixels could not tell those apart at
  // 16 px; the largest change can.
  return largest <= 64 && total <= static_cast<int64_t>(pixels) * 16;
}

}  // namespace phi_client
