#include "../../include/neo/media.hpp"

#include <algorithm>

namespace neo::media {

std::uint32_t MediaMachineProfile::slot_count(MediaKind kind) const {
  for (const auto& entry : slots)
    if (entry.kind == kind) return entry.count;
  return 0;
}

std::vector<std::string> MediaMachineProfile::extensions_for(
    MediaKind kind, const MediaTypeDescriptor& descriptor) const {
  for (const auto& entry : extension_overrides)
    if (entry.kind == kind) return entry.extensions;
  return descriptor.extensions;
}

MediaManager::MediaManager(std::shared_ptr<const MediaCatalog> catalog,
                           MediaMachineProfile profile)
    : catalog_(std::move(catalog)), profile_(std::move(profile)) {}

Status MediaManager::check_slot(MediaKind kind, std::uint32_t slot) const {
  if (!catalog_ || !catalog_->has_kind(kind))
    return {Status::InvalidArgument, "the media kind is not in the catalog"};
  if (slot >= profile_.slot_count(kind))
    return {Status::InvalidArgument, "the machine has no such media slot"};
  return Status{};
}

Status MediaManager::open(MediaKind kind, std::uint32_t slot, const std::string& path,
                          IMediaPort& port, std::uint32_t bank) {
  const auto slot_status = check_slot(kind, slot);
  if (!slot_status.ok()) return slot_status;
  if (path.empty())
    return {Status::InvalidArgument, "the media path is empty"};

  const auto& descriptor = catalog_->descriptor(kind);
  const auto accepted = profile_.extensions_for(kind, descriptor);
  bool accepted_by_kind = false;
  for (const auto& candidate : accepted)
    if (candidate == media_extension_of(path)) accepted_by_kind = true;
  if (!accepted_by_kind)
    return {Status::UnsupportedFormat,
            "the file set of the media kind does not accept the path"};

  // The VM side is asked last: a refused medium must not leave the slot in
  // a state that says the medium is mounted.
  const auto inserted = port.insert(kind, slot, path, bank);
  if (!inserted.ok()) return inserted;

  MediaSlotState state;
  state.kind = kind;
  state.slot = slot;
  state.occupied = true;
  state.path = path;
  state.label = media_file_name_of(path);
  state.bank = bank;
  slots_[SlotKey{kind, slot}] = state;
  remember(kind, slot, path);
  return Status{};
}

Status MediaManager::close(MediaKind kind, std::uint32_t slot, IMediaPort& port) {
  const auto slot_status = check_slot(kind, slot);
  if (!slot_status.ok()) return slot_status;
  const auto found = slots_.find(SlotKey{kind, slot});
  if (found == slots_.end() || !found->second.occupied)
    return {Status::InvalidArgument, "the media slot holds no medium"};

  const auto ejected = port.eject(kind, slot);
  if (!ejected.ok()) return ejected;

  MediaSlotState state;
  state.kind = kind;
  state.slot = slot;
  slots_[SlotKey{kind, slot}] = state;
  return Status{};
}

Result<MediaSlotState> MediaManager::state(MediaKind kind, std::uint32_t slot) const {
  const auto slot_status = check_slot(kind, slot);
  if (!slot_status.ok()) return {slot_status, std::nullopt};
  const auto found = slots_.find(SlotKey{kind, slot});
  MediaSlotState empty;
  empty.kind = kind;
  empty.slot = slot;
  if (found == slots_.end()) return {Status{}, empty};
  return {Status{}, found->second};
}

std::optional<std::uint32_t> MediaManager::first_free_slot(MediaKind kind) const {
  const auto count = profile_.slot_count(kind);
  for (std::uint32_t slot = 0; slot < count; ++slot) {
    const auto found = slots_.find(SlotKey{kind, slot});
    if (found == slots_.end() || !found->second.occupied) return slot;
  }
  return std::nullopt;
}

void MediaManager::remember(MediaKind kind, std::uint32_t slot, const std::string& path) {
  auto& slot_history = recent_[SlotKey{kind, slot}];
  slot_history.erase(std::remove(slot_history.begin(), slot_history.end(), path),
                     slot_history.end());
  slot_history.insert(slot_history.begin(), path);
  if (slot_history.size() > kMaxRecentItems) slot_history.resize(kMaxRecentItems);

  auto& kind_history = recent_kind_[kind];
  kind_history.erase(std::remove(kind_history.begin(), kind_history.end(), path),
                     kind_history.end());
  kind_history.insert(kind_history.begin(), path);
  if (kind_history.size() > kMaxRecentItems) kind_history.resize(kMaxRecentItems);
}

std::vector<std::string> MediaManager::recent_items(MediaKind kind, std::uint32_t slot) const {
  const auto found = recent_.find(SlotKey{kind, slot});
  if (found == recent_.end()) return {};
  return found->second;
}

std::vector<std::string> MediaManager::recent_items(MediaKind kind) const {
  const auto found = recent_kind_.find(kind);
  if (found == recent_kind_.end()) return {};
  return found->second;
}

std::vector<MediaManager::DropOutcome> MediaManager::accept_drop(
    const std::vector<std::string>& paths, IMediaPort& port) {
  std::vector<DropOutcome> outcomes;
  outcomes.reserve(paths.size());
  for (const auto& path : paths) {
    DropOutcome outcome;
    outcome.path = path;
    // The kinds of the path that the machine really has a slot for.
    std::vector<MediaKind> candidates;
    for (const auto kind : catalog_->kinds_for_path(path))
      if (profile_.slot_count(kind) > 0) candidates.push_back(kind);
    if (candidates.empty()) {
      outcome.status = {Status::UnsupportedFormat,
                        "no media kind of this machine accepts the path"};
      outcomes.push_back(outcome);
      continue;
    }
    const auto kind = candidates.front();
    const auto slot = first_free_slot(kind);
    if (!slot) {
      outcome.kind = kind;
      outcome.status = {Status::Backpressure, "no free slot of this media kind"};
      outcomes.push_back(outcome);
      continue;
    }
    const auto opened = open(kind, *slot, path, port);
    outcome.kind = kind;
    outcome.slot = slot;
    outcome.status = opened;
    outcomes.push_back(outcome);
  }
  return outcomes;
}

} // namespace neo::media
