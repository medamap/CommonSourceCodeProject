#pragma once

// Minimal file-spool mailbox of the Windows port (TEM-0420 slice 2).
//
// The same JSONL wire format the mac control plane uses
// (`serialize_control_envelope_json` / `parse_control_envelope_json` in
// `mac_cp_base.cpp`): one JSON object per line in
// `<mailbox>/inbox/commands.jsonl`, replies appended to
// `<mailbox>/outbox/replies.jsonl`.  Field names and status names are
// identical so the same client tooling speaks to both ports.  The alert
// gating of the mac transport is NOT implemented in slice 2 (the `alert/`
// directory is created but never consulted); the slice report records it.
//
// This file includes no core header and no SDK header.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace neo::win {

// Status codes of the envelope.  The wire names match the mac
// `status_code_name` names verbatim.
enum class MailStatus : int {
  Ok = 0,
  InvalidArgument = 1,
  Unsupported = 2,
  StaleGeneration = 3,
  Unavailable = 13,
};

const char* mail_status_name(MailStatus code);
MailStatus mail_status_from_name(const std::string& name);

struct MailEnvelope {
  std::string request_id;
  std::string command;
  std::string payload;
  std::uint64_t sequence = 0;
  std::uint64_t frame_index = 0;
  std::uint64_t virtual_time_us = 0;
  std::uint64_t generation = 0;
  bool is_reply = false;
  MailStatus status = MailStatus::Ok;
  std::string status_detail;
};

std::string json_escape(const std::string& value);
std::string serialize_envelope(const MailEnvelope& env);
bool parse_envelope(const std::string& json_line, MailEnvelope* out);

// Append-only file spool.  Inbox reads resume from the last offset, so a
// restarted reader never replays a command; outbox writes are always
// appends.  Missing spool files are normal (no client yet), not an error.
class FileSpool {
 public:
  FileSpool(std::string inbox_path, std::string outbox_path);

  bool poll(std::vector<MailEnvelope>* out_messages, std::size_t max_messages,
            std::string* error);
  bool send(const MailEnvelope& reply, std::string* error);

 private:
  std::string inbox_path_;
  std::string outbox_path_;
  std::uint64_t inbox_read_offset_ = 0;
};

}  // namespace neo::win
