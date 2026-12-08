#include "neo/input.hpp"

namespace neo {
InputRouter::InputRouter(std::shared_ptr<const ImmutableKeyProfile> profile,
                         std::shared_ptr<const IKeyMapper> mapper,
                         LegacyKeyBridge& bridge, ITextInputConsumer& text,
                         IGuiInputConsumer& gui)
    : p_(std::move(profile)), mapper_(std::move(mapper)), b_(bridge), t_(text), g_(gui) {}

Status InputRouter::require_input_owner() { std::lock_guard<std::mutex> lock(owner_mutex_); const auto me=std::this_thread::get_id(); if(!input_owner_){input_owner_=me;return{};} if(*input_owner_==me)return{}; return {Status::InvalidArgument,"wrong router input owner"}; }
Status InputRouter::bind_input_owner() { return require_input_owner(); }

Status InputRouter::host(const HostKeyEvent& event) {
  const auto owner=require_input_owner(); if(!owner.ok())return owner;
  if (!p_ || !mapper_) return {Status::InvalidArgument, "router has no profile or mapper"};
  auto mapped = mapper_->map(event);
  if (!mapped.status.ok()) {
    if (event.phase != KeyPhase::Down) {
      const auto held=host_.find(event.source_id);
      if(held!=host_.end()) { g_.key({held->second.key,event.phase,event.repeat,held->second.modifiers,++sequence_,held->second.generation}); host_.erase(held); }
      b_.submit(*p_, event, false);
    }
    return mapped.status;
  }
  auto key_event = *mapped.value;
  if(event.phase!=KeyPhase::Down) { const auto held=host_.find(event.source_id); if(held!=host_.end()){key_event.key=held->second.key;key_event.mapping_generation=held->second.generation;key_event.modifiers=held->second.modifiers;} }
  key_event.sequence = ++sequence_;
  const auto outcome = g_.key(key_event);
  if (!outcome.consumed && !outcome.actions.empty()) return {Status::InvalidArgument,"unconsumed GUI outcome cannot include actions"};
  if(event.phase==KeyPhase::Down) host_.emplace(event.source_id,HostPress{key_event.key,key_event.mapping_generation,key_event.modifiers});
  const auto bridge_status = b_.submit(*p_, event,
                                       event.phase == KeyPhase::Down && outcome.consumed);
  if(event.phase!=KeyPhase::Down) host_.erase(event.source_id);
  if (!bridge_status.ok()) return bridge_status;
  for (const auto& action : outcome.actions) {
    const auto action_status = gui(action);
    if (!action_status.ok()) return action_status;
  }
  return {};
}

Status InputRouter::gui(const VirtualKeyAction& action) {
  const auto owner=require_input_owner(); if(!owner.ok())return owner;
  if (!p_) return {Status::InvalidArgument, "router has no profile"};
  ++sequence_;
  HostKey host;
  if (action.phase == KeyPhase::Down) {
    if (!action.binding_generation) return {Status::StaleGeneration, "zero binding generation"};
    if (gui_.find(action.source_id) != gui_.end())
      return {Status::InvalidArgument, "duplicate GUI source down"};
    const auto candidates = p_->host_candidates(action.key);
    if (candidates.empty()) return {Status::Unsupported, "unknown virtual key"};
    std::optional<Mapping> selected;
    for (const auto& candidate : candidates) {
      const auto mapped = p_->map(candidate);
      if (!mapped) return {Status::Unsupported, "ambiguous or invalid GUI binding"};
      const auto effective=mapper_->effective_generation(mapped->generation);
      if (effective != action.binding_generation)
        return {Status::StaleGeneration, "GUI binding generation differs from profile"};
      if (selected && selected->legacy_vk != mapped->legacy_vk)
        return {Status::Unsupported, "virtual key maps to multiple legacy keys"};
      selected = mapped; selected->generation=effective;
      host = candidate;
    }
    gui_.emplace(action.source_id, GuiPress{host, selected->generation, sequence_});
  } else {
    const auto found = gui_.find(action.source_id);
    if (found == gui_.end()) return {Status::Unsupported, "late GUI up/cancel"};
    host = found->second.host;
    gui_.erase(found);
  }
  return b_.submit(*p_, {host, action.phase, action.repeat, 0, action.source_id}, false);
}

Status InputRouter::text(const TextInputEvent& event) { const auto owner=require_input_owner(); if(!owner.ok())return owner; g_.text(event); t_.consume(event); return{}; }
void InputRouter::cancel_snapshots(){for(const auto& item:host_)g_.key({item.second.key,KeyPhase::Cancel,false,item.second.modifiers,++sequence_,item.second.generation});host_.clear();gui_.clear();}
Status InputRouter::focus(const FocusEvent& event) { const auto owner=require_input_owner(); if(!owner.ok())return owner; g_.focus(event); if (!event.focused) { cancel_snapshots(); return b_.focus_lost(); } return{}; }
Status InputRouter::pause() { const auto owner=require_input_owner(); if(!owner.ok())return owner; cancel_snapshots(); return b_.pause(); }
Status InputRouter::ime_cancel() { const auto owner=require_input_owner(); if(!owner.ok())return owner; cancel_snapshots(); return b_.ime_reset(); }
} // namespace neo
