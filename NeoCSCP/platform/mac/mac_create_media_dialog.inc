#include "mac_create_media_dialog.hpp"

#include "mac_strings.hpp"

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

std::string replace_token(std::string text, const std::string& token,
                          const std::string& value) {
  const std::size_t pos = text.find(token);
  if (pos != std::string::npos) {
    text.replace(pos, token.size(), value);
  }
  return text;
}

void draw_border(DrawList& list, const Rect& rect, PackedRgba8 color) {
  constexpr std::int32_t b = 2;
  list.commands.push_back({DrawKind::FillRect,
                           Rect{rect.x, rect.y, rect.width, b}, {}, {},
                           Sampling::Nearest, color, {}});
  list.commands.push_back({DrawKind::FillRect,
                           Rect{rect.x, rect.y + rect.height - b, rect.width, b}, {}, {},
                           Sampling::Nearest, color, {}});
  list.commands.push_back({DrawKind::FillRect,
                           Rect{rect.x, rect.y, b, rect.height}, {}, {},
                           Sampling::Nearest, color, {}});
  list.commands.push_back({DrawKind::FillRect,
                           Rect{rect.x + rect.width - b, rect.y, b, rect.height}, {}, {},
                           Sampling::Nearest, color, {}});
}

}  // namespace

MacCreateMediaDialog::MacCreateMediaDialog(
    std::shared_ptr<const gui::IFileSystemPort> filesystem)
    : filesystem_(std::move(filesystem)), browser_(filesystem_) {}

Status MacCreateMediaDialog::open(const MacCreateMediaRequest& request) {
  request_ = request;
  filename_ = request.default_filename;
  overwrite_warning_.close();

  gui::MediaPickerRequest browser_request;
  browser_request.kind = request.kind;
  browser_request.slot = request.slot;
  browser_request.title = request.title;
  browser_request.initial_directory = request.initial_directory;
  browser_request.allowed_extensions = request.allowed_extensions;
  browser_request.reserve_host_band = true;
  return browser_.open(browser_request);
}

void MacCreateMediaDialog::close() {
  browser_.close();
  overwrite_warning_.close();
}

void MacCreateMediaDialog::clear_confirmation() {
  overwrite_warning_.close();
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
    browser_.set_error_banner(mac_ui_string("create.error.name_required", locale_));
    overwrite_warning_.close();
    return out;
  }

  const std::string path = candidate_path();
  if (filesystem_ != nullptr && filesystem_->is_regular_file(path)) {
    browser_.set_error_banner("");
    overwrite_warning_.open(path);
    return out;
  }
  if (filesystem_ != nullptr && filesystem_->is_directory(path)) {
    browser_.set_error_banner(mac_ui_string("create.error.folder_exists", locale_));
    overwrite_warning_.close();
    return out;
  }

  out.kind = MacCreateMediaOutcomeKind::Submit;
  out.path = path;
  return out;
}

void MacCreateMediaDialog::accept_existing_file(const std::string& path) {
  filename_ = file_name_of(path);
  browser_.set_error_banner("");
  overwrite_warning_.open(path);
}

MacCreateMediaDialog::Controls MacCreateMediaDialog::controls(const Rect& viewport) const {
  const gui::MediaPickerMetrics metrics =
      gui::MediaFilePicker::scaled_metrics(browser_.base_metrics(), viewport);
  const Rect panel = gui::MediaFilePicker::panel_rect(metrics, viewport);
  const Rect band = gui::MediaFilePicker::host_band_rect(panel, metrics);
  const std::int32_t gap = std::max(4, metrics.padding_x / 2);
  const std::int32_t button_width = std::max(84, metrics.row_height * 4);
  Controls result;
  result.band = band;
  result.create = Rect{band.x + band.width - metrics.padding_x - button_width,
                       band.y + 2, button_width, std::max(1, band.height - 4)};
  result.filename = Rect{band.x + metrics.padding_x, band.y + 2,
                         std::max(1, result.create.x - gap - (band.x + metrics.padding_x)),
                         std::max(1, band.height - 4)};
  return result;
}

