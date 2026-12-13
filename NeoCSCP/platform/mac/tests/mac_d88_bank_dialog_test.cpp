// TEM-0198: no app/VM launch. Real MacMediaController + picker, spy IMediaPort.
#include "mac_media.hpp"
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace neo;
using namespace neo::mac;
using media::MediaKind;
namespace fs = std::filesystem;

void require(bool ok, const std::string& label) {
  std::cout << (ok ? "PASS " : "FAIL ") << label << '\n';
  if (!ok) throw std::runtime_error(label);
}

void disk(const fs::path& path, int banks) {
  std::ofstream file(path, std::ios::binary);
  for (int i = 0; i < banks; ++i) {
    std::array<char, 0x2b1> bytes{};
    const auto name = "Fixture " + std::to_string(i);
    std::copy(name.begin(), name.end(), bytes.begin());
    bytes[0x1c] = char(0xb1); bytes[0x1d] = 2;
    bytes[0x2b0] = char(0x40 + i);
    file.write(bytes.data(), bytes.size());
  }
}

struct SpyPort final : media::IMediaPort {
  std::vector<media::MediaSlotState> calls;
  bool fail = false;
  Status insert(MediaKind kind, std::uint32_t slot, const std::string& path,
                std::uint32_t bank) override {
    if (fail) return {Status::Unavailable, "fixture mount refusal"};
    calls.push_back({kind, slot, true, path, media::media_file_name_of(path), bank});
    std::cout << "MOUNT_BOUNDARY slot=" << slot << " bank=" << bank << " path=" << path << '\n';
    return {};
  }
  Status eject(MediaKind, std::uint32_t) override { return {}; }
  Result<media::MediaSlotState> query(MediaKind kind, std::uint32_t slot) const override {
    for (auto i = calls.rbegin(); i != calls.rend(); ++i)
      if (i->kind == kind && i->slot == slot) return {Status{}, *i};
    return {Status{}, media::MediaSlotState{kind, slot, false, "", "", 0}};
  }
};

void key(MacMediaController& c, std::uint32_t code) {
  MacHostKeyEvent ev; ev.native_code = code; c.key(ev, "media_picker");
}
void tap(MacMediaController& c, const Rect& rect, std::uint64_t time) {
  MacPointerEvent ev;
  ev.phase = MacPointerPhase::Down; ev.x = rect.x + rect.width / 2;
  ev.y = rect.y + rect.height / 2; ev.timestamp_ms = time;
  c.pointer(ev, "media_picker", "");
}

gui::MediaPickerOutcome selected(const fs::path& path, std::uint32_t slot = 0) {
  return {gui::MediaPickerOutcomeKind::SelectedFile, MediaKind::Floppy,
          slot, path.string(), 0};
}

