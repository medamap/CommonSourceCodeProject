#include "media_picker.hpp"

#include "../include/neo/scale.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <system_error>
#include <utility>

namespace neo::gui {
namespace {

namespace stdfs = std::filesystem;

// TEM-0164: the boss found the letters of the picker too large on the
// real machine, so the picker scales its own derivation by 0.75.  The
// factor lives here only: the menu keeps its own base multiplier
// (TEM-0163) and the two do not follow each other.
constexpr double kPickerScaleFactor = 0.75;

// The clock of the double tap window (used when the host does not stamp the
// pointer event).
std::uint64_t steady_now_ms() {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());
}

std::string to_lower_ascii(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return s;
}

bool case_insensitive_less(const std::string& a, const std::string& b) {
  return to_lower_ascii(a) < to_lower_ascii(b);
}

bool is_within_root(const stdfs::path& candidate, const stdfs::path& root) {
  if (root.empty()) return true;
  std::error_code ec;
  const stdfs::path norm_cand = stdfs::weakly_canonical(candidate, ec);
  if (ec) return false;
  const stdfs::path norm_root = stdfs::weakly_canonical(root, ec);
  if (ec) return false;
  auto it_root = norm_root.begin();
  auto it_cand = norm_cand.begin();
  for (; it_root != norm_root.end(); ++it_root, ++it_cand) {
    if (it_cand == norm_cand.end() || *it_cand != *it_root) return false;
  }
  return true;
}

bool rect_contains(const Rect& r, std::int32_t x, std::int32_t y) {
  return r.width > 0 && r.height > 0 &&
         x >= r.x && x < r.x + r.width &&
         y >= r.y && y < r.y + r.height;
}

} // namespace

// ---------------------------------------------------------------------------
// PosixFileSystemPort
// ---------------------------------------------------------------------------

PosixFileSystemPort::PosixFileSystemPort(std::string root_limit)
    : root_limit_(std::move(root_limit)) {}

Result<std::vector<FileSystemEntry>> PosixFileSystemPort::list_directory(
    const std::string& directory) const {
  if (directory.empty()) {
    return {Status{Status::InvalidArgument, "directory path is empty"}, std::nullopt};
  }
  const stdfs::path dir_path(directory);
  if (!root_limit_.empty() && !is_within_root(dir_path, stdfs::path(root_limit_))) {
    return {Status{Status::InvalidArgument, "directory is outside allowed root"}, std::nullopt};
  }
  std::error_code ec;
  if (!stdfs::exists(dir_path, ec) || ec || !stdfs::is_directory(dir_path, ec) || ec) {
    return {Status{Status::Unavailable, "directory does not exist or is unreadable"}, std::nullopt};
  }
  std::vector<FileSystemEntry> entries;
  stdfs::directory_iterator it(dir_path, stdfs::directory_options::skip_permission_denied, ec);
  if (ec) {
    return {Status{Status::Unavailable, "failed to enumerate directory"}, std::nullopt};
  }
  for (const auto& item : it) {
    std::error_code item_ec;
    const std::string name = item.path().filename().string();
    if (name.empty() || name[0] == '.') continue;
    FileSystemEntry e;
    e.name = name;
    e.full_path = item.path().string();
    e.is_directory = item.is_directory(item_ec);
    if (item_ec) continue;
    if (!e.is_directory) {
      if (!item.is_regular_file(item_ec) || item_ec) continue;
      e.size_bytes = item.file_size(item_ec);
      if (item_ec) e.size_bytes = 0;
    }
    entries.push_back(std::move(e));
  }
  return {Status{}, std::move(entries)};
}

std::optional<std::string> PosixFileSystemPort::parent_directory(
    const std::string& directory) const {
  if (directory.empty()) return std::nullopt;
  std::error_code ec;
  stdfs::path current = stdfs::weakly_canonical(stdfs::path(directory), ec);
  if (ec) current = stdfs::path(directory).lexically_normal();
  const stdfs::path parent = current.parent_path();
  if (parent.empty() || parent == current) return std::nullopt;
  if (!root_limit_.empty() && !is_within_root(parent, stdfs::path(root_limit_))) {
    return std::nullopt;
  }
  return parent.string();
}

