#pragma once

#include "mac_events.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace neo::mac {

// The wizard that sets the home folder of the machine (TEM-0241).
//
// The wizard is the app's own GUI: it is a portable state machine (the shape
// TEM-0197 established for MacQuitConfirmation) and the shell draws it into
// the GUI overlay of the canvas.  No native panel and no native modal dialog
// take part in it any more: the folder is chosen in the list of the wizard
// (or typed into its input line), the choice is confirmed in the wizard, and
// the completion and the failure notices are drawn by the wizard too.
//
// The state machine owns the stages, the rows, the selection and the
// decisions.  It owns no file system access: the shell provides the rows of
// the folder list (a callback) and applies the decisions (the ini, the folder
// tree, the Finder).
//
// The stages:
//
//   Location   the list of the candidate folders (the two standard places,
//              the current folder and the folders inside it);
//   Custom     the input line for a path the user types;
//   Confirm    the confirmation of the chosen folder;
//   Done       the completion notice;
//   MissingRom the guidance for the ROM/FONT files the machine still needs
//              (the user places the files they dumped from the machine they
//              own; the compatible ROM/FONT download is not offered, it is
//              disabled since TEM-0240).  The guidance never ends the
//              application: the stage has a "Continue" row (TEM-0245), the
//              user closes the wizard with it and the startup continues.
//   Failed     the failure notice.
//
// The keys: the cursor keys move the selection, Enter decides, a double
// click decides, Esc cancels.  The legend of the keys is drawn by the shell
// at the bottom of the wizard.
class MacHomeWizard {
 public:
  enum class Stage : std::uint8_t {
    Hidden = 0,
    Location,
    Custom,
    Confirm,
    Done,
    MissingRom,
    Failed,
  };

  // The decision of the wizard.  None means the wizard is still open.
  enum class Decision : std::uint8_t { None = 0, Accepted, Cancelled };

  // The kinds of the rows of the wizard.  The kind of the row that was
  // activated last is the action the shell has to carry out.
  enum class RowKind : std::uint8_t {
    None = 0,         // no row was activated
    UseCurrent,       // "use the folder that is shown"
    Documents,        // the Documents place of the machine
    AppSupport,       // the Application Support place of the machine
    Parent,           // the parent of the browsed folder
    Directory,        // a folder inside the browsed folder
    CustomPath,       // "type a path"
    UsePath,          // "use the typed path"
    Back,             // "choose another folder"
    Accept,           // "use this folder"
    OpenInFinder,     // "open in the Finder"
    Continue,         // "continue"
    CheckAgain,       // "check the files again"
    Retry,            // "try again"
    Quit,             // "quit"
    File,             // a ROM/FONT file the machine still needs
  };

  struct Row {
    RowKind kind = RowKind::Directory;
    std::string label;
    std::string path;
  };

  struct Layout {
    neo::Rect panel{};
    neo::Rect title{};
    neo::Rect message{};
    neo::Rect path_field{};
    neo::Rect list{};
    neo::Rect footer{};
    std::int32_t row_height = 22;
    std::int32_t visible_rows = 8;
  };

  // The provider of the rows of the folder list.  The shell answers with the
  // entries of the browsed folder.
  using RowProvider = std::function<std::vector<Row>()>;

  // The provider of the text of a row (the localized labels of the wizard).
  using LabelProvider = std::function<std::string(RowKind, const std::string&)>;

  // --- the lifecycle of the wizard -------------------------------------

  // Opens the wizard in the Location stage.
  bool open(const std::string& browse_dir) {
    if (is_open()) return false;
    stage_ = Stage::Location;
    decision_ = Decision::None;
    activated_ = RowKind::UseCurrent;
    browse_dir_ = browse_dir;
    typed_path_ = browse_dir;
    chosen_path_.clear();
    first_visible_ = 0;
    selected_ = 0;
    refresh_rows();
    return true;
  }

  void close() { stage_ = Stage::Hidden; }

  bool is_open() const { return stage_ != Stage::Hidden; }
  Stage stage() const { return stage_; }
  Decision decision() const { return decision_; }

  // Moves the wizard to a notice stage (Done, MissingRom, Failed) and sets
  // the text the shell draws.
  void set_stage(Stage stage, std::string message = std::string()) {
    stage_ = stage;
    if (!message.empty()) message_ = std::move(message);
    first_visible_ = 0;
    selected_ = 0;
    refresh_rows();
  }

  void set_message(std::string message) { message_ = std::move(message); }
  const std::string& message() const { return message_; }

  // The ROM/FONT files the machine still needs (the MissingRom stage).
  void set_missing_files(std::vector<std::string> files) {
    missing_files_ = std::move(files);
  }
  const std::vector<std::string>& missing_files() const { return missing_files_; }

