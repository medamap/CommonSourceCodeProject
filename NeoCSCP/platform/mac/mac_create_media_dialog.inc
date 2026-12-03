#include "mac_create_media_dialog.hpp"

#include <algorithm>
#include <cctype>
#include <utility>

namespace neo::mac {
namespace {

constexpr std::uint32_t kDialogKeyReturn = 36u;
constexpr std::uint32_t kDialogKeyBackSpace = 51u;
constexpr std::uint32_t kDialogKeyEscape = 53u;
constexpr std::uint32_t kDialogKeyEnter = 76u;

bool contains(const Rect& rect, std::int32_t x, std::int32_t y) {
  return x >= rect.x && y >= rect.y && x < rect.x + rect.width &&
         y < rect.y + rect.height;
}

std::string file_name_of(const std::string& path) {
  const std::size_t slash = path.find_last_of("/\\");
  return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string lower_extension_of(const std::string& name) {
  const std::size_t slash = name.find_last_of("/\\");
  const std::size_t dot = name.find_last_of('.');
  if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return {};
  std::string ext = name.substr(dot);
  std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char ch) {
    return static_cast<char>(std::tolower(ch));
  });
  return ext;
}

bool extension_allowed(const std::string& ext, const std::vector<std::string>& allowed) {
  return std::find(allowed.begin(), allowed.end(), ext) != allowed.end();
}

}  // namespace

MacCreateMediaDialog::MacCreateMediaDialog(
    std::shared_ptr<const gui::IFileSystemPort> filesystem)
    : filesystem_(std::move(filesystem)), browser_(filesystem_) {}

Status MacCreateMediaDialog::open(const MacCreateMediaRequest& request) {
  request_ = request;
  filename_ = request.default_filename;
  pending_overwrite_path_.clear();

  gui::MediaPickerRequest browser_request;
  browser_request.kind = request.kind;
  browser_request.slot = request.slot;
  browser_request.title = request.title;
  browser_request.initial_directory = request.initial_directory;
  browser_request.allowed_extensions = request.allowed_extensions;
  return browser_.open(browser_request);
}

void MacCreateMediaDialog::close() {
  browser_.close();
  pending_overwrite_path_.clear();
}

void MacCreateMediaDialog::clear_confirmation() {
  pending_overwrite_path_.clear();
  browser_.set_error_banner("");
}

void MacCreateMediaDialog::set_filename(std::string filename) {
  filename.erase(std::remove(filename.begin(), filename.end(), '\n'), filename.end());
  filename.erase(std::remove(filename.begin(), filename.end(), '\r'), filename.end());
  filename_ = std::move(filename);
  clear_confirmation();
}

std::string MacCreateMediaDialog::candidate_path() const {
  std::string name = filename_;
  const std::string ext = lower_extension_of(name);
  if (!extension_allowed(ext, request_.allowed_extensions) &&
      !request_.default_extension.empty()) {
    name += request_.default_extension;
  }
  if (browser_.current_directory().empty()) return name;
  if (browser_.current_directory().back() == '/') return browser_.current_directory() + name;
  return browser_.current_directory() + "/" + name;
}

MacCreateMediaOutcome MacCreateMediaDialog::submit() {
  MacCreateMediaOutcome out;
  out.media_kind = request_.kind;
  out.slot = request_.slot;
  if (!is_open()) return out;

  if (filename_.empty() || filename_ == "." || filename_ == ".." ||
      filename_.find('/') != std::string::npos || filename_.find('\\') != std::string::npos) {
    browser_.set_error_banner("Enter a file name (folders are selected from the list)");
    pending_overwrite_path_.clear();
    return out;
  }

  const std::string path = candidate_path();
  if (filesystem_ != nullptr && filesystem_->is_regular_file(path)) {
    if (pending_overwrite_path_ != path) {
      pending_overwrite_path_ = path;
      browser_.set_error_banner("File exists. Choose Overwrite to clear it as a blank disk.");
      return out;
    }
    out.overwrite_confirmed = true;
  } else if (filesystem_ != nullptr && filesystem_->is_directory(path)) {
    browser_.set_error_banner("A folder already uses that name");
    pending_overwrite_path_.clear();
    return out;
  }

  out.kind = MacCreateMediaOutcomeKind::Submit;
  out.path = path;
  return out;
}

void MacCreateMediaDialog::accept_existing_file(const std::string& path) {
  filename_ = file_name_of(path);
  pending_overwrite_path_ = path;
  browser_.set_error_banner("File exists. Choose Overwrite to clear it as a blank disk.");
}

