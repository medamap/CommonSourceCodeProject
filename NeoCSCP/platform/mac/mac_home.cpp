#include "platform/mac/mac_home.hpp"

#include <filesystem>
#include <fstream>
#include <system_error>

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
  std::error_code ec;
  const std::string parent = parent_dir(ini_path);
  if (!parent.empty()) {
    std::filesystem::create_directories(parent, ec);
    if (ec) {
      if (error != nullptr) *error = "could not create the ini directory: " + ec.message();
      return false;
    }
  }
  std::ofstream out(ini_path, std::ios::trunc);
  if (!out) {
    if (error != nullptr) *error = "could not open the ini for writing: " + ini_path;
    return false;
  }
  out << "[home]\nfolder = " << home << "\n";
  out.flush();
  if (!out) {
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
  static const char* const kSubdirs[] = {
      "DISK", "CART", "TAPE", "CD",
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
