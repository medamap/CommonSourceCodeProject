#include "mac_cp_vblank.hpp"

#include <chrono>
#include <cstdlib>
#include <map>
#include <sstream>
#include <utility>
#include <vector>

namespace neo::mac {
namespace {

std::uint64_t now_ms() {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());
}

std::string json_string(const std::string& s) {
  std::string out = "\"";
  for (char c : s) {
    if (c == '"' || c == '\\') out += '\\';
    out += c;
  }
  out += '"';
  return out;
}

// The status names of the raw transfer contract of the core.
const char* raw_status_name(std::uint32_t status) {
  static const char* names[] = {"ok",
                                "invalid_request",
                                "stale_generation",
                                "not_found",
                                "not_writable",
                                "out_of_range",
                                "invalid_encoding",
                                "invalid_value",
                                "conflict",
                                "internal_error",
                                "direct_disabled",
                                "direct_unavailable"};
  return status < 12u ? names[status] : "internal_error";
}

// Inserts the VBlank identification into an existing JSON object.
std::string with_vblank_fields(const std::string& json,
                               const MacVBlankEdge& edge,
                               const char* captured_at,
                               const char* acquisition_kind,
                               std::uint64_t armed_sequence) {
  std::string out = json;
  const std::size_t close = out.rfind('}');
  if (close == std::string::npos) return out;
  std::ostringstream extra;
  extra << ",\"captured_at\":" << json_string(captured_at)
        << ",\"acquisition_kind\":" << json_string(acquisition_kind)
        << ",\"vblank_sequence_at_arm\":" << armed_sequence
        << ",\"vblank_sequence\":" << edge.sequence
        << ",\"vblank_clock\":" << edge.clock
        << ",\"vblank_frame_index\":" << edge.frame_index;
  out.insert(close, extra.str());
  return out;
}

}  // namespace

const char* to_string(MacAcquisitionKind kind) {
  switch (kind) {
    case MacAcquisitionKind::FrameSampled: return "frame_sampled";
    case MacAcquisitionKind::InstantSampled: return "instant_sampled";
  }
  return "instant_sampled";
}

MacAcquisitionKind mac_acquisition_kind_for_slot(const std::string& slot_id) {
  // The display state of the machine is quantized by the frame: one
  // acquisition at a VBlank edge is the state of that frame.
  static const char* kFrameSampled[] = {"text_vram", "attribute_vram", "kanji_vram",
                                        "cgrom.ank8", "cgrom.kanji", "pcg.",
                                        "gaiji."};
  for (const char* prefix : kFrameSampled) {
    if (slot_id.find(prefix) != std::string::npos) {
      return MacAcquisitionKind::FrameSampled;
    }
  }
  // CPU registers and main memory are sampled ad hoc: a VBlank edge gives no
  // additional stability guarantee for them.
  return MacAcquisitionKind::InstantSampled;
}

// ---------------------------------------------------------------------------
// MacVBlankService
// ---------------------------------------------------------------------------

bool MacVBlankService::available() const {
  return vblank_ != nullptr && vblank_->vblank_available();
}

std::uint64_t MacVBlankService::sequence() const {
  return vblank_ != nullptr ? vblank_->vblank_sequence() : 0u;
}

bool MacVBlankService::arm(Pending pending) {
  if (!available()) return false;
  const std::uint64_t token = ++next_token_;
  pending.token = token;
  pending.deadline_ms = now_ms() + pending.timeout_ms;
  if (pending.remaining_edges == 0u) pending.remaining_edges = 1u;
  pending_[token] = std::move(pending);

  if (armed_token_ == 0u) {
    armed_token_ = vblank_->arm_vblank_edge(
        [this](const MacVBlankEdge& edge) { this->on_edge(edge); });
    if (armed_token_ == 0u) {
      pending_.erase(token);
      return false;
    }
  }
  return true;
}

void MacVBlankService::cancel(std::uint64_t token) {
  pending_.erase(token);
}

