// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_screenshot_media.h"

#include <algorithm>
#include <atomic>
#include <cwctype>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

#include "base/logging.h"
#include "base/no_destructor.h"
#include "base/strings/utf_string_conversions.h"
#include "base/values.h"
#include "client/phi_file_io.h"
#include "client/phi_screenshot_render.h"

namespace phi_client {

namespace {

constexpr int kThumbnailMax = 800;  // The Mac's previewMaxDimension.
constexpr int kDocumentVersion = 1;

// --- JSON ---------------------------------------------------------------

const char* KindName(PhiAnnotationKind kind) {
  return PhiAnnotationKindName(kind);
}

bool KindFromName(const std::string& name, PhiAnnotationKind* kind) {
  for (const PhiAnnotationKind candidate :
       {PhiAnnotationKind::kArrow, PhiAnnotationKind::kFreehand,
        PhiAnnotationKind::kText, PhiAnnotationKind::kRectangle,
        PhiAnnotationKind::kEllipse, PhiAnnotationKind::kBlur}) {
    if (name == KindName(candidate)) {
      *kind = candidate;
      return true;
    }
  }
  return false;
}

base::DictValue PointToDict(const PhiPointF& p) {
  base::DictValue out;
  out.Set("x", p.x);
  out.Set("y", p.y);
  return out;
}

PhiPointF PointFromDict(const base::DictValue* dict) {
  PhiPointF p;
  if (dict) {
    p.x = dict->FindDouble("x").value_or(0);
    p.y = dict->FindDouble("y").value_or(0);
  }
  return p;
}

base::DictValue AnnotationToDict(const PhiAnnotation& a) {
  base::DictValue out;
  out.Set("kind", KindName(a.kind));
  base::DictValue frame;
  frame.Set("left", a.frame.left);
  frame.Set("top", a.frame.top);
  frame.Set("right", a.frame.right);
  frame.Set("bottom", a.frame.bottom);
  out.Set("frame", std::move(frame));
  out.Set("from", PointToDict(a.from));
  out.Set("to", PointToDict(a.to));
  base::ListValue points;
  for (const PhiPointF& p : a.points) {
    points.Append(PointToDict(p));
  }
  out.Set("points", std::move(points));
  out.Set("color", static_cast<double>(a.color));
  out.Set("stroke", a.stroke);
  out.Set("fill", a.fill);
  out.Set("fontSize", a.font_size);
  out.Set("text", base::WideToUTF8(a.text));
  return out;
}

bool AnnotationFromDict(const base::DictValue& dict, PhiAnnotation* out) {
  const std::string* kind = dict.FindString("kind");
  PhiAnnotation a;
  if (!kind || !KindFromName(*kind, &a.kind)) {
    return false;
  }
  if (const base::DictValue* frame = dict.FindDict("frame")) {
    a.frame.left = frame->FindDouble("left").value_or(0);
    a.frame.top = frame->FindDouble("top").value_or(0);
    a.frame.right = frame->FindDouble("right").value_or(0);
    a.frame.bottom = frame->FindDouble("bottom").value_or(0);
  }
  a.from = PointFromDict(dict.FindDict("from"));
  a.to = PointFromDict(dict.FindDict("to"));
  if (const base::ListValue* points = dict.FindList("points")) {
    for (const base::Value& value : *points) {
      if (const base::DictValue* p = value.GetIfDict()) {
        a.points.push_back(PointFromDict(p));
      }
    }
  }
  a.color = static_cast<uint32_t>(
      dict.FindDouble("color").value_or(static_cast<double>(a.color)));
  a.stroke = dict.FindDouble("stroke").value_or(a.stroke);
  a.fill = dict.FindBool("fill").value_or(false);
  a.font_size = dict.FindDouble("fontSize").value_or(a.font_size);
  if (const std::string* text = dict.FindString("text")) {
    a.text = base::UTF8ToWide(*text);
  }
  *out = std::move(a);
  return true;
}

// --- Paths ----------------------------------------------------------------

std::wstring Join(const std::wstring& a, const std::wstring& b) {
  return a + L"\\" + b;
}

bool FileExists(const std::wstring& path) {
  return ::GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

void EnsureDirectory(const std::wstring& path) {
  ::CreateDirectoryW(path.c_str(), nullptr);
}

void RemoveFolder(const std::wstring& folder) {
  WIN32_FIND_DATAW data;
  HANDLE find = ::FindFirstFileW(Join(folder, L"*").c_str(), &data);
  if (find != INVALID_HANDLE_VALUE) {
    do {
      const std::wstring name = data.cFileName;
      if (name == L"." || name == L"..") {
        continue;
      }
      ::DeleteFileW(Join(folder, name).c_str());
    } while (::FindNextFileW(find, &data));
    ::FindClose(find);
  }
  ::RemoveDirectoryW(folder.c_str());
}

int64_t NowMs() {
  FILETIME ft;
  ::GetSystemTimeAsFileTime(&ft);
  ULARGE_INTEGER u;
  u.LowPart = ft.dwLowDateTime;
  u.HighPart = ft.dwHighDateTime;
  // 100 ns since 1601 → ms since 1970.
  return static_cast<int64_t>((u.QuadPart - 116444736000000000ULL) / 10000);
}

std::string NewId() {
  GUID guid;
  if (::CoCreateGuid(&guid) != S_OK) {
    return std::to_string(NowMs());
  }
  wchar_t buffer[64] = {};
  ::StringFromGUID2(guid, buffer, 64);
  std::wstring text = buffer;
  std::string out;
  for (const wchar_t c : text) {
    if (c != L'{' && c != L'}') {
      out.push_back(static_cast<char>(std::towlower(c)));
    }
  }
  return out;
}

// --- The rendering worker ---------------------------------------------------

struct Job {
  std::wstring folder;
  std::string id;
  PhiScreenshotDocument::State state;
  std::string png;  // The original to decode instead of `state` (a new item).
  bool edited = false;
};

std::mutex g_mutex;
std::map<std::string, Job>& Pending() {
  static base::NoDestructor<std::map<std::string, Job>> pending;
  return *pending;
}
std::map<std::string, int>& Revisions() {
  static base::NoDestructor<std::map<std::string, int>> revisions;
  return *revisions;
}
bool g_worker_running = false;
std::atomic<uint64_t> g_changes{0};

void Render(const Job& job) {
  PhiScreenshotDocument::State state = job.state;
  if (!job.png.empty()) {
    state.image = PhiScreenshotDecodePng(job.png);
    state.annotations.clear();
  }
  if (!state.image) {
    return;
  }
  PhiScreenshotPainter painter;
  PhiScreenshotImage flat;
  if (!painter.Flatten(state, &flat, /*opaque=*/false)) {
    return;
  }
  if (job.edited) {
    std::string png;
    if (PhiScreenshotEncodePng(flat, &png)) {
      PhiWriteFileAtomic(Join(job.folder, L"flattened.png"), png);
    }
  } else {
    PhiRemoveFileIfPresent(Join(job.folder, L"flattened.png"));
  }
  const PhiScreenshotImageRef thumb = PhiDownscaleImage(
      std::make_shared<PhiScreenshotImage>(std::move(flat)), kThumbnailMax);
  std::string png;
  if (thumb && PhiScreenshotEncodePng(*thumb, &png) &&
      PhiWriteFileAtomic(Join(job.folder, L"thumbnail.png"), png)) {
    std::lock_guard<std::mutex> lock(g_mutex);
    ++Revisions()[job.id];
    ++g_changes;
  }
}

void WorkerMain() {
  const HRESULT com = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  for (;;) {
    Job job;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      auto& pending = Pending();
      if (pending.empty()) {
        g_worker_running = false;
        break;
      }
      auto it = pending.begin();
      job = std::move(it->second);
      pending.erase(it);
    }
    Render(job);
  }
  if (SUCCEEDED(com)) {
    ::CoUninitialize();
  }
}

// The newest job per item wins; a worker thread runs while any is pending.
void Enqueue(Job job) {
  bool start = false;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    const std::string id = job.id;
    Pending()[id] = std::move(job);
    if (!g_worker_running) {
      g_worker_running = true;
      start = true;
    }
  }
  if (start) {
    std::thread(&WorkerMain).detach();
  }
}

}  // namespace

