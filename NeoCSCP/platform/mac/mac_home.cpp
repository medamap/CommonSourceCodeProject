#include "platform/mac/mac_home.hpp"

#include "mac_config_rotation.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <vector>

namespace neo::mac {
namespace {

std::string trim(const std::string& value) {
  const std::size_t first = value.find_first_not_of(" \t\r\n");
  if (first == std::string::npos) return std::string();
  const std::size_t last = value.find_last_not_of(" \t\r\n");
  return value.substr(first, last - first + 1);
}

std::string parent_dir(const std::string& path) {
  const std::size_t slash = path.find_last_of('/');
  if (slash == std::string::npos) return std::string();
  if (slash == 0) return "/";
  return path.substr(0, slash);
}

bool starts_with(const std::string& value, const std::string& prefix) {
  return value.size() >= prefix.size() && value.compare(0, prefix.size(), prefix) == 0;
}

}  // namespace

std::string mac_home_ini_path(const std::string& bundle_path,
                              const std::string& user_home,
                              const std::string& machine) {
  if (starts_with(bundle_path, "/Applications/")) {
    return user_home + "/Library/Application Support/NeoCSCP/" + machine + ".ini";
  }
  return parent_dir(bundle_path) + "/" + machine + ".ini";
}

std::string mac_home_documents_default(const std::string& user_home,
                                       const std::string& machine) {
  return user_home + "/Documents/NeoCSCP/" + machine + "ROM";
}

std::string mac_home_appsupport_default(const std::string& user_home,
                                        const std::string& machine) {
  return user_home + "/Library/Application Support/NeoCSCP/" + machine + "ROM";
}

bool mac_path_is_directory(const std::string& path) {
  std::error_code ec;
  return std::filesystem::is_directory(path, ec);
}

std::vector<std::string> mac_home_visible_subfolders(const std::string& dir) {
  std::vector<std::string> names;
  if (dir.empty()) return names;
  std::error_code ec;
  for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
    if (ec) break;
    std::error_code entry_ec;
    if (!entry.is_directory(entry_ec)) continue;
    const std::string name = entry.path().filename().string();
    // TEM-0253: the hidden folders (the names that start with a dot)
    // are not shown.
    if (!name.empty() && name.front() == '.') continue;
    names.push_back(name);
  }
  std::sort(names.begin(), names.end());
  return names;
}

bool mac_home_read_recorded(const std::string& ini_path, std::string* home_out) {
  std::ifstream in(ini_path);
  if (!in) return false;
  bool in_home_section = false;
  std::string line;
  while (std::getline(in, line)) {
    const std::string text = trim(line);
    if (text.empty() || text[0] == ';' || text[0] == '#') continue;
    if (text.front() == '[') {
      in_home_section = (text == "[home]");
      continue;
    }
    if (!in_home_section) continue;
    const std::size_t eq = text.find('=');
    if (eq == std::string::npos) continue;
    if (trim(text.substr(0, eq)) == "folder") {
      const std::string value = trim(text.substr(eq + 1));
      if (value.empty()) return false;
      if (home_out != nullptr) *home_out = value;
      return true;
    }
  }
  return false;
}