void MacVBlankService::on_edge(const MacVBlankEdge& edge) {
  MacVBlankEdge stamped = edge;
  std::vector<std::function<void(const MacVBlankEdge&)>> ready;
  for (auto it = pending_.begin(); it != pending_.end();) {
    if (it->second.remaining_edges > 0u) --it->second.remaining_edges;
    if (it->second.remaining_edges == 0u) {
      stamped.frame_index = current_frame_index_;
      ready.push_back(it->second.on_edge);
      it = pending_.erase(it);
    } else {
      ++it;
    }
  }
  // The arming of the backend is a one-shot: it is re-armed while an
  // acquisition still waits for an edge (a wait of several edges).
  armed_token_ = 0u;
  if (!pending_.empty()) {
    armed_token_ = vblank_->arm_vblank_edge(
        [this](const MacVBlankEdge& next) { this->on_edge(next); });
  }
  for (const auto& callback : ready) {
    if (callback) callback(stamped);
  }
}

void MacVBlankService::on_frame_begin(const MacStepFrame& frame,
                                      MacMessageQueue* inbox) {
  (void)inbox;
  current_frame_index_ = frame.index;
  const std::uint64_t now = now_ms();
  std::vector<std::function<void()>> expired;
  for (auto it = pending_.begin(); it != pending_.end();) {
    if (now >= it->second.deadline_ms) {
      expired.push_back(it->second.on_timeout);
      it = pending_.erase(it);
    } else {
      ++it;
    }
  }
  if (pending_.empty() && armed_token_ != 0u) {
    vblank_->cancel_vblank_edge(armed_token_);
    armed_token_ = 0u;
  }
  for (const auto& callback : expired) {
    if (callback) callback();
  }
}

void MacVBlankService::on_frame_end(const MacStepFrame& frame,
                                    MacMessageQueue* outbox) {
  (void)frame;
  (void)outbox;
}

// ---------------------------------------------------------------------------
// MacVBlankController
// ---------------------------------------------------------------------------

MacVBlankController::MacVBlankController(IMacVmVBlank* vblank,
                                         IMacVmRawCatalog* raw_catalog,
                                         MacObserveController* observe,
                                         MacControlPlane* control_plane)
    : vblank_(vblank),
      raw_catalog_(raw_catalog),
      observe_(observe),
      control_plane_(control_plane),
      service_(vblank) {}

Result<std::unique_ptr<MacVBlankController>> MacVBlankController::create(
    IMacVmVBlank* vblank,
    IMacVmRawCatalog* raw_catalog,
    MacObserveController* observe,
    MacControlPlane* control_plane) {
  if (vblank == nullptr) {
    return Result<std::unique_ptr<MacVBlankController>>{
        Status{Status::Unavailable, "the VM backend has no VBlank seam"}, std::nullopt};
  }
  return Result<std::unique_ptr<MacVBlankController>>{
      Status{}, std::unique_ptr<MacVBlankController>(
                   new MacVBlankController(vblank, raw_catalog, observe, control_plane))};
}

bool MacVBlankController::available() const { return service_.available(); }

std::uint64_t MacVBlankController::sequence() const { return service_.sequence(); }

bool MacVBlankController::is_vblank_topic(const std::string& topic) {
  return topic == "control.wait_vblank";
}

void MacVBlankController::deliver(const std::string& command,
                                  const std::string& request_id,
                                  std::uint64_t sequence,
                                  const std::string& payload) {
  if (control_plane_ == nullptr) return;
  MacControlEnvelope reply;
  reply.command = command;
  reply.request_id = request_id;
  reply.sequence = sequence;
  reply.is_reply = true;
  reply.payload = payload;
  reply.status_code = payload.find("\"status\":\"ok\"") != std::string::npos
                          ? Status::Ok
                          : Status::Unavailable;
  if (reply.status_code != Status::Ok) {
    reply.status_detail = "the VBlank acquisition did not complete";
  }
  control_plane_->deliver_deferred_reply(std::move(reply));
}

