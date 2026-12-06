#pragma once

// The rotation of the backups of the configuration file of the machine
// (TEM-0231, the "Undo Config" ticket).
//
// The configuration of the machine is ONE file ({machine}.ini).  Every time
// the file is written AND its content actually changes, the backups are
// rotated first: the content that was in the file becomes the newest backup
// ({machine}.ini.0), the backups move one generation back
// ({machine}.ini.1 ... {machine}.ini.9) and the oldest generation is pushed
// out.  Ten generations are kept.
//
// A write whose content is identical to the content of the current file does
// NOT rotate: otherwise a plain start/quit cycle would flush the history of
// the configuration with duplicates.
//
// The "Undo Config" action swaps the current file with its newest backup
// ({machine}.ini.0): the undo and the redo are the same operation, so the
// action can be pressed again to go back.
//
// The module is a header: the port of the machine has no other source file
// of its own for it, and the tests of the ticket read it directly.

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>

#include "neo/types.hpp"

namespace neo::mac {

// The number of the generations of the backups that are kept.
inline constexpr int kConfigBackupGenerations = 10;

namespace detail {

// Removes a file when it exists.  The push-out of the oldest generation is
// the runtime behaviour of the application, not a command of a shell.
inline void remove_config_file_if_present(const std::string& path) {
  std::error_code ec;
  std::filesystem::remove(path, ec);
}

inline bool config_file_exists(const std::string& path) {
  std::error_code ec;
  return std::filesystem::is_regular_file(path, ec);
}

}  // namespace detail

// The path of the backup of the given generation (0 = the newest one).
inline std::string config_backup_path(const std::string& ini_path, int generation) {
  if (generation < 0 || generation >= kConfigBackupGenerations) return std::string();
  return ini_path + "." + std::to_string(generation);
}

// Reads the whole file.  Returns false when the file does not exist.
inline bool read_config_file(const std::string& path, std::string* content) {
  if (content != nullptr) content->clear();
  if (path.empty()) return false;
  std::ifstream file(path, std::ios::binary);
  if (!file.is_open()) return false;
  std::ostringstream buffer;
  buffer << file.rdbuf();
  if (content != nullptr) *content = buffer.str();
  return true;
}

// Writes a file (no rotation, no backup): the plain writer of the port.
inline Status write_config_file(const std::string& path, const std::string& content) {
  if (path.empty()) {
    return Status{Status::InvalidArgument, "the path of the configuration is empty"};
  }
  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  if (!file.is_open()) {
    return Status{Status::Unavailable, "the configuration file cannot be written: " + path};
  }
  file.write(content.data(), static_cast<std::streamsize>(content.size()));
  file.flush();
  if (!file.good()) {
    return Status{Status::Unavailable, "failed while writing the configuration file: " + path};
  }
  return Status{};
}

// Rotates the generations of the backups of `ini_path`.
//
// `previous` is the content that was in the file before the write that is
// about to happen: it becomes the newest backup (.0).  The older backups move
// one generation back and the oldest generation (.9) is pushed out.
//
// An empty `previous` means that there was no file before the write: there
// is nothing to rotate then.
inline Status rotate_config_backups(const std::string& ini_path, const std::string& previous) {
  if (ini_path.empty()) {
    return Status{Status::InvalidArgument, "the path of the configuration is empty"};
  }
  // Nothing was in the file before the write: there is no generation to
  // rotate.
  if (previous.empty()) return Status{};

  // The oldest generation is pushed out, then every generation moves one
  // step back (the newest one first, so that no generation is overwritten
  // before it was moved).
  detail::remove_config_file_if_present(
      config_backup_path(ini_path, kConfigBackupGenerations - 1));
  for (int generation = kConfigBackupGenerations - 2; generation >= 0; --generation) {
    const std::string from = config_backup_path(ini_path, generation);
    if (!detail::config_file_exists(from)) continue;
    std::error_code ec;
    std::filesystem::rename(from, config_backup_path(ini_path, generation + 1), ec);
    if (ec) {
      // The rename is not possible (a different file system, a permission):
      // the copy keeps the rotation going.
      std::filesystem::copy_file(from, config_backup_path(ini_path, generation + 1),
                                 std::filesystem::copy_options::overwrite_existing, ec);
      if (ec) {
        return Status{Status::Unavailable,
                      "the backups of the configuration could not be rotated: " + ec.message()};
      }
      detail::remove_config_file_if_present(from);
    }
  }
  // The content that was in the file becomes the newest backup.
  return write_config_file(config_backup_path(ini_path, 0), previous);
}

// Writes `content` to `path`.  The backups are rotated first when the content
// differs from the content of the current file; a write with an identical
// content does not rotate.
inline Status write_config_with_rotation(const std::string& path, const std::string& content) {
  if (path.empty()) {
    return Status{Status::InvalidArgument, "the path of the configuration is empty"};
  }
  std::string current;
  const bool exists = read_config_file(path, &current);
  if (exists && current == content) {
    // The content does not change: the history of the configuration is kept.
    return write_config_file(path, content);
  }
  const Status rotated = rotate_config_backups(path, exists ? current : std::string());
  if (!rotated.ok()) return rotated;
  return write_config_file(path, content);
}

// Swaps the current file with its newest backup ({machine}.ini.0).
//
// The content of the file becomes the content of the backup and the content
// of the backup becomes the content of the file, so the operation can be
// repeated to go back.  The swap does not rotate the backups.
//
// `swapped` receives false when there is no backup to swap with.
inline Status swap_config_with_backup(const std::string& ini_path, bool* swapped) {
  if (swapped != nullptr) *swapped = false;
  if (ini_path.empty()) {
    return Status{Status::InvalidArgument, "the path of the configuration is empty"};
  }
  const std::string backup = config_backup_path(ini_path, 0);
  if (!detail::config_file_exists(backup)) {
    return Status{Status::Unavailable,
                  "there is no backup of the configuration to undo: " + backup};
  }
  std::string current;
  std::string previous;
  if (!read_config_file(ini_path, &current)) current.clear();
  if (!read_config_file(backup, &previous)) {
    return Status{Status::Unavailable, "the backup of the configuration cannot be read: " + backup};
  }
  // The swap does not rotate the backups: the two files trade their content.
  const Status to_backup = write_config_file(backup, current);
  if (!to_backup.ok()) return to_backup;
  const Status to_current = write_config_file(ini_path, previous);
  if (!to_current.ok()) return to_current;
  if (swapped != nullptr) *swapped = true;
  return Status{};
}

}  // namespace neo::mac