MacCreateMediaOutcome MacCreateMediaDialog::pointer(const MacPointerEvent& event,
                                                     const Rect& viewport) {
  MacCreateMediaOutcome none;
  none.media_kind = request_.kind;
  none.slot = request_.slot;
  if (!is_open() || event.phase != MacPointerPhase::Down) return none;

  if (overwrite_warning_.is_open()) {
    const std::string target = overwrite_warning_.target_path();
    const MacOverwriteWarning::Result res = overwrite_warning_.pointer(event, viewport);
    if (res == MacOverwriteWarning::Result::Confirmed) {
      MacCreateMediaOutcome confirmed = none;
      confirmed.kind = MacCreateMediaOutcomeKind::Submit;
      confirmed.path = target;
      confirmed.overwrite_confirmed = true;
      return confirmed;
    }
    return none;
  }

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
  if (!is_open()) return none;

  if (overwrite_warning_.is_open() || overwrite_warning_.owns_key(event)) {
    const std::string target = overwrite_warning_.target_path();
    const MacOverwriteWarning::Result res = overwrite_warning_.key(event);
    if (res == MacOverwriteWarning::Result::Confirmed) {
      MacCreateMediaOutcome confirmed = none;
      confirmed.kind = MacCreateMediaOutcomeKind::Submit;
      confirmed.path = target;
      confirmed.overwrite_confirmed = true;
      return confirmed;
    }
    return none;
  }

  if (event.phase != KeyPhase::Down) return none;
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
  list.commands.push_back({DrawKind::FillRect, ctl.band, {}, {}, Sampling::Nearest,
                           colors.panel, {}});
  list.commands.push_back({DrawKind::FillRect, ctl.filename, {}, {}, Sampling::Nearest,
                           PackedRgba8{0x101722FFu}, {}});
  list.commands.push_back({DrawKind::FillRect, ctl.create, {}, {}, Sampling::Nearest,
                           colors.selected, {}});
  if (text_fn) {
    const std::int32_t text_y = ctl.filename.y + 3;
    const std::string name_label = mac_ui_string("create.label.name", locale_);
    const std::string create_label = mac_ui_string("create.button.create", locale_);
    text_fn(name_label + " " + filename_ + "_", ctl.filename.x + 6, text_y,
            colors.text_file, browser_.glyph_scale(), &list);
    text_fn(create_label, ctl.create.x + 8, text_y, PackedRgba8{0xFFFFFFFFu},
            browser_.glyph_scale(), &list);
  }

  if (overwrite_warning_.is_open()) {
    const MacOverwriteWarning::Layout layout = MacOverwriteWarning::layout(viewport);
    list.commands.push_back({DrawKind::FillRect, viewport, {}, {}, Sampling::Nearest,
                             PackedRgba8{0x000000A0u}, {}});
    list.commands.push_back({DrawKind::FillRect, layout.panel, {}, {}, Sampling::Nearest,
                             PackedRgba8{0x20283AFFu}, {}});
    draw_border(list, layout.panel, PackedRgba8{0x9AA9C8FFu});

    const bool cancel_selected =
        overwrite_warning_.selected() == MacOverwriteWarning::Choice::Cancel;
    const PackedRgba8 selected_fill{0x476A9EFFu};
    const PackedRgba8 idle_fill{0x30384AFFu};
    const PackedRgba8 selected_border{0xFFE082FFu};
    const PackedRgba8 idle_border{0x77819AFFu};

    list.commands.push_back({DrawKind::FillRect, layout.cancel_button, {}, {},
                             Sampling::Nearest,
                             cancel_selected ? selected_fill : idle_fill, {}});
    list.commands.push_back({DrawKind::FillRect, layout.overwrite_button, {}, {},
                             Sampling::Nearest,
                             cancel_selected ? idle_fill : selected_fill, {}});
    draw_border(list, layout.cancel_button,
                cancel_selected ? selected_border : idle_border);
    draw_border(list, layout.overwrite_button,
                cancel_selected ? idle_border : selected_border);
    list.commands.push_back({DrawKind::FillRect, layout.footer, {}, {},
                             Sampling::Nearest, PackedRgba8{0x101521E8u}, {}});

    if (text_fn) {
      const std::string title = mac_ui_string("create.overwrite.title", locale_);
      const std::string message = replace_token(
          mac_ui_string("create.overwrite.message", locale_),
          "{name}", file_name_of(overwrite_warning_.target_path()));
      const std::string cancel = mac_ui_string("create.overwrite.cancel", locale_);
      const std::string overwrite = mac_ui_string("create.overwrite.overwrite", locale_);
      const std::string legend = mac_ui_string("create.overwrite.legend", locale_);

      const std::int32_t title_y =
          layout.title.y + std::max(0, (layout.title.height - layout.title_height) / 2);
      const std::int32_t message_y = layout.message.y;
      const std::int32_t btn_text_y =
          layout.cancel_button.y +
          std::max(0, (layout.cancel_button.height - layout.content_height) / 2);
      const std::int32_t footer_y =
          layout.footer.y +
          std::max(0, (layout.footer.height - layout.content_height) / 2);

      text_fn(title, layout.title.x, title_y, PackedRgba8{0xFFFFFFFFu},
              layout.title_scale, &list);
      text_fn(message, layout.message.x, message_y, PackedRgba8{0xC8CED8FFu},
              layout.content_scale, &list);
      text_fn(cancel, layout.cancel_button.x + layout.margin, btn_text_y,
              PackedRgba8{0xFFFFFFFFu}, layout.content_scale, &list);
      text_fn(overwrite, layout.overwrite_button.x + layout.margin, btn_text_y,
              PackedRgba8{0xFFFFFFFFu}, layout.content_scale, &list);
      text_fn(legend, layout.footer.x + layout.margin, footer_y,
              PackedRgba8{0xFFFFFFFFu}, layout.content_scale, &list);
    }
  }
  return {Status{}, std::move(list)};
}

}  // namespace neo::mac