bool PosixFileSystemPort::is_regular_file(const std::string& path) const {
  if (path.empty()) return false;
  std::error_code ec;
  const stdfs::path p(path);
  if (!root_limit_.empty() && !is_within_root(p, stdfs::path(root_limit_))) return false;
  return stdfs::is_regular_file(p, ec) && !ec;
}

bool PosixFileSystemPort::is_directory(const std::string& path) const {
  if (path.empty()) return false;
  std::error_code ec;
  const stdfs::path p(path);
  if (!root_limit_.empty() && !is_within_root(p, stdfs::path(root_limit_))) return false;
  return stdfs::is_directory(p, ec) && !ec;
}

// ---------------------------------------------------------------------------
// MediaFilePicker
// ---------------------------------------------------------------------------

MediaFilePicker::MediaFilePicker(std::shared_ptr<const IFileSystemPort> fs)
    : fs_(fs ? std::move(fs) : std::make_shared<PosixFileSystemPort>()) {}

Rect MediaFilePicker::panel_rect(const MediaPickerMetrics& metrics, const Rect& viewport) {
  if (viewport.width <= 0 || viewport.height <= 0) return {};
  const std::int32_t margin = std::max(metrics.panel_margin, 0);
  std::int32_t w = (viewport.width * 3) / 5;
  if (w < metrics.min_panel_width) w = metrics.min_panel_width;
  if (w > metrics.max_panel_width) w = metrics.max_panel_width;
  if (w > viewport.width - margin) w = std::max<std::int32_t>(viewport.width - margin, 1);

  std::int32_t h = (viewport.height * 7) / 10;
  if (h < metrics.min_panel_height) h = metrics.min_panel_height;
  if (h > metrics.max_panel_height) h = metrics.max_panel_height;
  if (h > viewport.height - margin) h = std::max<std::int32_t>(viewport.height - margin, 1);

  const std::int32_t x = viewport.x + (viewport.width - w) / 2;
  const std::int32_t y = viewport.y + (viewport.height - h) / 2;
  return Rect{x, y, w, h};
}

Rect MediaFilePicker::footer_rect(const Rect& panel, const MediaPickerMetrics& metrics) {
  return Rect{panel.x + 1, panel.y + panel.height - metrics.footer_height - 1,
              std::max<std::int32_t>(panel.width - 2, 1), metrics.footer_height};
}

Rect MediaFilePicker::host_band_rect(const Rect& panel, const MediaPickerMetrics& metrics) {
  const Rect footer = footer_rect(panel, metrics);
  return Rect{footer.x, footer.y - metrics.footer_height,
              footer.width, metrics.footer_height};
}

double MediaFilePicker::scale_for_viewport(const Rect& viewport) {
  return kPickerScaleFactor * neo::ui_scale_for_viewport(viewport);
}

MediaPickerMetrics MediaFilePicker::scaled_metrics(const MediaPickerMetrics& base,
                                                   const Rect& viewport) {
  // The dimensions of the reference surface are scaled by the scale of the
  // viewport: the picker of a surface of another size has the rows and the
  // letters of that size, like the hierarchical menu of the same surface.
  const double scale = scale_for_viewport(viewport);
  const auto dimension = [&](double pixels) {
    return neo::scale_dimension(pixels, scale);
  };
  MediaPickerMetrics metrics;
  metrics.header_height = dimension(base.header_height);
  metrics.row_height = dimension(base.row_height);
  metrics.footer_height = dimension(base.footer_height);
  metrics.padding_x = dimension(base.padding_x);
  metrics.scrollbar_width = dimension(base.scrollbar_width);
  metrics.min_panel_width = dimension(base.min_panel_width);
  metrics.max_panel_width = dimension(base.max_panel_width);
  metrics.min_panel_height = dimension(base.min_panel_height);
  metrics.max_panel_height = dimension(base.max_panel_height);
  metrics.panel_margin = dimension(base.panel_margin);
  return metrics;
}

bool MediaFilePicker::extension_allowed(const std::string& path) const {
  if (request_.allowed_extensions.empty()) return true;
  const std::string ext = media::media_extension_of(path);
  if (ext.empty()) return false;
  for (const auto& allowed : request_.allowed_extensions) {
    if (to_lower_ascii(allowed) == ext) return true;
  }
  return false;
}