  // The title of the wizard (the machine name).
  void set_title(std::string title) { title_ = std::move(title); }
  const std::string& title() const { return title_; }

  // --- the state of the wizard -----------------------------------------

  const std::string& browse_dir() const { return browse_dir_; }
  void set_browse_dir(std::string dir) {
    browse_dir_ = std::move(dir);
    refresh_rows();
  }

  const std::string& typed_path() const { return typed_path_; }
  void set_typed_path(std::string path) { typed_path_ = std::move(path); }

  const std::string& chosen_path() const { return chosen_path_; }
  void set_chosen_path(std::string path) { chosen_path_ = std::move(path); }

  void set_row_provider(RowProvider provider) {
    row_provider_ = std::move(provider);
  }

  // The labels of the rows are provided by the shell (they are localized).
  void set_label_provider(LabelProvider provider) {
    label_provider_ = std::move(provider);
    refresh_rows();
  }

  const std::vector<Row>& rows() const { return rows_; }
  void set_rows(std::vector<Row> rows) {
    rows_ = std::move(rows);
    if (selected_ >= static_cast<std::int32_t>(rows_.size())) {
      selected_ = static_cast<std::int32_t>(rows_.size()) - 1;
    }
    if (selected_ < 0) selected_ = 0;
  }

  std::int32_t selected() const { return selected_; }
  std::int32_t first_visible() const { return first_visible_; }
  const Row* selected_row() const {
    if (selected_ < 0 || selected_ >= static_cast<std::int32_t>(rows_.size())) {
      return nullptr;
    }
    return &rows_[static_cast<std::size_t>(selected_)];
  }

  // The kind of the row that was activated last: the action the shell has
  // to carry out (open the Finder, quit, check the files again, ...).
  RowKind activated_kind() const { return activated_; }

  // The text of the path field of the wizard.
  //
  // In the Location stage it is the path of the selected row (the folder
  // the selection points at), in the Custom stage the typed path, and in
  // the notice stages the chosen home.
  std::string path_field_text() const {
    if (stage_ == Stage::Custom) return typed_path_;
    if (stage_ == Stage::Location) {
      const Row* row = selected_row();
      if (row != nullptr && !row->path.empty()) return row->path;
      return browse_dir_;
    }
    return chosen_path_.empty() ? browse_dir_ : chosen_path_;
  }

  // --- the layout ------------------------------------------------------

  static Layout layout(const neo::Rect& viewport) {
    Layout out;
    const std::int32_t footer_y = viewport.y + std::max(0, viewport.height - 40);
    const std::int32_t width = std::min<std::int32_t>(
        560, std::max(0, viewport.width - 32));
    const std::int32_t height = std::min<std::int32_t>(
        340, std::max(0, footer_y - viewport.y - 16));
    const std::int32_t x = viewport.x + (viewport.width - width) / 2;
    const std::int32_t y = viewport.y + (viewport.height - height) / 2;
    const std::int32_t pad = 16;
    const std::int32_t row_height = 22;
    const std::int32_t visible_rows = kVisibleRows;
    out.row_height = row_height;
    out.visible_rows = visible_rows;
    out.panel = {x, y, width, height};
    out.title = {x + pad, y + 14, width - 2 * pad, 26};
    out.message = {x + pad, y + 44, width - 2 * pad, 24};
    out.path_field = {x + pad, y + 72, width - 2 * pad, 24};
    out.list = {x + pad, y + 102, width - 2 * pad, visible_rows * row_height};
    out.footer = {viewport.x + std::min<std::int32_t>(
                      8, std::max(0, viewport.width / 2)),
                  footer_y, std::max(0, viewport.width - 16),
                  std::min<std::int32_t>(32, std::max(0, viewport.height - 8))};
    return out;
  }

  // The rectangle of the row at `index` of the list.
  static neo::Rect row_rect(const Layout& layout, std::int32_t index) {
    return {layout.list.x, layout.list.y + index * layout.row_height,
            layout.list.width, layout.row_height};
  }

  // --- the input -------------------------------------------------------

  bool owns_key(const MacHostKeyEvent& event) const {
    return held_keys_.count({event.native_code, event.source_id}) != 0;
  }

