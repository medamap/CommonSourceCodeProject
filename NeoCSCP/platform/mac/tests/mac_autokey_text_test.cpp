#include "mac_autokey_text.hpp"

#include <cassert>
#include <iostream>
#include <string>

int main() {
  using neo::mac::kMaxAutoKeyTextBytes;
  using neo::mac::normalize_auto_key_text;

  std::string normalized;
  std::string error;
  const std::string program = "10 PRINT \"HELLO\"\r\n20 END\nRUN\r";
  assert(normalize_auto_key_text(program, &normalized, &error));
  assert(normalized == "10 PRINT \"HELLO\"\r20 END\rRUN\r");
  assert(error.empty());

  assert(normalize_auto_key_text("A\tB\rC", &normalized, &error));
  assert(normalized == "A\tB\rC");

  assert(!normalize_auto_key_text("", &normalized, &error));
  assert(error == "text must not be empty");
  assert(!normalize_auto_key_text("PRINT \"日本語\"", &normalized, &error));
  assert(error.find("non-ASCII") != std::string::npos);
  assert(!normalize_auto_key_text(std::string("A\0B", 3), &normalized, &error));
  assert(!normalize_auto_key_text(std::string(kMaxAutoKeyTextBytes + 1, 'A'),
                                  &normalized, &error));
  assert(normalize_auto_key_text(std::string(kMaxAutoKeyTextBytes, 'A'),
                                 &normalized, &error));
  assert(normalized.size() == kMaxAutoKeyTextBytes);

  std::cout << "mac_autokey_text_test: all checks passed\n";
  return 0;
}
