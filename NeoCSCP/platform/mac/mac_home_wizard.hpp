#pragma once

#include "mac_dialog_layout.hpp"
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
//   Location   the choice of the home folder.  TEM-0253 (the decision of
//              the boss) narrowed this stage down to exactly three choices:
//              the folder the app sits in, the Documents place and the
//              Application Support place.  The list of the sub folders and
//              the line for a typed path are gone: the stage is the choice
//              of the first run, not a browser.
//   Confirm    the confirmation of the chosen folder.
//   Done       the completion notice.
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
// at the bottom of the wizard, inside the panel of the wizard.
class MacHomeWizard {
 public:
  enum class Stage : std::uint8_t {
    Hidden = 0,
    Location,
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
    RowKind kind = RowKind::UseCurrent;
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
    // The margin the text keeps on the left and on the right inside the
    // panel (TEM-0253: no text touches the edge of the panel).
    std::int32_t margin = 0;
    // The number of the lines of the message.
    std::int32_t message_lines = 5;
    // The factor of the atlas of the title and of the content (the body
    // of the text and the legend of the keys).  TEM-0253.
    double title_scale = 1.0;
    double content_scale = 1.0;
    // The effective height of the text of the title and of the content,
    // in pixels.  TEM-0253.
    std::int32_t title_height = 16;
    std::int32_t content_height = 16;
  };

  // The provider of the rows of the choice list.  The shell answers with
  // the three choices of the first run (the folder of the app, the
  // Documents place and the Application Support place).
  using RowProvider = std::function<std::vector<Row>()>;

  // The provider of the text of a row (the localized labels of the wizard).
  using LabelProvider = std::function<std::string(RowKind, const std::string&)>;

  // --- the lifecycle of the wizard -------------------------------------