  Decision key(const MacHostKeyEvent& event) {
    // The key-ups are retired here as well, so a key that closed the wizard
    // cannot leak into the normal key handling of the application.
    if (event.phase == neo::KeyPhase::Up ||
        event.phase == neo::KeyPhase::Cancel) {
      held_keys_.erase({event.native_code, event.source_id});
      return Decision::None;
    }
    if (!is_open()) return Decision::None;
    if (event.repeat ||
        !held_keys_.insert({event.native_code, event.source_id}).second) {
      return Decision::None;
    }
    // Every key starts without an action: only the activation of a row
    // carries one.
    activated_ = RowKind::None;
    switch (event.native_code) {
      case kEscape:
        activated_ = RowKind::Quit;
        decision_ = Decision::Cancelled;
        return Decision::Cancelled;
      case kUp:
        move_selection(-1);
        return Decision::None;
      case kDown:
        move_selection(1);
        return Decision::None;
      case kLeft:
        if (stage_ == Stage::Location) {
          go_to_parent();
        }
        return Decision::None;
      case kRight:
        if (stage_ == Stage::Location) {
          activate_selected();
        }
        return Decision::None;
      case kReturn:
      case kKeypadEnter:
        if (stage_ == Stage::Custom && selected_row_is(RowKind::Back)) {
          stage_ = Stage::Location;
          refresh_rows();
          return Decision::None;
        }
        if (stage_ == Stage::Custom) {
          choose(typed_path_);
          return Decision::None;
        }
        activate_selected();
        return decision_;
      case kDelete:
        if (stage_ == Stage::Custom && !typed_path_.empty()) {
          typed_path_.pop_back();
        }
        return Decision::None;
      default:
        break;
    }
    if (stage_ == Stage::Custom && !event.text.empty()) {
      for (const char character : event.text) {
        if (character >= 0x20 && character < 0x7f) typed_path_ += character;
      }
    }
    return Decision::None;
  }

