#include "mac_menu_config.hpp"

#include "mac_config_rotation.hpp"
#include "mac_vm.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace neo::mac {
namespace {

// The section and the key of every field of the configuration of the
// machine.
//
// The names are the names of the configuration of the core, so that the file
// of the machine is the file the core reads and writes.  The fields the
// core does not persist have no entry here: they stay in memory.
//
// `is_core_field` distinguishes the 5 persisted fields owned by the M4
// persistent-pipeline generated config (`NeoCSCP/src/wasm/x1turbo/src/config.cpp`)
// from the frontend-only GUI fields that protected core never references.
struct FieldEntry {
  const char* field;
  const char* section;
  const char* key;
  bool is_bool;
  bool is_core_field;
  std::size_t offset;
};

const FieldEntry kFields[] = {
    {"scan_line", "Control", "ScanLine", true, true, offsetof(MacMenuConfig, scan_line)},
    {"drive_vm_in_opecode", "Control", "DriveVMInOpecode", true, true,
     offsetof(MacMenuConfig, drive_vm_in_opecode)},
    {"mouse_enabled", "Mouse", "MouseEnabled", true, false,
     offsetof(MacMenuConfig, mouse_enabled)},
    {"mouse_sensitivity", "Mouse", "MouseSensitivity", false, false,
     offsetof(MacMenuConfig, mouse_sensitivity)},
    {"wheel_sensitivity", "Mouse", "WheelSensitivity", false, false,
     offsetof(MacMenuConfig, wheel_sensitivity)},
    {"shader_type", "Screen", "ShaderType", false, false, offsetof(MacMenuConfig, shader_type)},
    {"shader_dot", "Screen", "ShaderDot", false, false, offsetof(MacMenuConfig, shader_dot)},
    {"shader_superimpose", "Screen", "ShaderSuperImpose", false, false,
     offsetof(MacMenuConfig, shader_superimpose)},
    {"screen_top_margin", "Screen", "ScreenTopMargin", false, false,
     offsetof(MacMenuConfig, screen_top_margin)},
    {"screen_bottom_margin", "Screen", "ScreenBottomMargin", false, false,
     offsetof(MacMenuConfig, screen_bottom_margin)},
    {"screen_left_margin", "Screen", "ScreenLeftMargin", false, false,
     offsetof(MacMenuConfig, screen_left_margin)},
    {"screen_right_margin", "Screen", "ScreenRightMargin", false, false,
     offsetof(MacMenuConfig, screen_right_margin)},
    {"screen_vertical_system_iconsize", "Screen", "ScreenVerticalSystemIconSize", false, false,
     offsetof(MacMenuConfig, screen_vertical_system_iconsize)},
    {"screen_horizontal_system_iconsize", "Screen", "ScreenHorizontalSystemIconSize", false, false,
     offsetof(MacMenuConfig, screen_horizontal_system_iconsize)},
    {"screen_vertical_file_iconsize", "Screen", "ScreenVerticalFileIconSize", false, false,
     offsetof(MacMenuConfig, screen_vertical_file_iconsize)},
    {"screen_horizontal_file_iconsize", "Screen", "ScreenHorizontalFileIconSize", false, false,
     offsetof(MacMenuConfig, screen_horizontal_file_iconsize)},
    {"sound_on", "Sound", "SoundOn", true, false, offsetof(MacMenuConfig, sound_on)},
    {"sound_frequency", "Sound", "Frequency", false, true, offsetof(MacMenuConfig, sound_frequency)},
    {"sound_latency", "Sound", "Latency", false, true, offsetof(MacMenuConfig, sound_latency)},
    {"sound_strict_rendering", "Sound", "StrictRendering", true, true,
     offsetof(MacMenuConfig, sound_strict_rendering)},
};

// The fields the menu writes in memory but the core does not persist.
struct MemoryField {
  const char* field;
  std::size_t offset;
  bool is_bool;
};

const MemoryField kMemoryFields[] = {
    {"cpu_power", offsetof(MacMenuConfig, cpu_power), false},
    {"full_speed", offsetof(MacMenuConfig, full_speed), true},
    {"romaji_to_kana", offsetof(MacMenuConfig, romaji_to_kana), true},
};

const FieldEntry* find_field(const std::string& field) {
  for (const FieldEntry& entry : kFields) {
    if (field == entry.field) return &entry;
  }
  return nullptr;
}

const MemoryField* find_memory_field(const std::string& field) {
  for (const MemoryField& entry : kMemoryFields) {
    if (field == entry.field) return &entry;
  }
  return nullptr;
}

// The value of the field of the configuration.
//
// The fields are read and written through their own type: the flags of the
// configuration are booleans and the other fields are integers.
std::int32_t load_value(const MacMenuConfig& config, std::size_t offset, bool is_bool) {
  if (is_bool) {
    return *reinterpret_cast<const bool*>(reinterpret_cast<const char*>(&config) + offset) ? 1 : 0;
  }
  return *reinterpret_cast<const int32_t*>(reinterpret_cast<const char*>(&config) + offset);
}

void store_value(MacMenuConfig* config, std::size_t offset, bool is_bool,
                 std::int32_t value) {
  if (is_bool) {
    *reinterpret_cast<bool*>(reinterpret_cast<char*>(config) + offset) = value != 0;
    return;
  }
  *reinterpret_cast<int32_t*>(reinterpret_cast<char*>(config) + offset) = value;
}

std::string trim(const std::string& text) {
  std::size_t begin = 0;
  std::size_t end = text.size();
  while (begin < end && std::isspace(static_cast<unsigned char>(text[begin])) != 0) ++begin;
  while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1])) != 0) --end;
  return text.substr(begin, end - begin);
}

