#include "mac_config.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace {
int failures = 0;

void check(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ++failures;
  }
}

std::filesystem::path unique_temp_dir() {
  const auto stamp = std::chrono::high_resolution_clock::now()
                         .time_since_epoch().count();
  auto path = std::filesystem::temp_directory_path() /
              ("mac_config_process_nice_" + std::to_string(stamp));
  std::filesystem::create_directories(path);
  return path;
}

void write_file(const std::filesystem::path& path, const std::string& contents) {
  std::ofstream out(path);
  out << contents;
}

std::string read_file(const std::filesystem::path& path) {
  std::ifstream in(path);
  return std::string(std::istreambuf_iterator<char>(in),
                     std::istreambuf_iterator<char>());
}

void test_load(const std::filesystem::path& dir) {
  using namespace neo::mac;
  std::string error;
  MacShellConfig config;
  const auto absent = dir / "absent.ini";
  write_file(absent, "[mac]\nfullscreen = true\n[core]\nfoo = bar\n");
  auto status = load_mac_shell_config(absent.string(), &config, &error);
  check(status.ok(), "loading [mac] config without process_nice succeeds");
  check(!config.has_process_nice, "process_nice omitted means has_process_nice=false");

  const struct { const char* text; std::int32_t value; } valid[] = {
      {"-20", -20}, {"-1", -1}, {"0", 0}, {"19", 19}, {"+7", 7}};
  for (const auto& item : valid) {
    const auto path = dir / (std::string("valid_") + item.text + ".ini");
    write_file(path, std::string("[mac]\nprocess_nice = ") + item.text + "\n");
    config = MacShellConfig{};
    error.clear();
    status = load_mac_shell_config(path.string(), &config, &error);
    check(status.ok(), std::string("accept process_nice ") + item.text);
    check(config.has_process_nice, std::string("mark process_nice present for ") + item.text);
    check(config.process_nice == item.value, std::string("parse process_nice ") + item.text);
  }

  const char* invalid[] = {"-21", "20", "", "abc", "1.5", "--1", "2147483648", "-2147483649",
                           "18446744073709551616"};
  for (std::size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
    const auto path = dir / ("invalid_" + std::to_string(i) + ".ini");
    write_file(path, std::string("[mac]\nprocess_nice = ") + invalid[i] + "\n");
    config = MacShellConfig{};
    error.clear();
    status = load_mac_shell_config(path.string(), &config, &error);
    check(!status.ok(), std::string("reject invalid process_nice '") + invalid[i] + "'");
  }
}

void test_save_reload_and_preservation(const std::filesystem::path& dir) {
  using namespace neo::mac;
  const auto path = dir / "roundtrip.ini";
  write_file(path, "[core]\ncore_setting = keep-me\n\n[video]\nmode = 2\n");

  MacShellConfig config;
  config.has_process_nice = true;
  config.process_nice = -13;
  std::string error;
  auto status = save_mac_shell_config(path.string(), config, &error);
  check(status.ok(), "save process_nice succeeds");
  const std::string saved = read_file(path);
  check(saved.find("process_nice = -13") != std::string::npos,
        "save persists process_nice");
  check(saved.find("[core]\ncore_setting = keep-me") != std::string::npos,
        "save preserves unrelated core section");
  check(saved.find("[video]\nmode = 2") != std::string::npos,
        "save preserves other unrelated sections");

  MacShellConfig loaded;
  error.clear();
  status = load_mac_shell_config(path.string(), &loaded, &error);
  check(status.ok(), "reload saved config succeeds");
  check(loaded.has_process_nice, "reload marks process_nice present");
  check(loaded.process_nice == -13, "reload restores saved process_nice value");
}
}  // namespace

int main() {
  const auto dir = unique_temp_dir();
  test_load(dir);
  test_save_reload_and_preservation(dir);
  std::error_code ignored;
  std::filesystem::remove_all(dir, ignored);
  if (failures != 0) {
    std::cerr << failures << " test assertion(s) failed\n";
    return 1;
  }
  std::cout << "All mac_config process_nice tests passed\n";
  return 0;
}