MacControlMessage MacVBlankController::dispatch_message(const MacControlMessage& message,
                                                         std::uint64_t frame_index) {
  (void)frame_index;
  MacControlMessage reply;
  reply.topic = message.topic + ".reply";
  reply.request_id = message.request_id;
  reply.sequence = message.sequence;

  if (!available()) {
    reply.payload =
        "{\"status\":\"unavailable\",\"detail\":\"the VM backend cannot observe "
        "VBlank edges\"}";
    return reply;
  }

  // The payload of the wait command: count=.. timeout_ms=..
  std::map<std::string, std::string> params;
  {
    std::istringstream stream(message.payload);
    std::string token;
    while (stream >> token) {
      const std::size_t eq = token.find('=');
      if (eq == std::string::npos) continue;
      params[token.substr(0, eq)] = token.substr(eq + 1);
    }
  }
  WaitRequest request;
  request.request_id = message.request_id;
  request.sequence = message.sequence;
  request.count = 1u;
  request.timeout_ms = kMacVBlankDefaultTimeoutMs;
  if (params.count("count") != 0u) {
    const std::uint64_t count = std::strtoull(params["count"].c_str(), nullptr, 10);
    if (count > 0u) request.count = count;
  }
  if (params.count("timeout_ms") != 0u) {
    const std::uint64_t timeout = std::strtoull(params["timeout_ms"].c_str(), nullptr, 10);
    if (timeout > 0u) {
      request.timeout_ms = static_cast<std::uint32_t>(
          timeout > kMacVBlankMaxTimeoutMs ? kMacVBlankMaxTimeoutMs : timeout);
    }
  }

  const std::uint64_t started_ms = now_ms();
  const std::uint64_t armed_sequence = service_.sequence();
  MacVBlankService::Pending pending;
  pending.timeout_ms = request.timeout_ms;
  pending.remaining_edges = request.count;
  pending.on_edge = [this, request, started_ms, armed_sequence](const MacVBlankEdge& edge) {
    std::ostringstream payload;
    payload << "{\"status\":\"ok\""
            << ",\"command\":\"control.wait_vblank\""
            << ",\"vblank_sequence_at_arm\":" << armed_sequence
            << ",\"vblank_sequence\":" << edge.sequence
            << ",\"vblank_clock\":" << edge.clock
            << ",\"vblank_frame_index\":" << edge.frame_index
            << ",\"count\":" << request.count
            << ",\"waited_ms\":" << (now_ms() - started_ms)
            << ",\"acquisition_kind\":\"frame_sampled\""
            << ",\"captured_at\":\"vblank\"}";
    this->deliver("control.wait_vblank", request.request_id, request.sequence,
                  payload.str());
  };
  pending.on_timeout = [this, request, started_ms]() {
    std::ostringstream payload;
    payload << "{\"status\":\"timeout\""
            << ",\"command\":\"control.wait_vblank\""
            << ",\"detail\":\"no VBlank edge within the timeout\""
            << ",\"timeout_ms\":" << request.timeout_ms
            << ",\"waited_ms\":" << (now_ms() - started_ms)
            << ",\"vblank_sequence\":" << this->sequence()
            << "}";
    this->deliver("control.wait_vblank", request.request_id, request.sequence,
                  payload.str());
  };

  if (!service_.arm(std::move(pending))) {
    reply.payload =
        "{\"status\":\"unavailable\",\"detail\":\"the VBlank edge could not be "
        "armed\"}";
    return reply;
  }
  // The reply of the wait is deferred: it is delivered when the awaited edge
  // arrives, or when the wait times out.
  reply.deferred = true;
  reply.payload.clear();
  return reply;
}