bool mac_home_write_recorded(const std::string& ini_path, const std::string& home,
                             std::string* error) {
  // TEM-0242: the ini of the machine is ONE file: the settings of the
  // emulator, the settings of the Mac shell ([mac]) and the [home] record
  // live in it together.  Writing the record therefore rewrites only the
  // "folder" key of the [home] section and keeps every other line of the
  // file (the file used to be truncated here, which would have dropped the
  // settings of the machine).
  std::error_code ec;
  const std::string parent = parent_dir(ini_path);
  if (!parent.empty()) {
    std::filesystem::create_directories(parent, ec);
    if (ec) {
      if (error != nullptr) *error = "could not create the ini directory: " + ec.message();
      return false;
    }
  }

  std::vector<std::string> lines;
  bool in_home_section = false;
  bool home_section_seen = false;
  bool folder_written = false;
  {
    std::ifstream in(ini_path);
    if (in) {
      std::string line;
      while (std::getline(in, line)) {
        const std::string text = trim(line);
        if (!text.empty() && text.front() == '[') {
          if (in_home_section && !folder_written) {
            lines.push_back("folder = " + home);
            folder_written = true;
          }
          in_home_section = (text == "[home]");
          if (in_home_section) home_section_seen = true;
        } else if (in_home_section && !folder_written) {
          const std::size_t eq = text.find('=');
          if (eq != std::string::npos && trim(text.substr(0, eq)) == "folder") {
            lines.push_back("folder = " + home);
            folder_written = true;
            continue;
          }
        }
        lines.push_back(line);
      }
    }
  }
  if (!folder_written) {
    if (in_home_section) {
      lines.push_back("folder = " + home);
    } else {
      if (home_section_seen) {
        // The [home] section was closed already: its folder line goes back
        // into the section, at its end.
        std::vector<std::string> rebuilt;
        bool in_home = false;
        bool done = false;
        for (const std::string& line : lines) {
          const std::string text = trim(line);
          if (!text.empty() && text.front() == '[') {
            if (in_home && !done) {
              rebuilt.push_back("folder = " + home);
              done = true;
            }
            in_home = (text == "[home]");
          }
          rebuilt.push_back(line);
        }
        if (!done) {
          if (!rebuilt.empty() && !trim(rebuilt.back()).empty()) rebuilt.push_back("");
          rebuilt.push_back("[home]");
          rebuilt.push_back("folder = " + home);
        }
        lines.swap(rebuilt);
      } else {
        if (!lines.empty() && !trim(lines.back()).empty()) lines.push_back("");
        lines.push_back("[home]");
        lines.push_back("folder = " + home);
      }
    }
  }

  std::string content;
  for (const std::string& line : lines) {
    content += line;
    content += "\n";
  }
  // The write of the file of the machine rotates the backups of the
  // configuration when the content really changes (TEM-0231).
  const neo::Status written = write_config_with_rotation(ini_path, content);
  if (!written.ok()) {
    if (error != nullptr) *error = "could not write the ini: " + ini_path;
    return false;
  }
  return true;
}

bool mac_home_resolve(const std::string& ini_path, std::string* home_out) {
  std::string recorded;
  if (!mac_home_read_recorded(ini_path, &recorded)) return false;
  if (!mac_path_is_directory(recorded)) return false;
  if (home_out != nullptr) *home_out = recorded;
  return true;
}

bool mac_home_ensure_tree(const std::string& home, std::string* error) {
  // TEM-0246: the ROM/FONT files of the machine live in the home itself,
  // so only the media folders are created here.  The
  // CommonSourceCodeProject folder of the old layout is not created any
  // more.
  // TEM-0250: the home carries one folder per media kind, and the names of
  // the folders are the names of the media kinds themselves (the way the
  // original names them in src/Android/android_main.cpp: "DISK" / "HDD" /
  // "CD" / "QD" / "TAPE" / "CART" / "BUBBLE" / "BIN").  The picker of a
  // media kind opens on the folder of its kind.
  static const char* const kSubdirs[] = {
      "DISK", "HDD", "CD", "QD", "TAPE", "CART", "BUBBLE", "BIN",
  };
  std::error_code ec;
  std::filesystem::create_directories(home, ec);
  if (ec) {
    if (error != nullptr) *error = "could not create the home folder: " + ec.message();
    return false;
  }
  for (const char* sub : kSubdirs) {
    std::filesystem::create_directories(home + "/" + sub, ec);
    if (ec) {
      if (error != nullptr) {
        *error = std::string("could not create the home subfolder ") + sub + ": " + ec.message();
      }
      return false;
    }
  }
  return true;
}

}  // namespace neo::mac
