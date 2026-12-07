#pragma once

// Reusable in-canvas "create media image" dialog for the Mac frontend.
//
// The dialog deliberately stays in platform/mac: it combines Neo's existing
// portable directory browser with a filename field and an in-canvas overwrite
// warning dialog (TEM-0290).  Blank floppy and hard-disk commands can therefore
// share the same UI without teaching the portable media picker about image
// creation.

#include "gui/media_picker.hpp"
#include "mac_events.hpp"
#include "mac_overwrite_warning.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace neo::mac {

struct MacCreateMediaRequest {
  media::MediaKind kind = media::MediaKind::Floppy;
  std::uint32_t slot = 0;
  std::string title;
  std::string initial_directory;
  std::string default_filename;
  std::string default_extension;
  std::vector<std::string> allowed_extensions;
};

enum class MacCreateMediaOutcomeKind : std::uint8_t {
  None = 0,
  Submit,
  Cancelled,
};

struct MacCreateMediaOutcome {
  MacCreateMediaOutcomeKind kind = MacCreateMediaOutcomeKind::None;
  media::MediaKind media_kind = media::MediaKind::Floppy;
  std::uint32_t slot = 0;
  std::string path;
  bool overwrite_confirmed = false;
};

class MacCreateMediaDialog {
 public:
  struct Controls {
    Rect band{};
    Rect filename{};
    Rect create{};
  };

  explicit MacCreateMediaDialog(std::shared_ptr<const gui::IFileSystemPort> filesystem);

  Status open(const MacCreateMediaRequest& request);
  void close();
  bool is_open() const { return browser_.is_open(); }

  void set_locale(std::string locale) { locale_ = std::move(locale); }
  const std::string& locale() const { return locale_; }

  const MacCreateMediaRequest& request() const { return request_; }
  const std::string& filename() const { return filename_; }
  const std::string& current_directory() const { return browser_.current_directory(); }
  const std::string& error_banner() const { return browser_.error_banner(); }
  bool overwrite_warning_open() const { return overwrite_warning_.is_open(); }
  bool awaiting_overwrite_confirmation() const { return overwrite_warning_.is_open(); }
  MacOverwriteWarning::Choice overwrite_warning_choice() const {
    return overwrite_warning_.selected();
  }
  const MacOverwriteWarning& overwrite_warning() const { return overwrite_warning_; }
  gui::MediaFilePicker& browser() { return browser_; }
  const gui::MediaFilePicker& browser() const { return browser_; }

  Controls controls(const Rect& viewport) const;

  void set_filename(std::string filename);
  MacCreateMediaOutcome submit();
  MacCreateMediaOutcome pointer(const MacPointerEvent& event, const Rect& viewport);
  MacCreateMediaOutcome key(const MacHostKeyEvent& event);
  void scroll(std::int32_t lines) {
    if (!overwrite_warning_.is_open()) browser_.scroll_lines(lines);
  }

  Result<DrawList> build_draw_list(Generation generation,
                                   const Rect& viewport,
                                   const gui::MediaPickerTextFn& text_fn = {}) const;

 private:
  std::string candidate_path() const;
  void clear_confirmation();
  void accept_existing_file(const std::string& path);

  std::shared_ptr<const gui::IFileSystemPort> filesystem_;
  gui::MediaFilePicker browser_;
  MacCreateMediaRequest request_{};
  std::string filename_;
  std::string locale_ = "en";
  MacOverwriteWarning overwrite_warning_;
};

}  // namespace neo::mac