bool MacVBlankController::arm_catalog_read(const CatalogReadRequest& request) {
  if (!available() || raw_catalog_ == nullptr) return false;

  std::uint64_t length = request.length;
  if (length == 0u) {
    std::vector<MacRawCatalogMetadata> entries;
    if (raw_catalog_->raw_catalog_metadata(request.generation, &entries).ok()) {
      for (const auto& entry : entries) {
        if (entry.slot_id == request.slot_id && request.offset < entry.size_bytes) {
          length = entry.size_bytes - request.offset;
        }
      }
    }
  }
  const std::uint64_t offset = request.offset;
  const std::uint64_t started_ms = now_ms();
  const std::uint64_t armed_sequence = service_.sequence();
  const MacAcquisitionKind kind = mac_acquisition_kind_for_slot(request.slot_id);

  MacVBlankService::Pending pending;
  pending.timeout_ms = request.timeout_ms;
  pending.remaining_edges = 1u;
  pending.on_edge = [this, request, length, offset, kind, started_ms, armed_sequence](
                        const MacVBlankEdge& edge) {
    ByteBuffer buffer;
    const MacRawCatalogTransfer result = raw_catalog_->raw_catalog_copy_out(
        request.generation, request.slot_id, offset, length, &buffer);
    std::ostringstream payload;
    payload << "{\"status\":" << json_string(raw_status_name(result.status))
            << ",\"catalog_generation\":"
            << json_string(std::to_string(result.catalog_generation))
            << ",\"slot_id\":" << json_string(request.slot_id)
            << ",\"offset\":" << offset
            << ",\"requested_bytes\":" << length
            << ",\"accepted_bytes\":" << result.bytes_transferred
            << ",\"data_base64\":"
            << json_string(base64_encode(Bytes{buffer.data(), buffer.size()}))
            << ",\"captured_at\":\"vblank\""
            << ",\"acquisition_kind\":" << json_string(to_string(kind))
            << ",\"vblank_sequence_at_arm\":" << armed_sequence
            << ",\"vblank_sequence\":" << edge.sequence
            << ",\"vblank_clock\":" << edge.clock
            << ",\"vblank_frame_index\":" << edge.frame_index
            << ",\"waited_ms\":" << (now_ms() - started_ms) << "}";
    this->deliver("machine-catalog.read", request.request_id, request.sequence,
                  payload.str());
  };
  pending.on_timeout = [this, request, started_ms]() {
    std::ostringstream payload;
    payload << "{\"status\":\"timeout\""
            << ",\"command\":\"machine-catalog.read\""
            << ",\"detail\":\"no VBlank edge within the timeout\""
            << ",\"slot_id\":" << json_string(request.slot_id)
            << ",\"timeout_ms\":" << request.timeout_ms
            << ",\"waited_ms\":" << (now_ms() - started_ms)
            << ",\"vblank_sequence\":" << this->sequence() << "}";
    this->deliver("machine-catalog.read", request.request_id, request.sequence,
                  payload.str());
  };
  return service_.arm(std::move(pending));
}

bool MacVBlankController::arm_screenshot(const ScreenshotRequest& request) {
  if (!available() || observe_ == nullptr) return false;
  const std::string command = request.command.empty()
      ? (request.screenshot.force_presented_frame ? "observe.shell.screenshot" : "observe.screenshot")
      : request.command;
  const std::uint64_t started_ms = now_ms();
  const std::uint64_t armed_sequence = service_.sequence();
  MacVBlankService::Pending pending;
  pending.timeout_ms = request.timeout_ms;
  pending.remaining_edges = 1u;
  pending.on_edge = [this, request, command, armed_sequence](const MacVBlankEdge& edge) {
    // The picture of the core is recomposed at the edge, so the screenshot
    // is the picture of the frame of the edge.
    if (vblank_ != nullptr) vblank_->refresh_frame_snapshot();
    const MacScreenshotReply reply = observe_->capture_screenshot(request.screenshot,
                                                                  edge.frame_index);
    std::string payload = with_vblank_fields(reply.json_payload, edge, "vblank",
                                              "frame_sampled", armed_sequence);
    this->deliver(command, request.request_id, request.sequence, payload);
  };
  pending.on_timeout = [this, request, command, started_ms]() {
    std::ostringstream payload;
    payload << "{\"status\":\"timeout\""
            << ",\"command\":" << json_string(command)
            << ",\"detail\":\"no VBlank edge within the timeout\""
            << ",\"timeout_ms\":" << request.timeout_ms
            << ",\"waited_ms\":" << (now_ms() - started_ms)
            << ",\"vblank_sequence\":" << this->sequence() << "}";
    this->deliver(command, request.request_id, request.sequence,
                  payload.str());
  };
  return service_.arm(std::move(pending));
}

void MacVBlankController::on_frame_begin(const MacStepFrame& frame,
                                         MacMessageQueue* inbox) {
  service_.on_frame_begin(frame, inbox);
}

void MacVBlankController::on_frame_end(const MacStepFrame& frame,
                                       MacMessageQueue* outbox) {
  service_.on_frame_end(frame, outbox);
}

}  // namespace neo::mac