std::wstring PhiMediaItem::DisplayTitle() const {
  if (!title.empty()) {
    return title;
  }
  return base::UTF8ToWide(source_url);
}

bool PhiMediaItem::Matches(const std::wstring& query) const {
  // A case-insensitive substring of the title or the source URL (the Mac's
  // search also reads the URL decoded; the stored form is what is shown).
  const auto find = [&](const std::wstring& text) {
    if (text.size() < query.size()) {
      return false;
    }
    for (size_t i = 0; i + query.size() <= text.size(); ++i) {
      if (::CompareStringOrdinal(text.c_str() + i,
                                 static_cast<int>(query.size()),
                                 query.c_str(),
                                 static_cast<int>(query.size()),
                                 TRUE) == CSTR_EQUAL) {
        return true;
      }
    }
    return false;
  };
  return find(title) || find(base::UTF8ToWide(source_url));
}

// static
PhiScreenshotMedia& PhiScreenshotMedia::Get() {
  static PhiScreenshotMedia* const instance = new PhiScreenshotMedia();
  return *instance;
}

void PhiScreenshotMedia::SetRoot(const std::wstring& root) {
  if (root == root_) {
    return;
  }
  root_ = root;
  loaded_ = false;
  items_.clear();
}

std::wstring PhiScreenshotMedia::FolderOf(const std::string& id) const {
  return Join(root_, base::UTF8ToWide(id));
}

