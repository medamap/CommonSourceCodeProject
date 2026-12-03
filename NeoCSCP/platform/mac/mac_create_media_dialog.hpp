#pragma once

// Reusable in-canvas "create media image" dialog for the Mac frontend.
//
// The dialog deliberately stays in platform/mac: it combines Neo's existing
// portable directory browser with a filename field and an explicit overwrite
// confirmation.  Blank floppy and hard-disk commands can therefore share the
// same UI without teaching the portable media picker about image creation.

#include "gui/media_picker.hpp"
#include "mac_events.hpp"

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
  explicit MacCreateMediaDialog(std::shared_ptr<const gui::IFileSystemPort> filesystem);

  Status open(const MacCreateMediaRequest& request);
  void close();
  bool is_open() const { return browser_.is_open(); }

  const MacCreateMediaRequest& request() const { return request_; }
  const std::string& filename() const { return filename_; }
  const std::string& current_directory() const { return browser_.current_directory(); }
  const std::string& error_banner() const { return browser_.error_banner(); }
  bool awaiting_overwrite_confirmation() const { return !pending_overwrite_path_.empty(); }
  gui::MediaFilePicker& browser() { return browser_; }
  const gui::MediaFilePicker& browser() const { return browser_; }

  void set_filename(std::string filename);
  MacCreateMediaOutcome submit();
  MacCreateMediaOutcome pointer(const MacPointerEvent& event, const Rect& viewport);
  MacCreateMediaOutcome key(const MacHostKeyEvent& event);
  void scroll(std::int32_t lines) { browser_.scroll_lines(lines); }

  Result<DrawList> build_draw_list(Generation generation,
                                   const Rect& viewport,
                                   const gui::MediaPickerTextFn& text_fn = {}) const;

 private:
  struct Controls {
    Rect filename{};
    Rect create{};
  };

  Controls controls(const Rect& viewport) const;
  std::string candidate_path() const;
  void clear_confirmation();
  void accept_existing_file(const std::string& path);

  std::shared_ptr<const gui::IFileSystemPort> filesystem_;
  gui::MediaFilePicker browser_;
  MacCreateMediaRequest request_{};
  std::string filename_;
  std::string pending_overwrite_path_;
};

}  // namespace neo::mac
