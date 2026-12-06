// The file level test of the rotation of the backups of the configuration
// of the machine and of the swap of the "Undo Config" action (TEM-0231).
//
// The test writes a file of the configuration in a fresh directory and reads
// the generations back: the contents of the generations, their order and
// the case of a write whose content does not change.

#include "mac_config_rotation.hpp"

#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

void check(bool ok, const std::string& name) {
  if (!ok) {
    ++g_failures;
    std::cout << "FAIL: " << name << "\n";
    return;
  }
  std::cout << "PASS: " << name << "\n";
}

std::string read_file(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  if (!file.is_open()) return std::string();
  return std::string((std::istreambuf_iterator<char>(file)),
                     std::istreambuf_iterator<char>());
}

bool exists(const std::string& path) {
  std::error_code ec;
  return std::filesystem::is_regular_file(path, ec);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::cout << "usage: mac_config_rotation_test <work directory>\n";
    return 2;
  }
  const std::filesystem::path work(argv[1]);
  std::error_code ec;
  std::filesystem::create_directories(work, ec);
  const std::string ini = (work / "x1turbo.ini").string();

  // The first write: there is no file before it, so there is no generation
  // to rotate.
  {
    const auto status = neo::mac::write_config_with_rotation(ini, "[mac]\nmachine = x1turbo\n");
    check(status.ok(), "the first write succeeds");
    check(read_file(ini) == "[mac]\nmachine = x1turbo\n", "the first write lands in the file");
    check(!exists(neo::mac::config_backup_path(ini, 0)), "the first write rotates nothing");
  }

  // The second write with another content: the content that was in the file
  // becomes the newest backup.
  {
    const auto status = neo::mac::write_config_with_rotation(ini, "[mac]\nmachine = x1turbo\nfullscreen = true\n");
    check(status.ok(), "the second write succeeds");
    check(read_file(neo::mac::config_backup_path(ini, 0)) == "[mac]\nmachine = x1turbo\n",
          "the oldest content becomes the backup .0");
    check(read_file(ini) == "[mac]\nmachine = x1turbo\nfullscreen = true\n",
          "the new content is in the file");
    check(!exists(neo::mac::config_backup_path(ini, 1)), "the generation .1 is still empty");
  }

  // A write whose content does not change does not rotate.
  {
    const std::string before = read_file(neo::mac::config_backup_path(ini, 0));
    const auto status = neo::mac::write_config_with_rotation(ini, "[mac]\nmachine = x1turbo\nfullscreen = true\n");
    check(status.ok(), "the write of an identical content succeeds");
    check(read_file(neo::mac::config_backup_path(ini, 0)) == before,
          "a write with an identical content does not rotate");
    check(!exists(neo::mac::config_backup_path(ini, 1)), "the generation .1 is still empty");
  }

  // The generations move one step back with every write that changes the
  // content, and the oldest generation is pushed out.
  {
    for (int generation = 1; generation <= 12; ++generation) {
      const std::string content =
          "[mac]\nmachine = x1turbo\nfullscreen = true\ngeneration = " +
          std::to_string(generation) + "\n";
      const auto status = neo::mac::write_config_with_rotation(ini, content);
      check(status.ok(), "the write of the generation succeeds");
    }
    // Twelve writes after the first two: the newest backup holds the
    // content of the write before the last one.
    check(read_file(neo::mac::config_backup_path(ini, 0)) ==
              "[mac]\nmachine = x1turbo\nfullscreen = true\ngeneration = 11\n",
          "the backup .0 holds the content before the last write");
    check(read_file(neo::mac::config_backup_path(ini, 1)) ==
              "[mac]\nmachine = x1turbo\nfullscreen = true\ngeneration = 10\n",
          "the backup .1 holds the content before that one");
    check(read_file(neo::mac::config_backup_path(ini, 9)) ==
              "[mac]\nmachine = x1turbo\nfullscreen = true\ngeneration = 2\n",
          "the backup .9 holds the tenth generation");
    check(!exists(neo::mac::config_backup_path(ini, 10)),
          "there is no generation beyond the ninth");
  }

  // The swap of the "Undo Config" action: the file and the newest backup
  // trade their content, and the swap can be repeated to go back.
  {
    const std::string current = read_file(ini);
    const std::string backup = read_file(neo::mac::config_backup_path(ini, 0));
    bool swapped = false;
    const auto status = neo::mac::swap_config_with_backup(ini, &swapped);
    check(status.ok(), "the swap succeeds");
    check(swapped, "the swap reports that it swapped");
    check(read_file(ini) == backup, "the file holds the content of the backup");
    check(read_file(neo::mac::config_backup_path(ini, 0)) == current,
          "the backup holds the content of the file");
    // The swap does not rotate the generations.
    check(read_file(neo::mac::config_backup_path(ini, 1)) ==
              "[mac]\nmachine = x1turbo\nfullscreen = true\ngeneration = 10\n",
          "the swap does not rotate the generations");

    bool swapped_back = false;
    const auto back = neo::mac::swap_config_with_backup(ini, &swapped_back);
    check(back.ok(), "the second swap succeeds");
    check(swapped_back, "the second swap reports that it swapped");
    check(read_file(ini) == current, "the second swap goes back");
    check(read_file(neo::mac::config_backup_path(ini, 0)) == backup,
          "the second swap restores the backup");
  }

  // The swap without a backup is refused.
  {
    const std::filesystem::path other = work / "other.ini";
    std::ofstream file(other, std::ios::trunc);
    file << "[mac]\n";
    file.close();
    bool swapped = true;
    const auto status = neo::mac::swap_config_with_backup(other.string(), &swapped);
    check(!status.ok(), "the swap without a backup fails");
    check(!swapped, "the swap without a backup swaps nothing");
  }

  if (g_failures != 0) {
    std::cout << "FAIL: " << g_failures << " checks failed\n";
    return 1;
  }
  std::cout << "PASS: the rotation of the backups of the configuration and the swap\n";
  return 0;
}