int main(int argc, char** argv) {
  try {
    require(argc == 2, "fixture output directory supplied");
    const fs::path out = fs::absolute(argv[1]); fs::create_directories(out);
    disk(out / "multi.d88", 3); disk(out / "single.d88", 1);
    disk(out / "many.d88", 64); disk(out / "overflow.d88", 65);
    const Rect vp{0, 0, 960, 640};
    MacD88BankDialog dialog;
    require(dialog.prepare(selected(out / "multi.d88")).ok() && dialog.is_open(),
            "multi-bank opens bank dialog");
    std::vector<std::string> labels;
    auto draw = dialog.build_draw_list(1, vp,
        [&](const std::string& t, int x, int y, PackedRgba8, double scale, DrawList*) {
          labels.push_back(t);
          std::cout << "DRAW_TEXT x=" << x << " y=" << y << " scale=" << scale << " text=" << t << '\n';
        });
    require(draw.status.ok() && draw.value && !draw.value->commands.empty(), "bank dialog emits production DrawList");
    require(std::find(labels.begin(), labels.end(), "[Close]") != labels.end() &&
            std::find(labels.begin(), labels.end(), "[Cancel]") == labels.end(), "cancel button renders [Close]");
    labels.clear();
    dialog.build_draw_list(1, vp,
        [&](const std::string& text, int, int, PackedRgba8, double, DrawList*) {
          labels.push_back(text);
        }, "ja");
    require(std::find(labels.begin(), labels.end(), "[閉じる]") != labels.end() &&
            std::find(labels.begin(), labels.end(), "[Close]") == labels.end(),
            "Japanese bank action uses mac_strings resource");
    gui::MediaFilePicker baseline;
    gui::MediaPickerRequest req; req.initial_directory = out.string();
    require(baseline.open(req).ok(), "existing media picker opens");
    baseline.layout_for_viewport(vp); dialog.picker().layout_for_viewport(vp);
    require(baseline.metrics().row_height == dialog.picker().metrics().row_height &&
            baseline.glyph_scale() == dialog.picker().glyph_scale(), "measured same row height and glyph scale as media dialog");
    std::cout << "MEASURE row_height=" << baseline.metrics().row_height << " scale=" << baseline.glyph_scale() << '\n';
    for (const auto& row : dialog.picker().visible_rows())
      std::cout << "ROW " << row.id << " x=" << row.rect.x << " y=" << row.rect.y
                << " w=" << row.rect.width << " h=" << row.rect.height << " label=" << row.label << '\n';

    SpyPort port;
    media::MediaMachineProfile profile; profile.machine_id = "x1turbo";
    profile.slots = {{MediaKind::Floppy, 2}};
    MacMediaOptions options; options.initial_directory = out.string();
    auto made = MacMediaController::create(profile, &port, nullptr, options);
    require(made.status.ok() && made.value.has_value(), "production controller created without app or VM");
    auto& c = **made.value; c.set_viewport(vp);
    require(c.request_open_for_slot(MediaKind::Floppy, 0).ok(), "file picker opened");
    c.picker().layout_for_viewport(vp);
    Rect file_row{};
    for (const auto& visible : c.picker().visible_rows())
      if (visible.full_path == (out / "multi.d88").string()) file_row = visible.rect;
    require(file_row.width > 0, "multi-bank file visible in original file dialog");
    tap(c, file_row, 100);
    require(!c.bank_dialog_open() && port.calls.empty(), "first file tap selects only");
    tap(c, file_row, 200);
    require(c.bank_dialog_open(), "file dialog double tap opens bank dialog before mount");
    require(port.calls.empty(), "no mount before bank choice");
    c.picker().layout_for_viewport(vp);
    const auto row = c.picker().visible_rows()[2].rect;
    tap(c, row, 1000);
    require(port.calls.empty() && c.picker().selected_index() == 2, "first bank tap selects only");
    tap(c, row, 1100);
    require(port.calls.size() == 1 && port.calls.back().bank == 2 && port.calls.back().slot == 0 &&
            port.calls.back().path == (out / "multi.d88").string(), "second bank tap mounts chosen original path and bank 2");
    require(!c.picker_open() && !c.bank_dialog_open(), "successful mount closes dialog");
    auto state = c.manager().state(MediaKind::Floppy, 0);
    require(state.value && state.value->occupied && state.value->bank == 2, "manager records selected bank 2");
    auto next = c.manager().state(MediaKind::Floppy, 1);
    require(next.value && !next.value->occupied && port.calls.size() == 1, "no automatic open of next drive");

    c.request_open_for_slot(MediaKind::Floppy, 0);
    require(c.apply_picker_outcome(selected(out / "single.d88")).ok(), "single-bank selection succeeds");
    require(!c.picker_open() && !c.bank_dialog_open() && port.calls.size() == 2 && port.calls.back().bank == 0,
            "single bank mounts immediately at bank 0 with no dialog after previously mounting bank 2");

    c.apply_picker_outcome(selected(out / "multi.d88", 1));
    key(c, 125); key(c, 36);
    require(port.calls.size() == 3 && port.calls.back().slot == 1 && port.calls.back().bank == 1,
            "keyboard Down Return mounts selected bank on requested drive 1 only");
    c.apply_picker_outcome(selected(out / "multi.d88"));
    c.picker().layout_for_viewport(vp);
    tap(c, c.picker().visible_rows().back().rect, 2000);
    require(!c.picker_open() && port.calls.size() == 3, "[Close] single tap closes without mounting");
    c.apply_picker_outcome(selected(out / "multi.d88")); key(c, 53);
    require(!c.picker_open() && port.calls.size() == 3, "Escape closes without mounting");

    c.apply_picker_outcome(selected(out / "multi.d88")); port.fail = true; key(c, 36);
    require(c.bank_dialog_open() && !c.picker().error_banner().empty(), "mount refusal stays in bank dialog with error");
    port.fail = false; key(c, 36);
    require(!c.picker_open() && port.calls.size() == 4 && port.calls.back().bank == 0, "retry mounts without reopening bank dialog");

    c.apply_picker_outcome(selected(out / "many.d88"));
    for (int i = 0; i < 63; ++i) key(c, 125);
    require(c.picker().selected_index() == 63 && c.picker().scroll_offset() > 0, "64-bank list follows keyboard scrolling");
    key(c, 36);
    require(port.calls.back().bank == 63, "last of 64 banks maps to bank 63");
    require(!c.apply_picker_outcome(selected(out / "overflow.d88")).ok() && !c.bank_dialog_open(), "over-limit container rejected");
    std::ofstream(out / "truncated.d88", std::ios::binary) << "short";
    require(!c.apply_picker_outcome(selected(out / "truncated.d88")).ok(), "truncated D88 rejected before mount");
    require(port.calls.size() == 5, "invalid containers cause no mount");
    std::cout << "RESULT: PASS (controller/picker + IMediaPort boundary; actual core mount not asserted)\n";
  } catch (const std::exception& e) { std::cerr << "RESULT: FAIL " << e.what() << '\n'; return 1; }
}