Status MediaFilePicker::open(const MediaPickerRequest& request) {
  request_ = request;
  selected_bank_ = request.banked ? request.initial_bank : 0u;
  error_banner_.clear();
  scroll_offset_ = 0;
  selected_index_ = 0;

  if (!request.initial_directory.empty() && fs_->is_directory(request.initial_directory)) {
    current_dir_ = request.initial_directory;
  } else {
    std::error_code ec;
    const stdfs::path cwd = stdfs::current_path(ec);
    current_dir_ = ec ? "." : cwd.string();
  }

  open_ = true;
  reset_tap_state();
  const Status refreshed = refresh_entries();
  if (!refreshed.ok()) {
    error_banner_ = refreshed.detail;
  }
  if (request_.focus_recent) {
    for (std::size_t i = 0; i < entries_.size(); ++i) {
      if (entries_[i].kind == MediaPickerRowKind::RecentFile) {
        selected_index_ = i;
        break;
      }
    }
  }
  return Status{};
}

void MediaFilePicker::close() {
  open_ = false;
  entries_.clear();
  visible_rows_.clear();
  error_banner_.clear();
  scroll_offset_ = 0;
  selected_index_ = 0;
  reset_tap_state();
}

Status MediaFilePicker::navigate_directory(const std::string& directory) {
  if (!open_) return {Status::InvalidArgument, "media picker is not open"};
  if (!fs_->is_directory(directory)) {
    error_banner_ = "directory is not accessible";
    return {Status::Unavailable, error_banner_};
  }
  current_dir_ = directory;
  scroll_offset_ = 0;
  selected_index_ = 0;
  error_banner_.clear();
  const Status refreshed = refresh_entries();
  if (!refreshed.ok()) error_banner_ = refreshed.detail;
  return refreshed;
}

bool MediaFilePicker::go_to_parent() {
  if (!open_) return false;
  const auto parent = fs_->parent_directory(current_dir_);
  if (!parent.has_value()) return false;
  const Status status = navigate_directory(*parent);
  return status.ok();
}

Status MediaFilePicker::refresh_entries() {
  entries_.clear();

  // 1. Eject row at top when slot is currently occupied.
  if (request_.slot_occupied) {
    MediaPickerRow eject;
    eject.id = "picker.eject";
    eject.kind = MediaPickerRowKind::EjectCurrent;
    eject.label = request_.mounted_label.empty()
                      ? "[Eject Mounted Media]"
                      : ("[Eject] " + request_.mounted_label);
    entries_.push_back(std::move(eject));
  }

  // 2. Recent items for this slot (filtered by allowed extensions).
  std::size_t recent_idx = 0;
  for (const std::string& path : request_.recent_paths) {
    if (!extension_allowed(path)) continue;
    MediaPickerRow rec;
    rec.id = "picker.recent." + std::to_string(recent_idx++);
    rec.kind = MediaPickerRowKind::RecentFile;
    rec.label = "[Recent] " + media::media_file_name_of(path);
    rec.full_path = path;
    entries_.push_back(std::move(rec));
  }

  // 3. Parent directory navigation (if allowed by filesystem port / root limit).
  if (const auto parent = fs_->parent_directory(current_dir_)) {
    MediaPickerRow up;
    up.id = "picker.parent";
    up.kind = MediaPickerRowKind::ParentDir;
    up.label = "[..] Parent Directory";
    up.full_path = *parent;
    entries_.push_back(std::move(up));
  }

  // 4. Directory listing (directories first, then extension-matched files).
  const auto listed = fs_->list_directory(current_dir_);
  if (listed.status.ok() && listed.value.has_value()) {
    std::vector<FileSystemEntry> dirs;
    std::vector<FileSystemEntry> files;
    for (const auto& e : *listed.value) {
      if (e.is_directory) {
        dirs.push_back(e);
      } else if (extension_allowed(e.full_path)) {
        files.push_back(e);
      }
    }
    std::sort(dirs.begin(), dirs.end(), [](const FileSystemEntry& a, const FileSystemEntry& b) {
      return case_insensitive_less(a.name, b.name);
    });
    std::sort(files.begin(), files.end(), [](const FileSystemEntry& a, const FileSystemEntry& b) {
      return case_insensitive_less(a.name, b.name);
    });
    for (std::size_t i = 0; i < dirs.size(); ++i) {
      MediaPickerRow row;
      row.id = "picker.dir." + std::to_string(i);
      row.kind = MediaPickerRowKind::Directory;
      row.label = "[" + dirs[i].name + "/]";
      row.full_path = dirs[i].full_path;
      entries_.push_back(std::move(row));
    }
    for (std::size_t i = 0; i < files.size(); ++i) {
      MediaPickerRow row;
      row.id = "picker.file." + std::to_string(i);
      row.kind = MediaPickerRowKind::MediaFile;
      row.label = files[i].name;
      row.full_path = files[i].full_path;
      entries_.push_back(std::move(row));
    }
  }

  // 5. Explicit cancel row so keyboard and pointer both have a deterministic exit.
  {
    MediaPickerRow cancel;
    cancel.id = "picker.cancel";
    cancel.kind = MediaPickerRowKind::Cancel;
    cancel.label = "[Cancel]";
    entries_.push_back(std::move(cancel));
  }

  if (selected_index_ >= entries_.size()) {
    selected_index_ = entries_.empty() ? 0u : entries_.size() - 1u;
  }
  return listed.status;
}