void PhiScreenshotMedia::LoadIfNeeded() {
  if (loaded_ || root_.empty()) {
    return;
  }
  loaded_ = true;
  std::vector<PhiMediaItem> loaded;
  WIN32_FIND_DATAW data;
  HANDLE find = ::FindFirstFileW(Join(root_, L"*").c_str(), &data);
  if (find != INVALID_HANDLE_VALUE) {
    do {
      const std::wstring name = data.cFileName;
      if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
          name.empty() || name[0] == L'.') {
        continue;
      }
      const std::wstring folder = Join(root_, name);
      if (!FileExists(Join(folder, L"original.png"))) {
        continue;
      }
      base::DictValue dict;
      if (PhiReadJsonFile(Join(folder, L"document.json"), &dict) !=
          PhiJsonFileStatus::kOk) {
        continue;
      }
      PhiMediaItem item;
      item.id = base::WideToUTF8(name);
      item.created_ms = static_cast<int64_t>(
          dict.FindDouble("createdAt").value_or(0));
      item.modified_ms = static_cast<int64_t>(
          dict.FindDouble("modifiedAt").value_or(0));
      if (const std::string* url = dict.FindString("sourceURL")) {
        item.source_url = *url;
      }
      if (const std::string* title = dict.FindString("title")) {
        item.title = base::UTF8ToWide(*title);
      }
      const std::string* kind = dict.FindString("kind");
      item.area = kind && *kind == "area";
      item.dpr = dict.FindDouble("dpr").value_or(2);
      item.orig_w = dict.FindInt("origW").value_or(0);
      item.orig_h = dict.FindInt("origH").value_or(0);
      item.crop_x = dict.FindInt("cropX").value_or(0);
      item.crop_y = dict.FindInt("cropY").value_or(0);
      item.crop_w = dict.FindInt("cropW").value_or(item.orig_w);
      item.crop_h = dict.FindInt("cropH").value_or(item.orig_h);
      item.edited = dict.FindBool("edited").value_or(false);
      loaded.push_back(std::move(item));
    } while (::FindNextFileW(find, &data));
    ::FindClose(find);
  }
  std::sort(loaded.begin(), loaded.end(),
            [](const PhiMediaItem& a, const PhiMediaItem& b) {
              return a.created_ms > b.created_ms;
            });
  // Keep captures added while this ran (none can: one thread), then fill
  // in thumbnails a quit left unwritten.
  items_ = std::move(loaded);
  for (const PhiMediaItem& item : items_) {
    if (!FileExists(Join(FolderOf(item.id), L"thumbnail.png"))) {
      PhiMediaEditable editable;
      if (LoadEditable(item.id, &editable)) {
        Job job;
        job.folder = FolderOf(item.id);
        job.id = item.id;
        job.state.image = editable.image;
        job.state.annotations = editable.annotations;
        job.edited = item.edited;
        Enqueue(std::move(job));
      }
    }
  }
}

const PhiMediaItem* PhiScreenshotMedia::Find(const std::string& id) const {
  for (const PhiMediaItem& item : items_) {
    if (item.id == id) {
      return &item;
    }
  }
  return nullptr;
}

