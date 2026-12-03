#pragma once

namespace neo::mac {

// AppKit's modal alert runs a nested event loop. Ignore repeated quit
// requests while it is open, and do not request shutdown on cancellation.
class MacQuitConfirmation {
 public:
  template <typename Confirm, typename RequestExit>
  void request(Confirm confirm, RequestExit request_exit) {
    if (pending_) return;
    pending_ = true;
    struct ResetPending {
      bool& pending;
      ~ResetPending() { pending = false; }
    } reset{pending_};
    if (confirm()) request_exit();
  }

 private:
  bool pending_ = false;
};

}  // namespace neo::mac
