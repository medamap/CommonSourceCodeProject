#pragma once
// Host-side seam; deliberately independent of frozen core headers.
#include "types.hpp"
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <tuple>
#include <vector>
namespace neo {
struct VirtualKey { std::string name; bool operator<(const VirtualKey& x) const { return name < x.name; } };
enum class KeyPhase { Down, Up, Cancel }; enum class KeyLocation { Standard, Left, Right, Numpad };
struct HostKey { std::string platform; std::uint32_t code=0,scan=0; KeyLocation location=KeyLocation::Standard; bool operator<(const HostKey& x)const{return std::tie(platform,code,scan,location)<std::tie(x.platform,x.code,x.scan,x.location);} };
// Stable physical press identity: device + control + press generation, not device alone.
struct HostKeyEvent { HostKey key; KeyPhase phase; bool repeat=false; std::uint32_t modifiers=0; std::uint64_t source_id=0; };
struct KeyEvent { VirtualKey key; KeyPhase phase; bool repeat; std::uint32_t modifiers; std::uint64_t sequence; Generation mapping_generation; };
struct VirtualKeyAction { VirtualKey key; KeyPhase phase; bool repeat; std::uint64_t source_id; Generation binding_generation; std::uint64_t sequence=0; };
struct TextInputEvent { enum class Phase { CompositionUpdate, Commit, Cancel } phase; std::string utf8; }; struct FocusEvent { bool focused; };
struct Mapping { HostKey host; VirtualKey virtual_key; int legacy_vk=-1; Generation generation=0; };
class IKeyMapper { public: virtual ~IKeyMapper()=default; virtual Result<KeyEvent> map(const HostKeyEvent&)const=0; virtual Result<std::vector<HostKey>> host_candidates(const VirtualKey&)const=0; virtual Generation effective_generation(Generation row_generation)const{return row_generation;} };
class ImmutableKeyProfile { public: explicit ImmutableKeyProfile(std::vector<Mapping>); std::optional<Mapping> map(const HostKey&)const; std::vector<HostKey> host_candidates(const VirtualKey&)const; const std::vector<std::string>& diagnostics()const{return diagnostics_;} private: std::vector<Mapping> rows_;std::vector<std::string> diagnostics_;};
class ProfileKeyMapper final : public IKeyMapper { public: explicit ProfileKeyMapper(std::shared_ptr<const ImmutableKeyProfile>, Generation); Result<KeyEvent> map(const HostKeyEvent&)const override; Result<std::vector<HostKey>> host_candidates(const VirtualKey&)const override; Generation effective_generation(Generation row)const override{return row?row:generation_;} private: std::shared_ptr<const ImmutableKeyProfile> profile_; Generation generation_; };
struct QueuedKey { int legacy_vk;KeyPhase phase;bool repeat;std::uint64_t sequence;};
// Adapter matches observed VM-side ABI only; EMU/OSD adaptation remains platform-specific.
class LegacySink { public: virtual ~LegacySink()=default; virtual void key_down(int,bool)=0;virtual void key_up(int)=0;};
// submit is input-owner callable; drain is sole LegacySink caller on emulation owner.
class LegacyKeyBridge { public: explicit LegacyKeyBridge(std::size_t); Status bind_input_owner();Status bind_drain_owner();Status submit(const ImmutableKeyProfile&,const HostKeyEvent&,bool gui_consumed); Status cancel_source(std::uint64_t,const char*);Status focus_lost();Status pause();Status ime_reset();Status drain(LegacySink&);std::vector<std::string> diagnostics()const;std::size_t queued()const;
 private: struct Press{int vk;Generation generation;};Status require_input_owner_locked();Status require_drain_owner_locked();void release_locked(std::uint64_t,const char*);bool enqueue_locked(int,KeyPhase,bool);void request_reset_locked(const char*);std::size_t capacity_;std::uint64_t sequence_=0;std::deque<QueuedKey> queue_;std::map<std::uint64_t,Press> held_;std::map<int,unsigned> aggregate_;std::set<int> delivered_;bool reset_requested_=false;std::optional<std::thread::id> input_owner_,drain_owner_;mutable std::mutex mutex_;std::vector<std::string> diagnostics_;};
class ITextInputConsumer { public: virtual ~ITextInputConsumer()=default; virtual void consume(const TextInputEvent&)=0;};
struct GuiKeyOutcome { bool consumed=false; std::vector<VirtualKeyAction> actions; };
class IGuiInputConsumer { public: virtual ~IGuiInputConsumer()=default; virtual GuiKeyOutcome key(const KeyEvent&)=0; virtual void text(const TextInputEvent&)=0; virtual void focus(const FocusEvent&)=0; };
class InputRouter { public: InputRouter(std::shared_ptr<const ImmutableKeyProfile>,std::shared_ptr<const IKeyMapper>,LegacyKeyBridge&,ITextInputConsumer&,IGuiInputConsumer&); Status bind_input_owner();Status host(const HostKeyEvent&);Status gui(const VirtualKeyAction&);Status text(const TextInputEvent&);Status focus(const FocusEvent&);Status pause();Status ime_cancel();std::uint64_t last_sequence()const{return sequence_;}private:struct GuiPress{HostKey host;Generation generation;std::uint64_t sequence;};struct HostPress{VirtualKey key;Generation generation;std::uint32_t modifiers;};Status require_input_owner();void cancel_snapshots();std::shared_ptr<const ImmutableKeyProfile> p_;std::shared_ptr<const IKeyMapper> mapper_;LegacyKeyBridge& b_;ITextInputConsumer&t_;IGuiInputConsumer& g_;std::uint64_t sequence_=0;std::map<std::uint64_t,GuiPress> gui_;std::map<std::uint64_t,HostPress> host_;std::optional<std::thread::id> input_owner_;std::mutex owner_mutex_;};
} // namespace neo
