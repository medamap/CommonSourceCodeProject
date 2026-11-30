#include "mac_config.hpp"

#include <cctype>
#include <fstream>
#include <sstream>

namespace neo::mac {
namespace {

// The section of the shell settings in the ini file.
constexpr const char* kShellSection = "mac";

std::string trim(const std::string& text) {
  std::size_t begin = 0;
  std::size_t end = text.size();
  while (begin < end && std::isspace(static_cast<unsigned char>(text[begin])) != 0) ++begin;
  while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1])) != 0) --end;
  return text.substr(begin, end - begin);
}

bool parse_bool(const std::string& value, bool* out) {
  if (value == "1" || value == "true" || value == "yes" || value == "on") {
    *out = true;
    return true;
  }
  if (value == "0" || value == "false" || value == "no" || value == "off") {
    *out = false;
    return true;
  }
  return false;
}

bool parse_u32(const std::string& value, std::uint32_t* out) {
  if (value.empty()) return false;
  std::uint64_t parsed = 0;
  for (const char c : value) {
    if (std::isdigit(static_cast<unsigned char>(c)) == 0) return false;
    parsed = parsed * 10 + static_cast<std::uint64_t>(c - '0');
    if (parsed > 0xFFFFFFFFull) return false;
  }
  *out = static_cast<std::uint32_t>(parsed);
  return true;
}

bool parse_i32(const std::string& value, std::int32_t* out) {
  if (value.empty()) return false;
  std::size_t idx = 0;
  bool neg = false;
  if (value[idx] == '-') {
    neg = true;
    ++idx;
  } else if (value[idx] == '+') {
    ++idx;
  }
  if (idx >= value.size()) return false;
  std::uint64_t mag = 0;
  const std::uint64_t limit = neg ? 2147483648ull : 2147483647ull;
  for (; idx < value.size(); ++idx) {
    const char c = value[idx];
    if (std::isdigit(static_cast<unsigned char>(c)) == 0) return false;
    mag = mag * 10 + static_cast<std::uint64_t>(c - '0');
    if (mag > limit) return false;
  }
  *out = neg ? static_cast<std::int32_t>(-static_cast<std::int64_t>(mag))
             : static_cast<std::int32_t>(mag);
  return true;
}

} // namespace

bool normalize_mac_render_backend(const std::string& raw, std::string* canonical_out) {
  std::string lower = trim(raw);
  for (char& ch : lower) {
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  }
  if (lower.empty() || lower == "auto") {
    if (canonical_out != nullptr) *canonical_out = "auto";
    return true;
  }
  if (lower == "metal") {
    if (canonical_out != nullptr) *canonical_out = "metal";
    return true;
  }
  if (lower == "coregraphics" || lower == "core_graphics" ||
      lower == "cg" || lower == "quartz") {
    if (canonical_out != nullptr) *canonical_out = "coregraphics";
    return true;
  }
  if (lower == "direct" || lower == "software" || lower == "cpu") {
    if (canonical_out != nullptr) *canonical_out = "direct";
    return true;
  }
  return false;
}

bool normalize_mac_ui_locale(const std::string& raw, std::string* canonical_out) {
  std::string lower = trim(raw);
  for (char& ch : lower) {
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  }
  if (lower.empty() || lower == "system" || lower == "auto") {
    if (canonical_out != nullptr) *canonical_out = "system";
    return true;
  }
  if (lower == "ja" || lower == "en") {
    if (canonical_out != nullptr) *canonical_out = lower;
    return true;
  }
  return false;
}

bool normalize_mac_display_filter(const std::string& raw, std::string* canonical_out) {
  std::string lower;
  lower.reserve(raw.size());
  for (const char c : raw) {
    lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  }
  if (lower == "bilinear" || lower == "nearest") {
    if (canonical_out != nullptr) *canonical_out = lower;
    return true;
  }
  return false;
}