void MediaFilePicker::select_index(std::size_t index) {
  if (entries_.empty()) {
    selected_index_ = 0;
    return;
  }
  selected_index_ = std::min(index, entries_.size() - 1u);
}

void MediaFilePicker::move_selection(std::int32_t delta) {
  if (entries_.empty()) return;
  const std::int64_t next = static_cast<std::int64_t>(selected_index_) + delta;
  if (next < 0) {
    selected_index_ = 0;
  } else if (static_cast<std::size_t>(next) >= entries_.size()) {
    selected_index_ = entries_.size() - 1u;
  } else {
    selected_index_ = static_cast<std::size_t>(next);
  }
}

void MediaFilePicker::scroll_lines(std::int32_t delta_lines) {
  scroll_offset_ += delta_lines;
  if (scroll_offset_ < 0) scroll_offset_ = 0;
  if (!entries_.empty() && scroll_offset_ >= static_cast<std::int32_t>(entries_.size())) {
    scroll_offset_ = static_cast<std::int32_t>(entries_.size()) - 1;
  }
}

MediaPickerOutcome MediaFilePicker::activate_selected() {
  if (!open_ || selected_index_ >= entries_.size()) return {};
  return activate_row_id(entries_[selected_index_].id);
}

MediaPickerOutcome MediaFilePicker::activate_row_id(const std::string& row_id) {
  if (!open_ || row_id.empty()) return {};
  const auto it = std::find_if(entries_.begin(), entries_.end(),
                               [&](const MediaPickerRow& r) { return r.id == row_id; });
  if (it == entries_.end()) return {};

  selected_index_ = static_cast<std::size_t>(it - entries_.begin());
  MediaPickerOutcome outcome;
  outcome.media_kind = request_.kind;
  outcome.slot = request_.slot;
  outcome.bank = request_.banked ? selected_bank_ : 0u;

  switch (it->kind) {
    case MediaPickerRowKind::EjectCurrent:
      outcome.kind = MediaPickerOutcomeKind::EjectRequested;
      return outcome;
    case MediaPickerRowKind::ParentDir:
    case MediaPickerRowKind::Directory:
      (void)navigate_directory(it->full_path);
      return {};
    case MediaPickerRowKind::RecentFile:
    case MediaPickerRowKind::MediaFile:
      outcome.kind = MediaPickerOutcomeKind::SelectedFile;
      outcome.path = it->full_path;
      return outcome;
    case MediaPickerRowKind::Cancel:
      outcome.kind = MediaPickerOutcomeKind::Cancelled;
      close();
      return outcome;
  }
  return {};
}

std::optional<std::size_t> MediaFilePicker::cancel_row_index() const {
  for (std::size_t i = 0; i < entries_.size(); ++i) {
    if (entries_[i].kind == MediaPickerRowKind::Cancel) return i;
  }
  return std::nullopt;
}