// One key of the file of the configuration.
struct Entry {
  std::string section;
  std::string key;
  std::string value;
};

// The file of the configuration, as its keys.
//
// The file of the machine of the core is an ini file: the keys are grouped
// in sections, and the sections and the keys of the other parts of the
// machine are kept as they are.
std::vector<Entry> read_entries(const std::string& path, bool* exists) {
  std::vector<Entry> entries;
  std::ifstream file(path);
  if (!file.is_open()) {
    *exists = false;
    return entries;
  }
  *exists = true;
  std::string section;
  std::string text;
  while (std::getline(file, text)) {
    const std::size_t comment = text.find_first_of("#;");
    if (comment != std::string::npos) text = text.substr(0, comment);
    const std::string line = trim(text);
    if (line.empty()) continue;
    if (line.front() == '[') {
      const std::size_t close = line.find(']');
      if (close == std::string::npos) continue;
      section = trim(line.substr(1, close - 1));
      continue;
    }
    const std::size_t separator = line.find('=');
    if (separator == std::string::npos) continue;
    entries.push_back(Entry{section, trim(line.substr(0, separator)),
                            trim(line.substr(separator + 1))});
  }
  return entries;
}

// The names the core reads for the sizes of the icons of the files.
//
// The core writes the sizes of the icons of the files under one name and
// reads them under another one.  The file of the machine of the core holds
// the name the core writes, so the name the core reads is accepted as
// well.
const char* const kVerticalFileIconSizeKey = "ScreenVerticalIconFileSize";
const char* const kHorizontalFileIconSizeKey = "ScreenHorizontalIconFileSize";

bool is_alias_key(const FieldEntry& entry, const std::string& key) {
  if (entry.field == std::string("screen_vertical_file_iconsize")) {
    return key == kVerticalFileIconSizeKey;
  }
  if (entry.field == std::string("screen_horizontal_file_iconsize")) {
    return key == kHorizontalFileIconSizeKey;
  }
  return false;
}

// The field of the configuration a key of the file holds.
const FieldEntry* field_of_key(const std::string& section, const std::string& key) {
  for (const FieldEntry& field : kFields) {
    if (section != field.section) continue;
    if (key == field.key || is_alias_key(field, key)) return &field;
  }
  return nullptr;
}