MacCreateMediaDialog::Controls MacCreateMediaDialog::controls(const Rect& viewport) const {
  const gui::MediaPickerMetrics metrics =
      gui::MediaFilePicker::scaled_metrics(browser_.base_metrics(), viewport);
  const Rect panel = gui::MediaFilePicker::panel_rect(metrics, viewport);
  const std::int32_t gap = std::max(4, metrics.padding_x / 2);
  const std::int32_t button_width = std::max(84, metrics.row_height * 4);
  const std::int32_t y = panel.y + panel.height - metrics.footer_height;
  Controls result;
  result.create = Rect{panel.x + panel.width - metrics.padding_x - button_width,
                       y + 2, button_width, std::max(1, metrics.footer_height - 4)};
  result.filename = Rect{panel.x + metrics.padding_x, y + 2,
                         std::max(1, result.create.x - gap - (panel.x + metrics.padding_x)),
                         std::max(1, metrics.footer_height - 4)};
  return result;
}

MacCreateMediaOutcome MacCreateMediaDialog::pointer(const MacPointerEvent& event,
                                                     const Rect& viewport) {
  MacCreateMediaOutcome none;
  none.media_kind = request_.kind;
  none.slot = request_.slot;
  if (!is_open() || event.phase != MacPointerPhase::Down) return none;

  browser_.layout_for_viewport(viewport);
  const Controls ctl = controls(viewport);
  if (contains(ctl.create, event.x, event.y)) return submit();
  if (contains(ctl.filename, event.x, event.y)) return none;

  const gui::MediaPickerOutcome picked =
      browser_.click_at(event.x, event.y, viewport, event.timestamp_ms,
                        event.native_click_count);
  if (picked.kind == gui::MediaPickerOutcomeKind::SelectedFile) {
    accept_existing_file(picked.path);
  } else if (picked.kind == gui::MediaPickerOutcomeKind::Cancelled) {
    close();
    none.kind = MacCreateMediaOutcomeKind::Cancelled;
  }
  return none;
}

MacCreateMediaOutcome MacCreateMediaDialog::key(const MacHostKeyEvent& event) {
  MacCreateMediaOutcome none;
  none.media_kind = request_.kind;
  none.slot = request_.slot;
  if (!is_open() || event.phase != KeyPhase::Down) return none;
  if (event.native_code == kDialogKeyEscape) {
    close();
    none.kind = MacCreateMediaOutcomeKind::Cancelled;
    return none;
  }
  if (event.native_code == kDialogKeyReturn || event.native_code == kDialogKeyEnter) {
    return submit();
  }
  if (event.native_code == kDialogKeyBackSpace) {
    if (!filename_.empty()) filename_.pop_back();
    clear_confirmation();
    return none;
  }
  if (!event.text.empty()) {
    std::string accepted;
    for (const unsigned char ch : event.text) {
      if (ch >= 0x20u && ch != 0x7fu && ch != '/' && ch != '\\') {
        accepted.push_back(static_cast<char>(ch));
      }
    }
    if (!accepted.empty() && filename_.size() + accepted.size() <= 255u) {
      filename_ += accepted;
      clear_confirmation();
    }
  }
  return none;
}

Result<DrawList> MacCreateMediaDialog::build_draw_list(
    Generation generation, const Rect& viewport,
    const gui::MediaPickerTextFn& text_fn) const {
  if (!is_open()) {
    return {Status{Status::InvalidArgument, "create-media dialog is not open"}, std::nullopt};
  }
  auto built = browser_.build_draw_list(generation, viewport, text_fn);
  if (!built.status.ok() || !built.value.has_value()) return built;

  DrawList& list = *built.value;
  const Controls ctl = controls(viewport);
  const auto& colors = browser_.colors();
  list.commands.push_back({DrawKind::FillRect, ctl.filename, {}, {}, Sampling::Nearest,
                           PackedRgba8{0x101722FFu}, {}});
  list.commands.push_back({DrawKind::FillRect, ctl.create, {}, {}, Sampling::Nearest,
                           awaiting_overwrite_confirmation() ? PackedRgba8{0x8A3E38FFu}
                                                            : colors.selected,
                           {}});
  if (text_fn) {
    const std::int32_t text_y = ctl.filename.y + 3;
    text_fn("Name: " + filename_ + "_", ctl.filename.x + 6, text_y,
            colors.text_file, browser_.glyph_scale(), &list);
    text_fn(awaiting_overwrite_confirmation() ? "Overwrite" : "Create",
            ctl.create.x + 8, text_y, PackedRgba8{0xFFFFFFFFu},
            browser_.glyph_scale(), &list);
  }
  return {Status{}, std::move(list)};
}

}  // namespace neo::mac