std::vector<const PhiMediaItem*> PhiScreenshotMedia::Matching(
    const std::wstring& query) const {
  std::wstring trimmed = query;
  while (!trimmed.empty() && iswspace(trimmed.back())) {
    trimmed.pop_back();
  }
  size_t lead = 0;
  while (lead < trimmed.size() && iswspace(trimmed[lead])) {
    ++lead;
  }
  trimmed.erase(0, lead);
  std::vector<const PhiMediaItem*> out;
  for (const PhiMediaItem& item : items_) {
    if (trimmed.empty() || item.Matches(trimmed)) {
      out.push_back(&item);
    }
  }
  return out;
}

bool PhiScreenshotMedia::WriteDocument(
    const PhiMediaItem& item,
    const std::vector<PhiAnnotation>& annotations) {
  base::DictValue dict;
  dict.Set("id", item.id);
  dict.Set("createdAt", static_cast<double>(item.created_ms));
  dict.Set("modifiedAt", static_cast<double>(item.modified_ms));
  dict.Set("sourceURL", item.source_url);
  dict.Set("title", base::WideToUTF8(item.title));
  dict.Set("kind", item.area ? "area" : "fullPage");
  dict.Set("dpr", item.dpr);
  dict.Set("origW", item.orig_w);
  dict.Set("origH", item.orig_h);
  dict.Set("cropX", item.crop_x);
  dict.Set("cropY", item.crop_y);
  dict.Set("cropW", item.crop_w);
  dict.Set("cropH", item.crop_h);
  dict.Set("edited", item.edited);
  base::ListValue list;
  for (const PhiAnnotation& a : annotations) {
    list.Append(AnnotationToDict(a));
  }
  dict.Set("annotations", std::move(list));
  return PhiWriteJsonFile(Join(FolderOf(item.id), L"document.json"),
                          std::move(dict), kDocumentVersion);
}

std::string PhiScreenshotMedia::Add(const std::string& png,
                                    const std::string& source_url,
                                    const std::wstring& title,
                                    bool area,
                                    double dpr) {
  if (root_.empty()) {
    return std::string();
  }
  const PhiPngInfo info = PhiScreenshotValidatePng(png);
  if (!info.ok) {
    return std::string();
  }
  LoadIfNeeded();
  EnsureDirectory(root_);
  PhiMediaItem item;
  item.id = NewId();
  item.created_ms = item.modified_ms = NowMs();
  item.source_url = source_url;
  item.title = title;
  item.area = area;
  item.dpr = dpr;
  item.orig_w = item.crop_w = info.width;
  item.orig_h = item.crop_h = info.height;
  EnsureDirectory(FolderOf(item.id));
  if (!PhiWriteFileAtomic(Join(FolderOf(item.id), L"original.png"), png) ||
      !WriteDocument(item, {})) {
    LOG(WARNING) << "[PhiClient] Media: could not write a new item";
    RemoveFolder(FolderOf(item.id));
    return std::string();
  }
  const std::string id = item.id;
  items_.insert(items_.begin(), std::move(item));
  Job job;
  job.folder = FolderOf(id);
  job.id = id;
  job.png = png;
  Enqueue(std::move(job));
  return id;
}

void PhiScreenshotMedia::Save(const std::string& id,
                              const PhiScreenshotDocument::State& state) {
  PhiMediaItem* item = nullptr;
  for (PhiMediaItem& candidate : items_) {
    if (candidate.id == id) {
      item = &candidate;
    }
  }
  if (!item || !state.image) {
    return;
  }
  item->crop_x = state.crop_x;
  item->crop_y = state.crop_y;
  item->crop_w = state.image->width;
  item->crop_h = state.image->height;
  item->edited = !state.annotations.empty() || item->crop_x != 0 ||
                 item->crop_y != 0 || item->crop_w != item->orig_w ||
                 item->crop_h != item->orig_h;
  item->modified_ms = NowMs();
  WriteDocument(*item, state.annotations);
  Job job;
  job.folder = FolderOf(id);
  job.id = id;
  job.state = state;
  job.edited = item->edited;
  Enqueue(std::move(job));
}

