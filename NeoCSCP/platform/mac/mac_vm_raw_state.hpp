#pragma once

#include <cctype>
#include <string>
#include <utility>
#include <vector>

namespace neo::mac {

// A name/value pair exposed by the core DEVICE debugger state display. Values
// preserve the core's raw debugger text; no device-specific meaning is inferred.
struct MacVmNamedStateValue {
  std::string name;
  std::string value;
};

namespace detail {

inline std::string trim_debug_state_text(const std::string& text) {
  std::size_t begin = 0;
  while (begin < text.size() &&
         std::isspace(static_cast<unsigned char>(text[begin])) != 0) {
    ++begin;
  }
  std::size_t end = text.size();
  while (end > begin &&
         std::isspace(static_cast<unsigned char>(text[end - 1])) != 0) {
    --end;
  }
  return text.substr(begin, end - begin);
}

inline void append_debug_state_field(const std::string& text,
                                    std::vector<MacVmNamedStateValue>* values) {
  const std::string field = trim_debug_state_text(text);
  const std::size_t equal = field.find('=');
  if (equal == std::string::npos) return;
  const std::string name = trim_debug_state_text(field.substr(0, equal));
  const std::string value = trim_debug_state_text(field.substr(equal + 1));
  if (!name.empty() && !value.empty()) {
    values->push_back(MacVmNamedStateValue{name, value});
  }
}

inline bool is_title_case_debug_key(const std::string& token) {
  if (token.size() < 2u ||
      std::isupper(static_cast<unsigned char>(token.front())) == 0) {
    return false;
  }
  bool has_lower = false;
  for (unsigned char ch : token) {
    if (std::isalpha(ch) == 0) return false;
    if (std::islower(ch) != 0) has_lower = true;
  }
  return has_lower;
}

inline bool is_debug_key_token(const std::string& token) {
  if (token.empty()) return false;
  if (token.size() >= 3u && token.front() == '(' && token.back() == ')') {
    for (std::size_t i = 1; i + 1u < token.size(); ++i) {
      const unsigned char ch = static_cast<unsigned char>(token[i]);
      if (std::isupper(ch) == 0 && std::isdigit(ch) == 0 && ch != '_') return false;
    }
    return true;
  }
  if (is_title_case_debug_key(token)) return true;
  if (std::isupper(static_cast<unsigned char>(token.front())) == 0) return false;
  for (unsigned char ch : token) {
    if (std::isupper(ch) == 0 && std::isdigit(ch) == 0 && ch != '\'' &&
        ch != ':' && ch != '_' && ch != '-') {
      return false;
    }
  }
  return true;
}

inline std::size_t debug_state_key_start(const std::string& line,
                                         std::size_t equal) {
  std::size_t token_end = equal;
  while (token_end > 0u &&
         std::isspace(static_cast<unsigned char>(line[token_end - 1u])) != 0) {
    --token_end;
  }
  std::size_t token_start = token_end;
  while (token_start > 0u &&
         std::isspace(static_cast<unsigned char>(line[token_start - 1u])) == 0) {
    --token_start;
  }
  const std::string last_token = line.substr(token_start, token_end - token_start);
  if (!is_debug_key_token(last_token)) return std::string::npos;

  std::size_t key_start = token_start;
  if (is_title_case_debug_key(last_token)) {
    std::size_t previous_end = token_start;
    while (previous_end > 0u) {
      while (previous_end > 0u &&
             std::isspace(static_cast<unsigned char>(line[previous_end - 1u])) != 0) {
        --previous_end;
      }
      const std::size_t previous_start = previous_end;
      while (previous_end > 0u &&
             std::isspace(static_cast<unsigned char>(line[previous_end - 1u])) == 0) {
        --previous_end;
      }
      const std::string previous =
          line.substr(previous_end, previous_start - previous_end);
      if (!is_title_case_debug_key(previous)) break;
      key_start = previous_end;
    }
  }
  return key_start;
}

}  // namespace detail

// DEVICE::get_debug_regs_info is the only generic named-state surface in the
// current core. It formats fields with two-or-more spaces between entries and
// single spaces inside labels/values. Preserve the text rather than guessing
// widths, endianness, or register semantics.
inline std::vector<MacVmNamedStateValue> parse_mac_debug_state_values(
    const std::string& text) {
  std::vector<MacVmNamedStateValue> values;
  std::size_t line_begin = 0;
  while (line_begin < text.size()) {
    const std::size_t line_end = text.find_first_of("\r\n", line_begin);
    const std::size_t end = line_end == std::string::npos ? text.size() : line_end;
    const std::string line = text.substr(line_begin, end - line_begin);
    std::vector<std::pair<std::size_t, std::size_t>> fields;
    std::size_t equal = line.find('=');
    while (equal != std::string::npos) {
      const std::size_t key_start = detail::debug_state_key_start(line, equal);
      if (key_start != std::string::npos &&
          (fields.empty() || key_start >= fields.back().second)) {
        fields.emplace_back(key_start, equal);
      }
      equal = line.find('=', equal + 1u);
    }
    for (std::size_t i = 0; i < fields.size(); ++i) {
      const std::size_t value_end =
          i + 1u < fields.size() ? fields[i + 1u].first : line.size();
      detail::append_debug_state_field(
          line.substr(fields[i].first, value_end - fields[i].first), &values);
    }
    if (line_end == std::string::npos) break;
    line_begin = line_end + 1u;
    if (text[line_end] == '\r' && line_begin < text.size() &&
        text[line_begin] == '\n') {
      ++line_begin;
    }
  }
  return values;
}

}  // namespace neo::mac