MediaFilePicker::ListLayout MediaFilePicker::compute_list_layout(const Rect& panel,
                                                                 const MediaPickerMetrics& metrics,
                                                                 bool has_cancel_row,
                                                                 std::int32_t host_band_height) {
  ListLayout layout;
  layout.items = Rect{
      panel.x + 1,
      panel.y + metrics.header_height,
      std::max<std::int32_t>(panel.width - 2 - metrics.scrollbar_width, 1),
      std::max<std::int32_t>(
          panel.height - metrics.header_height - metrics.footer_height -
              std::max<std::int32_t>(host_band_height, 0),
          0)};
  layout.has_cancel_row = has_cancel_row;
  // The cancel row is the cancel button of the Android original: it sits
  // under the list and is never part of the scrollable area.
  layout.scroll_height =
      layout.has_cancel_row ? std::max<std::int32_t>(layout.items.height - metrics.row_height, 0)
                             : layout.items.height;
  layout.visible_cap =
      metrics.row_height > 0 ? std::max<std::int32_t>(layout.scroll_height / metrics.row_height, 1)
                              : 1;
  return layout;
}

void MediaFilePicker::layout_for_viewport(const Rect& viewport) const {
  visible_rows_.clear();
  list_layout_ = ListLayout{};
  // The dimensions of the picker are derived from the viewport: the metrics
  // of the reference surface scaled by the scale of the viewport.
  glyph_scale_ = scale_for_viewport(viewport);
  effective_metrics_ = scaled_metrics(metrics_, viewport);
  const MediaPickerMetrics& metrics = effective_metrics_;
  last_panel_rect_ = panel_rect(metrics, viewport);
  if (!open_ || last_panel_rect_.width <= 0 || last_panel_rect_.height <= 0) return;

  const std::int32_t host_band_height =
      request_.reserve_host_band ? metrics.footer_height : 0;
  ListLayout layout = compute_list_layout(last_panel_rect_, metrics,
                                         cancel_row_index().has_value(),
                                         host_band_height);
  list_layout_ = layout;
  if (layout.items.height <= 0 || metrics.row_height <= 0) return;

  const auto cancel = cancel_row_index();
  const std::size_t scrollable =
      cancel.has_value() && *cancel + 1 == entries_.size() ? entries_.size() - 1 : entries_.size();
  const std::int32_t max_scroll =
      static_cast<std::int32_t>(scrollable) > layout.visible_cap
          ? static_cast<std::int32_t>(scrollable) - layout.visible_cap
          : 0;
  if (scroll_offset_ > max_scroll) scroll_offset_ = max_scroll;
  if (scroll_offset_ < 0) scroll_offset_ = 0;

  for (std::size_t i = static_cast<std::size_t>(scroll_offset_); i < scrollable; ++i) {
    const std::int32_t row_idx = static_cast<std::int32_t>(i) - scroll_offset_;
    const std::int32_t y = layout.items.y + row_idx * metrics.row_height;
    if (y + metrics.row_height > layout.items.y + layout.scroll_height) break;
    MediaPickerRow row = entries_[i];
    row.rect = Rect{layout.items.x, y, layout.items.width, metrics.row_height};
    visible_rows_.push_back(std::move(row));
  }

  // The pinned cancel row: always the last row of the list area.
  if (cancel.has_value()) {
    MediaPickerRow row = entries_[*cancel];
    row.rect = Rect{layout.items.x, layout.items.y + layout.scroll_height, layout.items.width,
                    metrics.row_height};
    visible_rows_.push_back(std::move(row));
  }
}

void MediaFilePicker::select_row_id(const std::string& row_id) {
  for (std::size_t i = 0; i < entries_.size(); ++i) {
    if (entries_[i].id == row_id) {
      selected_index_ = i;
      return;
    }
  }
}

MediaPickerRowKind MediaFilePicker::row_kind_of(const std::string& row_id) const {
  for (const auto& row : entries_) {
    if (row.id == row_id) return row.kind;
  }
  return MediaPickerRowKind::MediaFile;
}

void MediaFilePicker::reset_tap_state() {
  last_tap_row_id_.clear();
  last_tap_ms_ = 0;
  last_tap_click_count_ = 0;
  has_last_tap_ = false;
}