  Decision pointer(const MacPointerEvent& event, const neo::Rect& viewport) {
    if (!is_open() || event.phase != MacPointerPhase::Down ||
        !event.primary_down()) {
      return Decision::None;
    }
    activated_ = RowKind::None;
    const Layout layout = layout_of(viewport);
    if (!contains(layout.list, event.x, event.y)) return Decision::None;
    const std::int32_t index =
        (event.y - layout.list.y) / std::max(1, layout.row_height);
    if (index < 0 || index >= static_cast<std::int32_t>(rows_.size())) {
      return Decision::None;
    }
    selected_ = index;
    ensure_visible();
    const auto steady_now = std::chrono::steady_clock::now().time_since_epoch();
    const auto steady_ms = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(steady_now).count());
    const std::uint64_t now = event.timestamp_ms != 0 ? event.timestamp_ms : steady_ms;
    const bool double_tap = event.native_click_count >= 2 ||
        (has_last_tap_ && last_tap_index_ == index && now >= last_tap_time_ &&
         now - last_tap_time_ <= 500);
    has_last_tap_ = true;
    last_tap_index_ = index;
    last_tap_time_ = now;
    if (!double_tap) return Decision::None;
    if (stage_ == Stage::Custom) {
      choose(typed_path_);
      return Decision::None;
    }
    activate_selected();
    return decision_;
  }

 private:
  // The number of the rows of the list that are visible at once.
  static constexpr std::int32_t kVisibleRows = 8;

  static constexpr std::uint32_t kLeft = 123, kRight = 124;
  static constexpr std::uint32_t kDown = 125, kUp = 126;
  static constexpr std::uint32_t kReturn = 36, kKeypadEnter = 76;
  static constexpr std::uint32_t kEscape = 53, kDelete = 51;

  static bool contains(const neo::Rect& r, std::int32_t x, std::int32_t y) {
    return x >= r.x && y >= r.y && x < r.x + r.width && y < r.y + r.height;
  }

  Layout layout_of(const neo::Rect& viewport) const { return layout(viewport); }

  bool selected_row_is(RowKind kind) const {
    const Row* row = selected_row();
    return row != nullptr && row->kind == kind;
  }

  void move_selection(std::int32_t delta) {
    if (rows_.empty()) return;
    std::int32_t next = selected_ + delta;
    if (next < 0) next = 0;
    if (next >= static_cast<std::int32_t>(rows_.size())) {
      next = static_cast<std::int32_t>(rows_.size()) - 1;
    }
    selected_ = next;
    ensure_visible();
  }

  void ensure_visible() {
    if (selected_ < first_visible_) first_visible_ = selected_;
    if (selected_ >= first_visible_ + kVisibleRows) {
      first_visible_ = selected_ - kVisibleRows + 1;
    }
    if (first_visible_ < 0) first_visible_ = 0;
  }

  // The parent of a path (the string operation only, no file system).
  static std::string parent_of(const std::string& path) {
    if (path.empty() || path == "/") return std::string();
    const std::size_t slash = path.find_last_of('/');
    if (slash == std::string::npos) return std::string();
    if (slash == 0) return "/";
    return path.substr(0, slash);
  }

  void go_to_parent() {
    const std::string parent = parent_of(browse_dir_);
    if (parent.empty()) return;
    browse_dir_ = parent;
    selected_ = 0;
    first_visible_ = 0;
    refresh_rows();
  }

  // Moves the wizard to the confirmation of `path`.
  void choose(const std::string& path) {
    if (path.empty()) return;
    chosen_path_ = path;
    stage_ = Stage::Confirm;
    selected_ = 0;
    first_visible_ = 0;
    refresh_rows();
  }

  // The action of the activated row.
  void activate_selected() {
    const Row* row = selected_row();
    if (row == nullptr) return;
    activated_ = row->kind;
    switch (row->kind) {
      case RowKind::None:
        break;
      case RowKind::UseCurrent:
        choose(browse_dir_);
        break;
      case RowKind::Documents:
      case RowKind::AppSupport:
        choose(row->path);
        break;
      case RowKind::Parent:
        go_to_parent();
        break;
      case RowKind::Directory:
        browse_dir_ = row->path;
        selected_ = 0;
        first_visible_ = 0;
        refresh_rows();
        break;
      case RowKind::CustomPath:
        typed_path_ = browse_dir_;
        stage_ = Stage::Custom;
        selected_ = 0;
        first_visible_ = 0;
        refresh_rows();
        break;
      case RowKind::UsePath:
        choose(typed_path_);
        break;
      case RowKind::Back:
        stage_ = Stage::Location;
        selected_ = 0;
        first_visible_ = 0;
        refresh_rows();
        break;
      case RowKind::Accept:
        decision_ = Decision::Accepted;
        break;
      case RowKind::OpenInFinder:
      case RowKind::Continue:
      case RowKind::CheckAgain:
      case RowKind::Retry:
      case RowKind::Quit:
        // The shell carries the action out.
        break;
      case RowKind::File:
        // A file the machine needs: it names itself.
        break;
    }
  }

  // The rows of the current stage.
  void refresh_rows() {
    // A new stage starts without a decision: only the confirmation of the
    // folder carries one.
    decision_ = Decision::None;
    switch (stage_) {
      case Stage::Location: {
        std::vector<Row> rows = row_provider_ ? row_provider_() : std::vector<Row>();
        // The parent of the browsed folder is the last row of the list.
        const std::string parent = parent_of(browse_dir_);
        if (!parent.empty()) rows.push_back(Row{RowKind::Parent, "", parent});
        set_rows(rows);
        break;
      }
      case Stage::Custom:
        set_rows({Row{RowKind::UsePath, "", typed_path_},
                  Row{RowKind::Back, "", ""}});
        break;
      case Stage::Confirm:
        set_rows({Row{RowKind::Accept, "", chosen_path_},
                  Row{RowKind::Back, "", ""}});
        break;
      case Stage::Done:
        set_rows({Row{RowKind::OpenInFinder, "", chosen_path_},
                  Row{RowKind::Continue, "", ""}});
        break;
      case Stage::MissingRom: {
        // The files the machine still needs are the first rows of the list:
        // the user places them in the folder the path field names.
        std::vector<Row> rows;
        for (const std::string& file : missing_files_) {
          rows.push_back(Row{RowKind::File, file, ""});
        }
        rows.push_back(Row{RowKind::OpenInFinder, "", chosen_path_});
        rows.push_back(Row{RowKind::CheckAgain, "", ""});
        // TEM-0245: the way forward.  The guidance names the files the
        // machine still needs, but it never ends the application: the user
        // closes the wizard with "Continue" and the startup continues.
        rows.push_back(Row{RowKind::Continue, "", ""});
        rows.push_back(Row{RowKind::Quit, "", ""});
        set_rows(rows);
        break;
      }
      case Stage::Failed:
        set_rows({Row{RowKind::Retry, "", ""}, Row{RowKind::Quit, "", ""}});
        break;
      case Stage::Hidden:
        set_rows({});
        break;
    }
    if (label_provider_) {
      for (Row& row : rows_) {
        if (row.label.empty()) row.label = label_provider_(row.kind, row.path);
      }
    }
  }

  Stage stage_ = Stage::Hidden;
  Decision decision_ = Decision::None;
  RowKind activated_ = RowKind::None;
  std::string title_;
  std::string message_;
  std::vector<std::string> missing_files_;
  std::string browse_dir_;
  std::string typed_path_;
  std::string chosen_path_;
  std::vector<Row> rows_;
  RowProvider row_provider_;
  LabelProvider label_provider_;
  std::int32_t selected_ = 0;
  std::int32_t first_visible_ = 0;
  std::set<std::pair<std::uint32_t, std::uint64_t>> held_keys_;
  std::int32_t last_tap_index_ = -1;
  std::uint64_t last_tap_time_ = 0;
  bool has_last_tap_ = false;
};

}  // namespace neo::mac
