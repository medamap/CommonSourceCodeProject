#include "mac_config.hpp"

#include "mac_config_rotation.hpp"

#include <cctype>
#include <cstdio>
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
    const auto digit = static_cast<std::uint64_t>(c - '0');
    if (mag > (limit - digit) / 10) return false;
    mag = mag * 10 + digit;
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
  if (lower == "ja" || lower == "en" || lower == "zh" || lower == "ko" ||
      lower == "fr" || lower == "es") {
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

bool normalize_mac_stretch_mode(const std::string& raw, std::string* canonical_out) {
  std::string lower;
  lower.reserve(raw.size());
  for (const char c : raw) {
    lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  }
  // Old "stretch" meant native aspect-fit, never full-area stretch.
  if (lower == "stretch" || lower == "stretch_aspect") lower = "aspect_stretch";
  if (lower == "fill") lower = "stretch_full";
  if (lower == "dot_by_dot" || lower == "aspect_stretch" || lower == "stretch_full") {
    if (canonical_out) *canonical_out = lower;
    return true;
  }
  return false;
}

// Normalizes a window scale (TEM-0193).
bool normalize_mac_window_scale(std::uint32_t raw, std::uint32_t* canonical_out) {
  if (raw < kMacMinWindowScale || raw > kMacMaxWindowScale) return false;
  if (canonical_out != nullptr) *canonical_out = raw;
  return true;
}

// The size in points of the window for a base size and a window scale.
std::uint32_t mac_scaled_window_size(std::uint32_t base_size, std::uint32_t scale) {
  if (base_size == 0) return 0;
  std::uint32_t canonical = 1;
  if (!normalize_mac_window_scale(scale, &canonical)) canonical = 1;
  const std::uint64_t scaled =
      static_cast<std::uint64_t>(base_size) * static_cast<std::uint64_t>(canonical);
  if (scaled > 0xFFFFFFFFull) return 0xFFFFFFFFu;
  return static_cast<std::uint32_t>(scaled);
}

// The base size in points of the window for a size that a scale produced.
std::uint32_t mac_unscaled_window_size(std::uint32_t scaled_size, std::uint32_t scale) {
  if (scaled_size == 0) return 0;
  std::uint32_t canonical = 1;
  if (!normalize_mac_window_scale(scale, &canonical)) canonical = 1;
  // Round to the nearest base size, so a size that the user dragged is kept.
  const std::uint64_t base =
      (static_cast<std::uint64_t>(scaled_size) + canonical / 2u) / canonical;
  if (base == 0) return 1;
  if (base > 0xFFFFFFFFull) return 0xFFFFFFFFu;
  return static_cast<std::uint32_t>(base);
}

// The path of the legacy shell configuration file (mac_shell.ini) that sits
// next to `path`.  The shell settings used to live in that file of their own;
// they now live in the [mac] section of the machine ini (boss decision
// 2026-12-01: every setting belongs in {machine}.ini).  Returns an empty
// string when `path` itself names the legacy file.
std::string legacy_shell_config_path(const std::string& path) {
  const std::size_t slash = path.find_last_of('/');
  const std::string leaf =
      slash == std::string::npos ? path : path.substr(slash + 1);
  if (leaf == "mac_shell.ini") return std::string();
  if (slash == std::string::npos) return "mac_shell.ini";
  return path.substr(0, slash + 1) + "mac_shell.ini";
}

// Parses the [mac] section of an ini stream into `config`.  *saw_shell_key is
// set when at least one key of the section was present in the stream.
Status parse_shell_config(std::istream& file, MacShellConfig* config,
                          std::string* error, bool* saw_shell_key) {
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
    if (saw_shell_key != nullptr) *saw_shell_key = true;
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
    } else if (key == "host_pad_assignments") {
      config->host_pad_assignments = value;
    } else if (key == "menu_font_path") {
      config->menu_font_path = value;
    } else if (key == "menu_locale") {
      std::string canonical;
      // menu_locale historically tolerated unknown values. Keep accepting
      // those INIs; only recognized locale values affect the menu.
      config->menu_locale = normalize_mac_ui_locale(value, &canonical)
          ? std::move(canonical) : value;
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
    } else if (key == "stretch_mode") {
      std::string canonical;
      if (!normalize_mac_stretch_mode(value, &canonical)) {
        if (error != nullptr) *error = "stretch_mode is invalid: " + value;
        return {Status::InvalidArgument, "stretch_mode is invalid"};
      }
      config->stretch_mode = std::move(canonical);
      config->has_stretch_mode = true;
    } else if (key == "dialog_threshold_gui") {
      if (!parse_u32(value, &config->dialog_threshold_gui) || config->dialog_threshold_gui > 3) {
        if (error != nullptr) *error = "dialog_threshold_gui must be 0..3: " + value;
        return {Status::InvalidArgument, "dialog_threshold_gui must be 0..3"};
      }
    } else if (key == "dialog_threshold_headless") {
      if (!parse_u32(value, &config->dialog_threshold_headless) || config->dialog_threshold_headless > 3) {
        if (error != nullptr) *error = "dialog_threshold_headless must be 0..3: " + value;
        return {Status::InvalidArgument, "dialog_threshold_headless must be 0..3"};
      }
    } else if (key == "sleep_inhibit") {
      if (!parse_bool(value, &config->sleep_inhibit)) {
        if (error != nullptr) *error = "sleep_inhibit is not a boolean: " + value;
        return {Status::InvalidArgument, "sleep_inhibit is not a boolean"};
      }
    } else if (key == "show_fps") {
      if (!parse_bool(value, &config->show_fps)) {
        if (error != nullptr) *error = "show_fps is not a boolean: " + value;
        return {Status::InvalidArgument, "show_fps is not a boolean"};
      }
    } else if (key == "window_scale") {
      std::uint32_t scale = 0;
      if (!parse_u32(value, &scale) ||
          !normalize_mac_window_scale(scale, &scale)) {
        if (error != nullptr) {
          *error = "window_scale must be " + std::to_string(kMacMinWindowScale) +
                   ".." + std::to_string(kMacMaxWindowScale) + ": " + value;
        }
        return {Status::InvalidArgument, "window_scale is out of range"};
      }
      config->window_scale = scale;
      config->has_window_scale = true;
    } else if (key == "process_nice") {
      std::int32_t nice = 0;
      if (!parse_i32(value, &nice) || nice < -20 || nice > 19) {
        if (error != nullptr) *error = "process_nice must be -20..19: " + value;
        return {Status::InvalidArgument, "process_nice must be -20..19"};
      }
      config->process_nice = nice;
      config->has_process_nice = true;
    }
    // The other keys belong to other parts of the port and are ignored here.
  }
  config->has_window_position = (seen_x && seen_y);
  return Status{};
}

