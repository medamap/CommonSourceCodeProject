#pragma once

#include "gui/media_picker.hpp"

#include <array>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace neo::mac {

// A directory view of container members lets the bank dialog use the exact
// media picker's geometry, scrolling, double-tap, keyboard and modal rules.
// These entries are view identities only; they are never passed to the VM.
class MacD88BankDialog {
  class BankView final : public gui::IFileSystemPort {
   public:
    std::vector<gui::FileSystemEntry> entries;
    Result<std::vector<gui::FileSystemEntry>> list_directory(
        const std::string&) const override { return {Status{}, entries}; }
    std::optional<std::string> parent_directory(const std::string&) const override {
      return std::nullopt;
    }
    bool is_regular_file(const std::string& path) const override {
      for (const auto& entry : entries) if (entry.full_path == path) return true;
      return false;
    }
    bool is_directory(const std::string&) const override { return true; }
  };

 public:
  MacD88BankDialog() : view_(std::make_shared<BankView>()), picker_(view_) {}

  // Single-bank and non-D88 selections need no second dialog. Parse every
  // header before offering a choice; malformed containers must not be mounted.
  Status prepare(const gui::MediaPickerOutcome& file) {
    close();
    if (file.media_kind != media::MediaKind::Floppy) return {};
    const auto ext = media::media_extension_of(file.path);
    if (ext != ".d88" && ext != ".d77" && ext != ".d8e" && ext != ".1dd") return {};
    std::ifstream input(file.path, std::ios::binary | std::ios::ate);
    if (!input) return {Status::Unavailable, "cannot read D88 container"};
    const auto end = input.tellg();
    if (end < 0) return {Status::Unavailable, "cannot size D88 container"};
    const auto length = static_cast<std::uint64_t>(end);
    std::uint64_t offset = 0;
    while (offset < length && view_->entries.size() < 64u) {
      std::array<unsigned char, 0x20> header{};
      input.seekg(static_cast<std::streamoff>(offset));
      input.read(reinterpret_cast<char*>(header.data()), header.size());
      if (!input) return malformed();
      const std::uint32_t size = header[0x1c] | (std::uint32_t(header[0x1d]) << 8) |
          (std::uint32_t(header[0x1e]) << 16) | (std::uint32_t(header[0x1f]) << 24);
      if (size < 0x2b0u || size > 0x380000u || size > length - offset) return malformed();
      std::string name;
      // D88 names use legacy encodings. Keep the view UTF-8 safe; the bank
      // number always identifies even unnamed or non-ASCII members uniquely.
      for (std::size_t i = 0; i < 17u && header[i] != 0; ++i)
        name += header[i] >= 0x20 && header[i] < 0x7f ? char(header[i]) : '?';
      std::ostringstream label;
      label << "Bank " << std::setw(2) << std::setfill('0') << view_->entries.size();
      if (!name.empty()) label << "  " << name;
      const std::string id = "d88-bank/" + std::to_string(view_->entries.size());
      view_->entries.push_back({label.str(), id, false, size});
      offset += size;
    }
    if (offset != length || view_->entries.empty()) return malformed();
    if (view_->entries.size() == 1u) return {};
    pending_ = file;
    gui::MediaPickerRequest request;
    request.kind = file.media_kind;
    request.slot = file.slot;
    request.title = "Select D88 Bank - " + media::media_file_name_of(file.path);
    request.initial_directory = "Banks";
    return picker_.open(request);
  }

  bool is_open() const { return picker_.is_open(); }
  void close() { picker_.close(); view_->entries.clear(); pending_ = {}; }
  gui::MediaFilePicker& picker() { return picker_; }
  const gui::MediaFilePicker& picker() const { return picker_; }

  gui::MediaPickerOutcome resolve(const gui::MediaPickerOutcome& choice) const {
    auto out = pending_;
    out.kind = choice.kind;
    if (choice.kind == gui::MediaPickerOutcomeKind::SelectedFile) {
      out.kind = gui::MediaPickerOutcomeKind::None;
      for (std::size_t i = 0; i < view_->entries.size(); ++i) {
        if (view_->entries[i].full_path == choice.path) {
          out.kind = choice.kind;
          out.bank = static_cast<std::uint32_t>(i);
          break;
        }
      }
    }
    return out;
  }

  Result<DrawList> build_draw_list(Generation generation, const Rect& viewport,
                                  const gui::MediaPickerTextFn& text_fn) const {
    const gui::MediaPickerTextFn labels = text_fn ? gui::MediaPickerTextFn{
        [text_fn](const std::string& text, std::int32_t x, std::int32_t y,
                  PackedRgba8 color, double scale, DrawList* list) {
          text_fn(text == "[Cancel]" ? "[Close]" : text, x, y, color, scale, list);
        }} : gui::MediaPickerTextFn{};
    return picker_.build_draw_list(generation, viewport, labels);
  }

 private:
  static Status malformed() {
    return {Status::UnsupportedFormat, "invalid D88 bank container"};
  }
  std::shared_ptr<BankView> view_;
  gui::MediaFilePicker picker_;
  gui::MediaPickerOutcome pending_{};
};

}  // namespace neo::mac
