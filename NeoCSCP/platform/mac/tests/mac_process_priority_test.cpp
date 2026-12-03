#include "mac_process_priority.hpp"

#include <cstdlib>
#include <iostream>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

int main() {
  using namespace neo::mac;
  int parsed = 0;
  if (!process_nice_for_command("process_nice_minus5", &parsed) || parsed != -5 ||
      !process_nice_for_command("process_nice_0", &parsed) || parsed != 0 ||
      !process_nice_for_command("process_nice_5", &parsed) || parsed != 5 ||
      !process_nice_for_command("process_nice_10", &parsed) || parsed != 10 ||
      !process_nice_for_command("process_nice_19", &parsed) || parsed != 19 ||
      process_nice_for_command("process_nice_foo", &parsed) ||
      apply_process_nice(-21).ok() || apply_process_nice(20).ok()) {
    std::cerr << "FAIL: priority command mapping or range\n";
    return 1;
  }
  // Changing nice may be irreversible without privileges. Restrict the OS
  // change to a short-lived child and never raise this test runner's nice.
  const pid_t child = fork();
  if (child < 0) return 2;
  if (child == 0) {
    int before = 0;
    if (!read_process_nice(&before).ok() || before >= 19) {
      std::cerr << "FAIL: cannot read or lower child priority\n";
      std::exit(1);
    }
    const int target = before + 1;
    const auto changed = apply_process_nice(target);
    int after = 0;
    const auto read = read_process_nice(&after);
    if (!changed.ok() || !read.ok() || after != target) {
      std::cerr << "FAIL: child priority change: " << changed.detail << '\n';
      std::exit(1);
    }
    std::cout << "child getpriority before=" << before << " after=" << after << '\n';
    std::exit(0);
  }
  int status = 0;
  if (waitpid(child, &status, 0) != child || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    std::cerr << "FAIL: child priority test\n";
    return 1;
  }
  std::cout << "PASS: priority helper tests\n";
  return 0;
}