  // Opens the wizard in the Location stage.  The folder is the folder the
  // app sits in (the folder of the ini of the machine), not the home
  // directory of the user: TEM-0253.
  bool open(const std::string& app_folder) {
    if (is_open()) return false;
    stage_ = Stage::Location;
    decision_ = Decision::None;
    activated_ = RowKind::UseCurrent;
    app_folder_ = app_folder;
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

  // The folder the app sits in (the folder of the ini of the machine).
  // It is the folder the first choice of the wizard offers.
  const std::string& app_folder() const { return app_folder_; }
  void set_app_folder(std::string dir) {
    app_folder_ = std::move(dir);
    refresh_rows();
  }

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
  // the selection points at), in the notice stages the chosen home.
  std::string path_field_text() const {
    if (stage_ == Stage::Location) {
      const Row* row = selected_row();
      if (row != nullptr && !row->path.empty()) return row->path;
      return app_folder_;
    }
    return chosen_path_.empty() ? app_folder_ : chosen_path_;
  }

  // --- the layout ------------------------------------------------------

  // The number of the lines of the message of a stage.  The first run
  // explains itself (five lines), the notices are short.
  static std::int32_t message_lines_of(Stage stage) {
    switch (stage) {
      case Stage::Location:
        return kMessageLines;
      case Stage::MissingRom:
        return 4;
      default:
        return 2;
    }
  }

  // The stage that shows the field of the path.  The first run does not
  // show it: it shows the title, the explanation, the three choices and
  // the legend of the keys (TEM-0253).
  static bool shows_path_field(Stage stage) { return stage != Stage::Location; }

  // The layout of the wizard in a window.
  //
  // `visible_rows` is the number of the rows of the list that are shown
  // (the stage decides it: the first run shows three choices).  The
  // layout follows the size of the window (TEM-0253): the panel grows
  // with it, the content is drawn about three times as large as it was,
  // and the legend of the keys is a band inside the panel, at its bottom.
  static Layout layout(const neo::Rect& viewport, Stage stage,
                       std::int32_t visible_rows) {
    Layout out;
    const std::int32_t rows = std::max(0, visible_rows);
    const DialogMetrics metrics = mac_dialog_metrics(
        viewport, kDialogPanelWidthEm, rows, message_lines_of(stage),
        shows_path_field(stage));
    out.row_height = metrics.row_height;
    out.visible_rows = rows;
    out.message_lines = metrics.message_lines;
    out.margin = metrics.margin;
    out.title_scale = metrics.title_scale;
    out.content_scale = metrics.content_scale;
    out.title_height = metrics.title_height;
    out.content_height = metrics.content_height;
    out.panel = mac_dialog_panel_rect(viewport, metrics);
    const std::int32_t x = out.panel.x;
    const std::int32_t y = out.panel.y;
    const std::int32_t inner = std::max(0, out.panel.width - 2 * metrics.pad);
    out.title = mac_dialog_text_rect(out.panel, metrics, y + metrics.pad,
                                      metrics.title_box);
    const std::int32_t message_y = out.title.y + metrics.title_box + metrics.gap;
    out.message = mac_dialog_text_rect(out.panel, metrics, message_y,
                                       metrics.message_box);
    const std::int32_t field_y = message_y + metrics.message_box + metrics.gap;
    out.path_field = {x + metrics.pad, field_y, inner, metrics.field_box};
    const std::int32_t list_y = field_y + metrics.field_box + metrics.gap;
    out.list = {x + metrics.pad, list_y, inner, rows * metrics.row_height};
    out.footer = mac_dialog_footer_rect(out.panel, metrics);
    return out;
  }

  // The layout of the wizard with the default number of the rows (the
  // unit checks and the callers that do not know the stage).
  static Layout layout(const neo::Rect& viewport) {
    return layout(viewport, Stage::Confirm, kVisibleRows);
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
        // TEM-0253: the wizard does not browse any more (the first run
        // offers three choices only), so the left key changes nothing.
        return Decision::None;
      case kRight:
        if (stage_ == Stage::Location) {
          activate_selected();
        }
        return Decision::None;
      case kReturn:
      case kKeypadEnter:
        activate_selected();
        return decision_;
      default:
        break;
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
    activate_selected();
    return decision_;
  }

 private:
  // The number of the rows of the list that are visible at once.
  static constexpr std::int32_t kVisibleRows = 8;

  // The number of the lines of the message of the wizard.
  static constexpr std::int32_t kMessageLines = kDialogMessageLines;

  static constexpr std::uint32_t kLeft = 123, kRight = 124;
  static constexpr std::uint32_t kDown = 125, kUp = 126;
  static constexpr std::uint32_t kReturn = 36, kKeypadEnter = 76;
  static constexpr std::uint32_t kEscape = 53;

  static bool contains(const neo::Rect& r, std::int32_t x, std::int32_t y) {
    return x >= r.x && y >= r.y && x < r.x + r.width && y < r.y + r.height;
  }

  // The layout of the wizard with the rows of the current stage: the
  // drawn list and the list of the hit test have to agree.
  Layout layout_of(const neo::Rect& viewport) const {
    return layout(viewport, stage_, visible_row_count());
  }

  // The number of the rows of the list that are shown.
  std::int32_t visible_row_count() const {
    return std::min(static_cast<std::int32_t>(rows_.size()), kVisibleRows);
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
        choose(app_folder_);
        break;
      case RowKind::Documents:
      case RowKind::AppSupport:
        choose(row->path);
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
        // TEM-0253: the first run offers exactly three choices: the
        // folder the app sits in, the Documents place and the
        // Application Support place.  The list of the sub folders and
        // the line for a typed path are not part of this stage.
        std::vector<Row> provided = row_provider_ ? row_provider_() : std::vector<Row>();
        std::vector<Row> rows;
        for (const RowKind kind : {RowKind::UseCurrent, RowKind::Documents,
                                   RowKind::AppSupport}) {
          for (const Row& row : provided) {
            if (row.kind == kind) rows.push_back(row);
          }
        }
        set_rows(rows);
        break;
      }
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
  std::string app_folder_;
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
