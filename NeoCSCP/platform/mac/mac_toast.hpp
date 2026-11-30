#pragma once

// A minimal toast (TEM-0153): a short message shown over the canvas
// for a few seconds after an operation that has no other visible
// reaction — the color-vision filter cycle is the first user.  The
// toast is draw-only and never takes input; any operation can raise
// one through MacShell::show_toast.  The clock is injected so the
// timing can be verified headlessly.

#include <cstdint>
#include <string>
#include <utility>

namespace neo::mac {

class MacToast {
 public:
  // How long a toast stays up after it is shown.
  static constexpr std::int64_t kDurationMs = 2000;

  // Shows the text from `now_ms` for kDurationMs.  Showing a toast
  // while one is up replaces the text and restarts the window.
  void show(std::string text, std::int64_t now_ms) {
    text_ = std::move(text);
    hide_at_ms_ = now_ms + kDurationMs;
    active_ = true;
  }

  void clear() { active_ = false; }

  bool visible(std::int64_t now_ms) const { return active_ && now_ms < hide_at_ms_; }
  const std::string& text() const { return text_; }

 private:
  std::string text_;
  std::int64_t hide_at_ms_ = 0;
  bool active_ = false;
};

}  // namespace neo::mac