std::string MediaFilePicker::row_at(std::int32_t x, std::int32_t y) const {
  for (const auto& row : visible_rows_) {
    if (rect_contains(row.rect, x, y)) return row.id;
  }
  return {};
}

MediaPickerOutcome MediaFilePicker::click_at(std::int32_t x, std::int32_t y, const Rect& viewport,
                                            std::uint64_t timestamp_ms,
                                            std::uint64_t native_click_count) {
  if (!open_) return {};
  layout_for_viewport(viewport);
  const std::uint64_t now_ms = timestamp_ms != 0 ? timestamp_ms : steady_now_ms();
  if (!rect_contains(last_panel_rect_, x, y)) {
    // A click outside the panel is swallowed by the modal browser: the media
    // select dialog of the Android original is not closed by a touch outside.
    reset_tap_state();
    return {};
  }
  const std::string id = row_at(x, y);
  if (id.empty()) {
    reset_tap_state();
    return {};
  }
  if (row_kind_of(id) == MediaPickerRowKind::Cancel) {
    // The cancel row is the cancel button of the original: it answers a
    // single tap.
    reset_tap_state();
    return activate_row_id(id);
  }
  // A row of the list is activated by a double tap (the rule of the original):
  // the first tap only moves the selection.
  const bool timed_double_tap = has_last_tap_ && last_tap_row_id_ == id &&
                                now_ms >= last_tap_ms_ &&
                                (now_ms - last_tap_ms_) <= kDoubleTapTimeoutMs;
  const bool native_double_tap = has_last_tap_ && last_tap_row_id_ == id &&
                                 last_tap_click_count_ == 1 && native_click_count == 2;
  last_tap_row_id_ = id;
  last_tap_ms_ = now_ms;
  last_tap_click_count_ = native_click_count;
  has_last_tap_ = true;
  if (!timed_double_tap && !native_double_tap) {
    select_row_id(id);
    return {};
  }
  reset_tap_state();
  return activate_row_id(id);
}

std::string MediaFilePicker::header_text() const {
  std::string title = request_.title.empty() ? "Select Media" : request_.title;
  if (!current_dir_.empty()) {
    title += " - ";
    if (current_dir_.size() > 40) {
      title += "..." + current_dir_.substr(current_dir_.size() - 37);
    } else {
      title += current_dir_;
    }
  }
  return title;
}

std::string MediaFilePicker::footer_text() const {
  if (!error_banner_.empty()) return "Error: " + error_banner_;
  std::string text = "Filter:";
  const std::size_t show = std::min<std::size_t>(request_.allowed_extensions.size(), 5u);
  for (std::size_t i = 0; i < show; ++i) {
    text += " " + request_.allowed_extensions[i];
  }
  if (request_.allowed_extensions.size() > show) {
    text += " (+" + std::to_string(request_.allowed_extensions.size() - show) + ")";
  }
  if (request_.banked) {
    text += " | Bank " + std::to_string(selected_bank_);
  }
  return text;
}

