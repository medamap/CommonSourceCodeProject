#pragma once

#include "gui/media_picker.hpp"
#include "mac_strings.hpp"

namespace neo::mac {

// Translate the shared picker's action row only at the Mac presentation edge.
// Row identity, hit testing and cancellation semantics remain in the picker.
inline gui::MediaPickerTextFn mac_picker_labels(
    const gui::MediaPickerTextFn& text_fn, const std::string& locale) {
  if (!text_fn) return {};
  return [text_fn, close = mac_ui_string("media.close", locale)](
             const std::string& text, std::int32_t x, std::int32_t y,
             PackedRgba8 color, double scale, DrawList* list) {
    text_fn(text == "[Cancel]" ? close : text, x, y, color, scale, list);
  };
}

}  // namespace neo::mac