void PhiScreenshotMedia::Delete(const std::string& id) {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    Pending().erase(id);
    Revisions().erase(id);
  }
  const std::wstring folder = FolderOf(id);
  items_.erase(std::remove_if(items_.begin(), items_.end(),
                              [&](const PhiMediaItem& item) {
                                return item.id == id;
                              }),
               items_.end());
  RemoveFolder(folder);
  ++g_changes;
}

bool PhiScreenshotMedia::LoadEditable(const std::string& id,
                                      PhiMediaEditable* out) {
  const PhiMediaItem* item = Find(id);
  if (!item) {
    return false;
  }
  std::string png;
  if (!PhiReadFileBytes(Join(FolderOf(id), L"original.png"), &png)) {
    return false;
  }
  PhiScreenshotImageRef image = PhiScreenshotDecodePng(png);
  if (!image) {
    return false;
  }
  if (item->crop_w > 0 && item->crop_h > 0 &&
      (item->crop_w != image->width || item->crop_h != image->height ||
       item->crop_x != 0 || item->crop_y != 0)) {
    if (PhiScreenshotImageRef cropped = PhiCropImage(
            *image, PhiRectF{static_cast<double>(item->crop_x),
                             static_cast<double>(item->crop_y),
                             static_cast<double>(item->crop_x + item->crop_w),
                             static_cast<double>(item->crop_y + item->crop_h)})) {
      image = std::move(cropped);
    }
  }
  base::DictValue dict;
  std::vector<PhiAnnotation> annotations;
  if (PhiReadJsonFile(Join(FolderOf(id), L"document.json"), &dict) ==
      PhiJsonFileStatus::kOk) {
    if (const base::ListValue* list = dict.FindList("annotations")) {
      for (const base::Value& value : *list) {
        PhiAnnotation a;
        if (const base::DictValue* entry = value.GetIfDict();
            entry && AnnotationFromDict(*entry, &a)) {
          annotations.push_back(std::move(a));
        }
      }
    }
  }
  out->image = std::move(image);
  out->annotations = std::move(annotations);
  out->crop_x = item->crop_x;
  out->crop_y = item->crop_y;
  out->dpr = item->dpr;
  out->title = item->DisplayTitle();
  return true;
}

PhiScreenshotImageRef PhiScreenshotMedia::Thumbnail(const std::string& id,
                                                    int* revision) {
  struct Cached {
    int revision = -1;
    uint64_t missing_at = ~0ull;
    PhiScreenshotImageRef image;
  };
  static base::NoDestructor<std::map<std::string, Cached>> cache;
  int current = 0;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    const auto it = Revisions().find(id);
    current = it == Revisions().end() ? 0 : it->second;
  }
  Cached& entry = (*cache)[id];
  if (entry.image && entry.revision == current) {
    *revision = current;
    return entry.image;
  }
  if (!entry.image && entry.missing_at == g_changes.load()) {
    return nullptr;  // Not written, and nothing finished since we looked.
  }
  std::string png;
  if (PhiReadFileBytes(Join(FolderOf(id), L"thumbnail.png"), &png)) {
    if (PhiScreenshotImageRef image = PhiScreenshotDecodePng(png)) {
      entry.image = std::move(image);
      entry.revision = current;
      entry.missing_at = ~0ull;
      *revision = current;
      return entry.image;
    }
  }
  entry.image = nullptr;
  entry.missing_at = g_changes.load();
  return nullptr;
}

PhiScreenshotImageRef PhiScreenshotMedia::ShareImage(const std::string& id,
                                                     std::string* png) {
  PhiMediaEditable editable;
  const PhiMediaItem* item = Find(id);
  if (!item || !LoadEditable(id, &editable)) {
    return nullptr;
  }
  if (!item->edited) {
    PhiReadFileBytes(Join(FolderOf(id), L"original.png"), png);
    return editable.image;
  }
  // Edited: rendered here, on the user's explicit Copy, so the image is
  // never older than the last save.
  PhiScreenshotDocument::State state;
  state.image = editable.image;
  state.annotations = editable.annotations;
  PhiScreenshotPainter painter;
  auto flat = std::make_shared<PhiScreenshotImage>();
  if (!painter.Flatten(state, flat.get(), /*opaque=*/false)) {
    return nullptr;
  }
  PhiScreenshotEncodePng(*flat, png);
  return flat;
}

uint64_t PhiScreenshotMedia::change_count() const {
  return g_changes.load();
}

}  // namespace phi_client