Result<DrawList> MediaFilePicker::build_draw_list(Generation generation,
                                                  const Rect& viewport,
                                                  const MediaPickerTextFn& text_fn) const {
  if (generation == 0) {
    return {Status{Status::InvalidArgument, "picker generation is zero"}, std::nullopt};
  }
  if (viewport.width <= 0 || viewport.height <= 0) {
    return {Status{Status::InvalidArgument, "picker viewport is empty"}, std::nullopt};
  }

  DrawList list;
  list.layout_generation = generation;
  if (!open_) return {Status{}, std::move(list)};

  // Recompute visible row layout against the live viewport so draw & hit-test
  // always share one exact snapshot.
  layout_for_viewport(viewport);
  const Rect panel = last_panel_rect_;
  const MediaPickerMetrics& metrics = effective_metrics_;
  const double scale = glyph_scale_;
  if (panel.width <= 0 || panel.height <= 0) return {Status{}, std::move(list)};

  // 1. Modal backdrop scrim over viewport.
  list.commands.push_back(
      {DrawKind::FillRect, viewport, {}, {}, Sampling::Nearest, colors_.backdrop, {}});

  // 2. Panel border + background.
  list.commands.push_back(
      {DrawKind::FillRect, panel, {}, {}, Sampling::Nearest, colors_.border, {}});
  const Rect inner{panel.x + 1, panel.y + 1, std::max<std::int32_t>(panel.width - 2, 1),
                   std::max<std::int32_t>(panel.height - 2, 1)};
  list.commands.push_back(
      {DrawKind::FillRect, inner, {}, {}, Sampling::Nearest, colors_.panel, {}});
  list.commands.push_back({DrawKind::PushClip, inner, {}, {}, Sampling::Nearest, {}, {}});

  // 3. Header bar.
  const Rect header{inner.x, inner.y, inner.width, metrics.header_height};
  list.commands.push_back(
      {DrawKind::FillRect, header, {}, {}, Sampling::Nearest, colors_.header, {}});
  if (text_fn) {
    text_fn(header_text(), header.x + metrics.padding_x,
            header.y + neo::scale_dimension(4, scale), colors_.text_dir, scale, &list);
  }

  // 4. Visible rows.
  const std::string selected_id =
      selected_index_ < entries_.size() ? entries_[selected_index_].id : std::string();
  for (const auto& row : visible_rows_) {
    const bool is_sel = (!selected_id.empty() && row.id == selected_id);
    list.commands.push_back({DrawKind::FillRect, row.rect, {}, {}, Sampling::Nearest,
                             is_sel ? colors_.selected : colors_.panel, {}});
    PackedRgba8 tint = colors_.text_file;
    switch (row.kind) {
      case MediaPickerRowKind::EjectCurrent: tint = colors_.text_eject; break;
      case MediaPickerRowKind::RecentFile: tint = colors_.text_recent; break;
      case MediaPickerRowKind::ParentDir:
      case MediaPickerRowKind::Directory: tint = colors_.text_dir; break;
      case MediaPickerRowKind::MediaFile: tint = colors_.text_file; break;
      case MediaPickerRowKind::Cancel: tint = colors_.text_cancel; break;
    }
    if (text_fn) {
      text_fn(row.label, row.rect.x + metrics.padding_x,
              row.rect.y + neo::scale_dimension(2, scale), tint, scale, &list);
    }
  }

  // 5. Scrollbar when entries exceed visible window.
  const ListLayout& layout = list_layout_;
  const std::int32_t items_h = layout.scroll_height;
  const std::int32_t visible_cap = layout.visible_cap;
  const std::size_t scrollable =
      layout.has_cancel_row ? (entries_.empty() ? 0 : entries_.size() - 1) : entries_.size();
  if (scrollable > static_cast<std::size_t>(visible_cap) && items_h > 0) {
    const Rect track{inner.x + inner.width - metrics.scrollbar_width,
                     panel.y + metrics.header_height,
                     metrics.scrollbar_width, items_h};
    list.commands.push_back(
        {DrawKind::FillRect, track, {}, {}, Sampling::Nearest, colors_.scrollbar_track, {}});
    const std::int32_t total = static_cast<std::int32_t>(scrollable);
    const std::int32_t thumb_h =
        std::max<std::int32_t>((items_h * visible_cap) / total, neo::scale_dimension(12, scale));
    const std::int32_t max_scroll = std::max<std::int32_t>(total - visible_cap, 1);
    const std::int32_t travel = std::max<std::int32_t>(items_h - thumb_h, 0);
    const std::int32_t thumb_y = track.y + (travel * scroll_offset_) / max_scroll;
    list.commands.push_back({DrawKind::FillRect,
                             Rect{track.x, thumb_y, track.width, thumb_h},
                             {}, {}, Sampling::Nearest, colors_.scrollbar_thumb, {}});
  }

  // 6. Footer bar.
  const Rect footer = footer_rect(panel, metrics);
  list.commands.push_back(
      {DrawKind::FillRect, footer, {}, {}, Sampling::Nearest, colors_.footer, {}});
  if (text_fn) {
    const PackedRgba8 ft_color = error_banner_.empty() ? colors_.text_cancel : colors_.text_error;
    text_fn(footer_text(), footer.x + metrics.padding_x,
            footer.y + neo::scale_dimension(4, scale), ft_color, scale, &list);
  }

  list.commands.push_back({DrawKind::PopClip, {}, {}, {}, Sampling::Nearest, {}, {}});
  return {Status{}, std::move(list)};
}

} // namespace neo::gui