// The marker keys of the margins of the Mac-only schema (TEM-0181).
//
// The original has no such keys: it reads and writes the value key only
// (src/config.cpp:349-350 and 624-625) and the default margins live in
// the program (src/Android/android_main.cpp:1557-1558).  The marker keys are
// read once, as the authority of the files the earlier builds wrote (the
// migration of TEM-0262), and they are dropped when the file is written
// again.
const char* const kTopMarginSetKey = "ScreenTopMarginSet";
const char* const kBottomMarginSetKey = "ScreenBottomMarginSet";

// True for the marker keys of the margins.
//
// The markers are only ever written in the [Screen] section, but the drop
// does not look at the section: the keys leave the file whatever section they
// are in.
bool is_margin_set_marker(const std::string& section, const std::string& key) {
  (void)section;
  return key == kTopMarginSetKey || key == kBottomMarginSetKey;
}

// The value of a marker key: true when the marker says that the margin was
// set.  A marker that is not a number says the same as a zero marker.
bool marker_says_set(const std::string& value) {
  try {
    std::size_t parsed = 0;
    const long number = std::stol(value, &parsed);
    if (parsed != value.size()) return false;
    return number != 0;
  } catch (const std::exception&) {
    return false;
  }
}

} // namespace

bool MacMenuConfigPort::read(const std::string& field, std::int32_t* value) const {
  if (config_ == nullptr || value == nullptr) return false;
  const FieldEntry* entry = find_field(field);
  if (entry != nullptr) {
    if (entry->is_core_field && core_config_ != nullptr) {
      if (core_config_->read_core_config_int(field, value)) return true;
    }
    *value = load_value(*config_, entry->offset, entry->is_bool);
    return true;
  }
  const MemoryField* memory = find_memory_field(field);
  if (memory != nullptr) {
    if (core_config_ != nullptr) {
      if (core_config_->read_core_config_int(field, value)) return true;
    }
    *value = load_value(*config_, memory->offset, memory->is_bool);
    return true;
  }
  if (core_config_ != nullptr) {
    return core_config_->read_core_config_int(field, value);
  }
  return false;
}

bool MacMenuConfigPort::write(const std::string& field, std::int32_t value) {
  if (config_ == nullptr) return false;
  const FieldEntry* entry = find_field(field);
  if (entry != nullptr) {
    store_value(config_, entry->offset, entry->is_bool, value);
    if (!loading_) {
      if (entry->field == std::string("screen_top_margin")) config_->screen_top_margin_set = true;
      if (entry->field == std::string("screen_bottom_margin")) config_->screen_bottom_margin_set = true;
    }
    if (entry->is_core_field && core_config_ != nullptr) {
      (void)core_config_->write_core_config_int(field, value);
    }
    return true;
  }
  const MemoryField* memory = find_memory_field(field);
  if (memory != nullptr) {
    store_value(config_, memory->offset, memory->is_bool, value);
    if (core_config_ != nullptr) {
      (void)core_config_->write_core_config_int(field, value);
    }
    return true;
  }
  if (core_config_ != nullptr) {
    return core_config_->write_core_config_int(field, value);
  }
  return false;
}

void sync_mac_menu_config_from_core(const IMacVmConfig& core_config,
                                    MacMenuConfig* config) {
  if (config == nullptr) return;
  for (const FieldEntry& entry : kFields) {
    if (!entry.is_core_field) continue;
    std::int32_t value = 0;
    if (core_config.read_core_config_int(entry.field, &value)) {
      store_value(config, entry.offset, entry.is_bool, value);
    }
  }
  for (const MemoryField& memory : kMemoryFields) {
    std::int32_t value = 0;
    if (core_config.read_core_config_int(memory.field, &value)) {
      store_value(config, memory.offset, memory.is_bool, value);
    }
  }
}

void sync_mac_menu_config_to_core(const MacMenuConfig& config,
                                  IMacVmConfig* core_config) {
  if (core_config == nullptr) return;
  for (const FieldEntry& entry : kFields) {
    if (!entry.is_core_field) continue;
    const std::int32_t value = load_value(config, entry.offset, entry.is_bool);
    (void)core_config->write_core_config_int(entry.field, value);
  }
  for (const MemoryField& memory : kMemoryFields) {
    const std::int32_t value = load_value(config, memory.offset, memory.is_bool);
    (void)core_config->write_core_config_int(memory.field, value);
  }
}