Status load_mac_shell_config(const std::string& path, MacShellConfig* config,
                              std::string* error) {
  if (config == nullptr) {
    return {Status::InvalidArgument, "the shell configuration is missing"};
  }
  if (path.empty()) return Status{};

  bool saw_shell_key = false;
  bool target_read = false;
  {
    std::ifstream file(path);
    if (file.is_open()) {
      target_read = true;
      const Status parsed = parse_shell_config(file, config, error, &saw_shell_key);
      if (!parsed.ok()) return parsed;
    }
  }
  if (!saw_shell_key) {
    // Migration: the target file (the machine ini) holds no shell settings
    // yet, so fall back to the legacy mac_shell.ini next to it, if any.
    const std::string legacy = legacy_shell_config_path(path);
    if (!legacy.empty()) {
      std::ifstream file(legacy);
      if (file.is_open()) {
        bool legacy_saw = false;
        const Status parsed =
            parse_shell_config(file, config, error, &legacy_saw);
        if (!parsed.ok()) return parsed;
        return Status{};
      }
    }
  }
  if (!target_read) {
    if (error != nullptr) *error = "the configuration file cannot be read: " + path;
    return {Status::InvalidArgument, "the configuration file cannot be read"};
  }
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

  // The content of the file is built first and written afterwards, so the
  // rotation of the backups of the configuration (TEM-0231) can tell whether
  // the content really changes.
  std::ostringstream out;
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
  // The window scale is always written, so the [mac] section of the ini
  // file of the machine names the magnification of the window.
  {
    std::uint32_t canonical = 1;
    if (!normalize_mac_window_scale(config.window_scale, &canonical)) canonical = 1;
    out << "window_scale = " << canonical << "\n";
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
  if (!config.stretch_mode.empty() &&
      (config.has_stretch_mode || config.stretch_mode != "aspect_stretch")) {
    out << "stretch_mode = " << config.stretch_mode << "\n";
  }
  out << "menu_enabled = " << (config.menu_enabled ? "true" : "false") << "\n";
  if (!config.host_pad_assignments.empty())
    out << "host_pad_assignments = " << config.host_pad_assignments << "\n";
  if (!config.menu_font_path.empty()) {
    out << "menu_font_path = " << config.menu_font_path << "\n";
  }
  if (!config.menu_locale.empty()) {
    out << "menu_locale = " << config.menu_locale << "\n";
  }
  out << "menu_pixel_size = " << config.menu_pixel_size << "\n";
  out << "dialog_threshold_gui = " << config.dialog_threshold_gui << "\n";
  out << "dialog_threshold_headless = " << config.dialog_threshold_headless << "\n";
  out << "sleep_inhibit = " << (config.sleep_inhibit ? "true" : "false") << "\n";
  out << "show_fps = " << (config.show_fps ? "true" : "false") << "\n";
  if (config.has_process_nice) {
    out << "process_nice = " << config.process_nice << "\n";
  }
  if (!preserved.empty()) {
    out << "\n" << preserved;
  }
  // The write of the file of the machine rotates the backups of the
  // configuration when the content really changes (TEM-0231).
  const std::string content = out.str();
  const Status written = write_config_with_rotation(path, content);
  if (!written.ok()) {
    if (error != nullptr) *error = "failed writing configuration file: " + path;
    return {Status::InvalidArgument, "failed writing configuration file"};
  }
  // The settings now live in the target file (the machine ini): remove the
  // legacy mac_shell.ini so the two files cannot drift apart again.
  const std::string legacy = legacy_shell_config_path(path);
  if (!legacy.empty()) std::remove(legacy.c_str());
  return Status{};
}

} // namespace neo::mac
