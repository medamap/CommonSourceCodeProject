#include "mac_quit_confirmation.hpp"

#include <cassert>
#include <iostream>

int main() {
  neo::mac::MacQuitConfirmation confirmation;
  int prompts = 0;
  int exits = 0;

  confirmation.request([&] { ++prompts; return false; }, [&] { ++exits; });
  assert(prompts == 1 && exits == 0);  // Cancellation leaves the app running.

  confirmation.request([&] {
    ++prompts;
    // A second Quit event in AppKit's nested modal loop must not open a
    // second alert or request an exit.
    confirmation.request([&] { ++prompts; return true; }, [&] { ++exits; });
    assert(prompts == 2 && exits == 0);
    return true;
  }, [&] { ++exits; });
  assert(prompts == 2 && exits == 1);

  // A cancelled dialog must also release the re-entry guard.
  confirmation.request([&] { ++prompts; return false; }, [&] { ++exits; });
  confirmation.request([&] { ++prompts; return true; }, [&] { ++exits; });
  assert(prompts == 4 && exits == 2);

  std::cout << "PASS: quit confirmation cancel, accept, and re-entry\n";
}