Status load_mac_shell_config(const std::string& path, MacShellConfig* config,
                              std::string* error) {
  if (config == nullptr) {
    return {Status::InvalidArgument, "the shell configuration is missing"};
  }
  if (path.empty()) return Status{};

  std::ifstream file(path);
  if (!file.is_open()) {
    if (error != nullptr) *error = "the configuration file cannot be read: " + path;
    return {Status::InvalidArgument, "the configuration file cannot be read"};
  }

  std::string section;
  std::string line;
  std::size_t line_number = 0;
  bool seen_x = false;
  bool seen_y = false;
  while (std::getline(file, line)) {
    ++line_number;
    // A trailing comment of a value line is not part of the value.
    const std::size_t comment = line.find_first_of("#;");
    if (comment != std::string::npos) line = line.substr(0, comment);
    const std::string text = trim(line);
    if (text.empty()) continue;
    if (text.front() == '[') {
      const std::size_t close = text.find(']');
      if (close == std::string::npos) {
        if (error != nullptr) {
          *error = "the configuration file has a broken section at line " +
                   std::to_string(line_number);
        }
        return {Status::InvalidArgument, "the configuration file has a broken section"};
      }
      section = trim(text.substr(1, close - 1));
      continue;
    }
    if (section != kShellSection) continue;
    const std::size_t separator = text.find('=');
    if (separator == std::string::npos) {
      if (error != nullptr) {
        *error = "the configuration file has a broken value at line " +
                 std::to_string(line_number);
      }
      return {Status::InvalidArgument, "the configuration file has a broken value"};
    }
    const std::string key = trim(text.substr(0, separator));
    const std::string value = trim(text.substr(separator + 1));
    if (key == "machine") {
      config->machine = value;
    } else if (key == "window_width") {
      if (!parse_u32(value, &config->window_width)) {
        if (error != nullptr) *error = "window_width is not a number: " + value;
        return {Status::InvalidArgument, "window_width is not a number"};
      }
    } else if (key == "window_height") {
      if (!parse_u32(value, &config->window_height)) {
        if (error != nullptr) *error = "window_height is not a number: " + value;
        return {Status::InvalidArgument, "window_height is not a number"};
      }
    } else if (key == "window_x") {
      if (!parse_i32(value, &config->window_x)) {
        if (error != nullptr) *error = "window_x is not an integer: " + value;
        return {Status::InvalidArgument, "window_x is not an integer"};
      }
      seen_x = true;
    } else if (key == "window_y") {
      if (!parse_i32(value, &config->window_y)) {
        if (error != nullptr) *error = "window_y is not an integer: " + value;
        return {Status::InvalidArgument, "window_y is not an integer"};
      }
      seen_y = true;
    } else if (key == "menu_enabled") {
      if (!parse_bool(value, &config->menu_enabled)) {
        if (error != nullptr) *error = "menu_enabled is not a boolean: " + value;
        return {Status::InvalidArgument, "menu_enabled is not a boolean"};
      }
    } else if (key == "menu_font_path") {
      config->menu_font_path = value;
    } else if (key == "menu_locale") {
      config->menu_locale = value;
    } else if (key == "menu_pixel_size") {
      if (!parse_u32(value, &config->menu_pixel_size) || config->menu_pixel_size == 0) {
        if (error != nullptr) *error = "menu_pixel_size is not a number: " + value;
        return {Status::InvalidArgument, "menu_pixel_size is not a number"};
      }
    } else if (key == "fullscreen") {
      if (!parse_bool(value, &config->fullscreen)) {
        if (error != nullptr) *error = "fullscreen is not a boolean: " + value;
        return {Status::InvalidArgument, "fullscreen is not a boolean"};
      }
    } else if (key == "render_backend" || key == "backend") {
      std::string canonical;
      if (!normalize_mac_render_backend(value, &canonical)) {
        if (error != nullptr) *error = "render_backend is invalid: " + value;
        return {Status::InvalidArgument, "render_backend is invalid"};
      }
      config->render_backend = std::move(canonical);
    } else if (key == "ui_locale") {
      std::string canonical;
      if (!normalize_mac_ui_locale(value, &canonical)) {
        if (error != nullptr) *error = "ui_locale is invalid: " + value;
        return {Status::InvalidArgument, "ui_locale is invalid"};
      }
      config->ui_locale = std::move(canonical);
    } else if (key == "display_filter") {
      std::string canonical;
      if (!normalize_mac_display_filter(value, &canonical)) {
        if (error != nullptr) *error = "display_filter is invalid: " + value;
        return {Status::InvalidArgument, "display_filter is invalid"};
      }
      config->display_filter = std::move(canonical);
    }
    // The other keys belong to other parts of the port and are ignored here.
  }
  config->has_window_position = (seen_x && seen_y);
  return Status{};
}

Status save_mac_shell_config(const std::string& path, const MacShellConfig& config,
                              std::string* error) {
  if (path.empty()) {
    return {Status::InvalidArgument, "the shell configuration path is empty"};
  }

  // Preserve any non-[mac] sections from an existing file.
  std::string preserved;
  {
    std::ifstream in(path);
    if (in.is_open()) {
      std::string section;
      std::string line;
      while (std::getline(in, line)) {
        std::string stripped = line;
        const std::size_t comment = stripped.find_first_of("#;");
        if (comment != std::string::npos) stripped = stripped.substr(0, comment);
        const std::string text = trim(stripped);
        if (!text.empty() && text.front() == '[') {
          const std::size_t close = text.find(']');
          if (close != std::string::npos) {
            section = trim(text.substr(1, close - 1));
          }
        }
        if (section != kShellSection) {
          preserved += line;
          preserved += '\n';
        }
      }
    }
  }

  std::ofstream out(path, std::ios::trunc);
  if (!out.is_open()) {
    if (error != nullptr) *error = "the configuration file cannot be written: " + path;
    return {Status::InvalidArgument, "the configuration file cannot be written"};
  }
  out << "[" << kShellSection << "]\n";
  if (!config.machine.empty()) {
    out << "machine = " << config.machine << "\n";
  }
  if (config.window_width > 0) {
    out << "window_width = " << config.window_width << "\n";
  }
  if (config.window_height > 0) {
    out << "window_height = " << config.window_height << "\n";
  }
  if (config.has_window_position) {
    out << "window_x = " << config.window_x << "\n";
    out << "window_y = " << config.window_y << "\n";
  }
  out << "fullscreen = " << (config.fullscreen ? "true" : "false") << "\n";
  if (!config.render_backend.empty() && config.render_backend != "auto") {
    out << "render_backend = " << config.render_backend << "\n";
  }
  if (!config.ui_locale.empty() && config.ui_locale != "system") {
    out << "ui_locale = " << config.ui_locale << "\n";
  }
  if (!config.display_filter.empty() && config.display_filter != "bilinear") {
    out << "display_filter = " << config.display_filter << "\n";
  }
  out << "menu_enabled = " << (config.menu_enabled ? "true" : "false") << "\n";
  if (!config.menu_font_path.empty()) {
    out << "menu_font_path = " << config.menu_font_path << "\n";
  }
  if (!config.menu_locale.empty()) {
    out << "menu_locale = " << config.menu_locale << "\n";
  }
  out << "menu_pixel_size = " << config.menu_pixel_size << "\n";
  if (!preserved.empty()) {
    out << "\n" << preserved;
  }
  out.flush();
  if (!out.good()) {
    if (error != nullptr) *error = "failed writing configuration file: " + path;
    return {Status::InvalidArgument, "failed writing configuration file"};
  }
  return Status{};
}

} // namespace neo::mac