namespace {

neo::Status read_mac_menu_config_filtered(const std::string& path,
                                          MacMenuConfig* config,
                                          bool frontend_only) {
  if (config == nullptr) {
    return neo::Status{neo::Status::InvalidArgument, "the configuration of the menu is missing"};
  }
  if (path.empty()) return neo::Status{};
  bool exists = false;
  const std::vector<Entry> entries = read_entries(path, &exists);
  if (!exists) return neo::Status{};
  MacMenuConfigPort port(config);
  port.set_loading(true);

  // The presence of the value key of a margin says that the margin was set:
  // that is the form of the original (src/config.cpp:349-350 reads the value
  // key, the default margins live in the program,
  // src/Android/android_main.cpp:1557-1558).
  //
  // The marker keys of the earlier Mac-only schema (TEM-0181) are read once,
  // as the authority of the files those builds wrote: the marker wins over
  // the value key (0 means unset even when a value key is there, 1 means set
  // even when the value is 0).  They are dropped when the file is written
  // again (TEM-0262).
  bool top_marker = false;
  bool top_marker_set = false;
  bool bottom_marker = false;
  bool bottom_marker_set = false;
  bool top_value = false;
  bool bottom_value = false;
  for (const Entry& entry : entries) {
    if (entry.section != "Screen") continue;
    if (entry.key == kTopMarginSetKey) {
      top_marker = true;
      top_marker_set = marker_says_set(entry.value);
    } else if (entry.key == kBottomMarginSetKey) {
      bottom_marker = true;
      bottom_marker_set = marker_says_set(entry.value);
    } else if (entry.key == "ScreenTopMargin") {
      top_value = true;
    } else if (entry.key == "ScreenBottomMargin") {
      bottom_value = true;
    }
  }

  std::int32_t top_number = 0;
  std::int32_t bottom_number = 0;
  for (const Entry& entry : entries) {
    const FieldEntry* field = field_of_key(entry.section, entry.key);
    if (field == nullptr) continue;
    if (frontend_only && field->is_core_field) continue;
    std::int32_t value = 0;
    try {
      std::size_t parsed = 0;
      const long number = std::stol(entry.value, &parsed);
      if (parsed != entry.value.size()) {
        return neo::Status{neo::Status::InvalidArgument,
                           "the value of the configuration is not a number: " + entry.key};
      }
      value = static_cast<std::int32_t>(number);
    } catch (const std::exception&) {
      return neo::Status{neo::Status::InvalidArgument,
                         "the value of the configuration is not a number: " + entry.key};
    }
    if (field->field == std::string("screen_top_margin")) top_number = value;
    if (field->field == std::string("screen_bottom_margin")) bottom_number = value;
    if (!port.write(field->field, value)) {
      return neo::Status{neo::Status::InvalidArgument,
                         "the configuration has no such field: " + std::string(field->field)};
    }
  }

  // The margins that are not set carry the default margins
  // (src/Android/android_main.cpp:1557-1558), the ones that are set carry
  // the value of the file, 0 included.
  const MacMenuConfig defaults;
  config->screen_top_margin_set = top_marker ? top_marker_set : top_value;
  config->screen_top_margin = config->screen_top_margin_set && top_value
                                  ? top_number
                                  : defaults.screen_top_margin;
  config->screen_bottom_margin_set = bottom_marker ? bottom_marker_set : bottom_value;
  config->screen_bottom_margin = config->screen_bottom_margin_set && bottom_value
                                     ? bottom_number
                                     : defaults.screen_bottom_margin;
  return neo::Status{};
}

neo::Status write_mac_menu_config_filtered(const std::string& path,
                                           const MacMenuConfig& config,
                                           bool frontend_only) {
  if (path.empty()) {
    return neo::Status{neo::Status::InvalidArgument, "the path of the configuration is empty"};
  }
  bool exists = false;
  std::vector<Entry> entries = read_entries(path, &exists);
  MacMenuConfigPort port(const_cast<MacMenuConfig*>(&config));

  // The marker keys of the earlier Mac-only schema are dropped: the original
  // has no such keys (src/config.cpp) and the presence of the value key says
  // that the margin was set.
  entries.erase(std::remove_if(entries.begin(), entries.end(),
                               [](const Entry& entry) {
                                 return is_margin_set_marker(entry.section, entry.key);
                               }),
                entries.end());

  // The values of the fields of the menu, as the text of the file.
  std::vector<Entry> written;
  for (const FieldEntry& field : kFields) {
    if (frontend_only && field.is_core_field) continue;
    // A margin that is not set has no value key: the default margin of the
    // program applies (src/Android/android_main.cpp:1557-1558).  A margin
    // that is set keeps its value, 0 included.
    const bool is_top_margin = field.field == std::string("screen_top_margin");
    const bool is_bottom_margin = field.field == std::string("screen_bottom_margin");
    if ((is_top_margin && !config.screen_top_margin_set) ||
        (is_bottom_margin && !config.screen_bottom_margin_set)) {
      // The key of the file is removed: the margin is not set.
      entries.erase(std::remove_if(entries.begin(), entries.end(),
                                   [&field](const Entry& entry) {
                                     return entry.section == field.section &&
                                            entry.key == field.key;
                                   }),
                    entries.end());
      continue;
    }
    std::int32_t value = 0;
    if (!port.read(field.field, &value)) continue;
    Entry entry;
    entry.section = field.section;
    entry.key = field.key;
    entry.value = std::to_string(value);
    // The key of the file is replaced when the file already holds it.
    bool replaced = false;
    for (Entry& existing : entries) {
      if (existing.section != entry.section) continue;
      if (existing.key != entry.key && !is_alias_key(field, existing.key)) continue;
      existing.value = entry.value;
      if (existing.key != entry.key) existing.key = entry.key;
      replaced = true;
      break;
    }
    if (replaced) continue;
    written.push_back(entry);
  }

  std::ostringstream file;
  // Group entries by section in order of first appearance so each [Section]
  // header is emitted at most once (matching Win32/core PrivateProfile INI
  // semantics) while preserving unrelated sections and keys.
  struct SectionGroup {
    std::string name;
    std::vector<Entry> items;
  };
  std::vector<SectionGroup> grouped;
  const auto append_grouped = [&](const Entry& entry) {
    for (SectionGroup& group : grouped) {
      if (group.name == entry.section) {
        group.items.push_back(entry);
        return;
      }
    }
    grouped.push_back(SectionGroup{entry.section, {entry}});
  };
  for (const Entry& entry : entries) append_grouped(entry);
  for (const Entry& entry : written) append_grouped(entry);

  for (const SectionGroup& group : grouped) {
    if (!group.name.empty()) {
      file << "[" << group.name << "]\n";
    }
    for (const Entry& entry : group.items) {
      file << entry.key << "=" << entry.value << "\n";
    }
  }
  // The write of the file of the machine rotates the backups of the
  // configuration when the content really changes (TEM-0231).
  return write_config_with_rotation(path, file.str());
}

} // namespace

std::string mac_menu_config_path(const std::string& directory,
                                 const std::string& machine) {
  if (machine.empty()) return std::string();
  std::string path = directory;
  if (!path.empty() && path.back() != '/') path += '/';
  path += machine;
  path += ".ini";
  return path;
}

neo::Status read_mac_menu_config(const std::string& path, MacMenuConfig* config) {
  return read_mac_menu_config_filtered(path, config, false);
}

neo::Status write_mac_menu_config(const std::string& path, const MacMenuConfig& config) {
  return write_mac_menu_config_filtered(path, config, false);
}

neo::Status read_mac_menu_frontend_config(const std::string& path, MacMenuConfig* config) {
  return read_mac_menu_config_filtered(path, config, true);
}

neo::Status write_mac_menu_frontend_config(const std::string& path, const MacMenuConfig& config) {
  return write_mac_menu_config_filtered(path, config, true);
}

} // namespace neo::mac
