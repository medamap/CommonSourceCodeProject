/*
	Skelton for retropc emulator

	Author : K.Ohta
	Date   : 2018.10.10-

	[ virtual machine template ]
*/

#ifndef _VM_TEMPLATE_H_
#define _VM_TEMPLATE_H_

#include "../common.h"
#include <vector>

class EMU;
class EVENT;
class DEVICE;

enum raw_transfer_status_t {
	RAW_TRANSFER_OK = 0,
	RAW_TRANSFER_INVALID_REQUEST,
	RAW_TRANSFER_STALE_GENERATION,
	RAW_TRANSFER_NOT_FOUND,
	RAW_TRANSFER_NOT_WRITABLE,
	RAW_TRANSFER_OUT_OF_RANGE,
	RAW_TRANSFER_INVALID_ENCODING,
	RAW_TRANSFER_INVALID_VALUE,
	RAW_TRANSFER_CONFLICT,
	RAW_TRANSFER_INTERNAL_ERROR,
	// TEM-0224 direct access mode. These two statuses are reported only by the
	// opt-in direct path; the copy path never returns them.
	RAW_TRANSFER_DIRECT_DISABLED,
	RAW_TRANSFER_DIRECT_UNAVAILABLE
};

enum raw_region_atomicity_t {
	RAW_ATOMICITY_READ_ONLY = 0,
	RAW_ATOMICITY_RANGE,
	RAW_ATOMICITY_WHOLE_REQUEST
};

enum raw_region_write_semantics_t {
	RAW_WRITE_NONE = 0,
	RAW_WRITE_STORAGE,
	RAW_WRITE_DEVICE_REGISTER
};

enum raw_region_byte_order_t {
	RAW_BYTE_ORDER_NOT_APPLICABLE = 0,
	RAW_BYTE_ORDER_LITTLE_ENDIAN
};

enum raw_region_end_behavior_t {
	RAW_END_ERROR = 0
};

struct raw_field_descriptor_t {
	char name[32];
	uint16_t offset;
	uint8_t width;
	uint8_t writable;
	uint64_t legal_mask;
};

#define RAW_REGION_MAX_FIELDS 64

// Public metadata is a copied value. It deliberately contains no DEVICE,
// storage, callback, or host-object pointer.
struct raw_region_metadata_t {
	uint32_t schema_version;
	uint32_t slot_index;
	char slot_id[128];
	char machine_name[64];
	char config_name[32];
	char device_name[64];
	char region_name[64];
	char display_name[96];
	char region_kind[32];
	char memory_type[32];
	char canonical_form[48];
	char present_condition[96];
	uint64_t size_bytes;
	uint32_t element_size_bytes;
	uint32_t element_count;
	uint16_t alignment_bytes;
	uint8_t byte_order;
	uint8_t read_end_behavior;
	uint8_t write_end_behavior;
	uint8_t readable;
	uint8_t writable;
	uint8_t atomicity;
	uint8_t write_semantics;
	// TEM-0224: non-zero when the registration also published an in-process
	// direct view of the backing store. This is an unsupported / no guarantee
	// capability and it is never enabled unless the caller opts in.
	uint8_t direct_accessible;
	uint8_t field_count;
	raw_field_descriptor_t fields[RAW_REGION_MAX_FIELDS];
};

struct raw_write_options_t {
	// NULL means unconditional. Otherwise points to exactly 32 SHA-256 bytes.
	const uint8_t* expected_sha256;
	raw_write_options_t() : expected_sha256(NULL) {}
};

struct raw_transfer_result_t {
	raw_transfer_status_t status;
	uint64_t bytes_transferred;
	uint64_t changed_units;
	uint64_t catalog_generation;
	raw_transfer_result_t(raw_transfer_status_t value = RAW_TRANSFER_OK) :
		status(value), bytes_transferred(0), changed_units(0), catalog_generation(0) {}
};

typedef raw_transfer_status_t (*raw_read_callback_t)(void*, uint32_t, uint64_t, uint8_t*, size_t);
typedef raw_transfer_status_t (*raw_validate_write_callback_t)(void*, uint32_t, uint64_t, const uint8_t*, size_t);
typedef raw_transfer_status_t (*raw_write_callback_t)(void*, uint32_t, uint64_t, const uint8_t*, size_t, uint64_t*);

// TEM-0224 direct access handle.
//
// The handle is a plain host-process view of a registered slot's backing
// store. It is UNSUPPORTED / NO GUARANTEE:
//
//   - the pointer can become stale when the catalog generation is replaced;
//   - thread safety is entirely the caller's responsibility;
//   - the internal layout may change without notice.
//
// Minimum safety fence: the handle records the catalog generation observed at
// acquisition time. When the generation changes the handle is invalid and any
// access through it fails with RAW_TRANSFER_STALE_GENERATION.
struct raw_direct_handle_t {
	uint8_t* data;
	uint64_t size_bytes;
	uint64_t generation;
	uint32_t slot_index;
	uint8_t writable;
	uint8_t valid;
	char slot_id[128];
	raw_direct_handle_t() : data(NULL), size_bytes(0), generation(0), slot_index(0),
		writable(0), valid(0) { slot_id[0] = '\0'; }
};

class DLL_PREFIX VM_TEMPLATE {
protected:
	EMU* emu;
	struct raw_region_entry_t {
		raw_region_metadata_t metadata;
		void* owner;
		uint32_t cookie;
		raw_read_callback_t read;
		raw_validate_write_callback_t validate_write;
		raw_write_callback_t write;
		// TEM-0224: optional in-process direct view of the backing store.
		// NULL for every slot that does not publish a fixed span.
		uint8_t* direct_base;
	};
	std::vector<raw_region_entry_t> raw_catalog;
	std::vector<raw_region_entry_t> raw_catalog_staging;
	uint64_t raw_catalog_generation;
	uint64_t raw_catalog_candidate_generation;
	bool raw_catalog_building;
	bool raw_catalog_build_failed;
	// TEM-0224: the direct access mode is disabled by default. It becomes
	// reachable only after an explicit opt-in (mailbox command or explicit
	// flag). The copy path never consults this flag.
	bool raw_direct_access_enabled;
	char raw_catalog_machine_name[64];
	char raw_catalog_config_name[32];

	virtual void lock_raw_catalog() {}
	virtual void unlock_raw_catalog() {}

	static void raw_copy_string(char* dst, size_t dst_size, const char* src)
	{
		if(dst_size == 0) return;
		if(src == NULL) src = "";
		snprintf(dst, dst_size, "%s", src);
	}

	static uint32_t raw_sha_rotr(uint32_t value, uint32_t bits)
	{
		return (value >> bits) | (value << (32 - bits));
	}

	static void raw_sha256(const uint8_t* data, size_t size, uint8_t digest[32])
	{
		static const uint32_t k[64] = {
			0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
			0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
			0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
			0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
			0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
			0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
			0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
			0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
		};
		uint32_t h[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
		uint64_t bit_size = (uint64_t)size * 8;
		size_t padded = ((size + 9 + 63) / 64) * 64;
		std::vector<uint8_t> message(padded, 0);
		if(size != 0) memcpy(&message[0], data, size);
		message[size] = 0x80;
		for(int i = 0; i < 8; i++) message[padded - 1 - i] = (uint8_t)(bit_size >> (i * 8));
		for(size_t block = 0; block < padded; block += 64) {
			uint32_t w[64];
			for(int i = 0; i < 16; i++) {
				size_t p = block + i * 4;
				w[i] = ((uint32_t)message[p] << 24) | ((uint32_t)message[p+1] << 16) |
				       ((uint32_t)message[p+2] << 8) | message[p+3];
			}
			for(int i = 16; i < 64; i++) {
				uint32_t s0 = raw_sha_rotr(w[i-15],7) ^ raw_sha_rotr(w[i-15],18) ^ (w[i-15] >> 3);
				uint32_t s1 = raw_sha_rotr(w[i-2],17) ^ raw_sha_rotr(w[i-2],19) ^ (w[i-2] >> 10);
				w[i] = w[i-16] + s0 + w[i-7] + s1;
			}
			uint32_t a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],hh=h[7];
			for(int i = 0; i < 64; i++) {
				uint32_t s1 = raw_sha_rotr(e,6) ^ raw_sha_rotr(e,11) ^ raw_sha_rotr(e,25);
				uint32_t ch = (e & f) ^ ((~e) & g);
				uint32_t t1 = hh + s1 + ch + k[i] + w[i];
				uint32_t s0 = raw_sha_rotr(a,2) ^ raw_sha_rotr(a,13) ^ raw_sha_rotr(a,22);
				uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
				uint32_t t2 = s0 + maj;
				hh=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
			}
			h[0]+=a; h[1]+=b; h[2]+=c; h[3]+=d; h[4]+=e; h[5]+=f; h[6]+=g; h[7]+=hh;
		}
		for(int i = 0; i < 8; i++) {
			digest[i*4] = (uint8_t)(h[i] >> 24); digest[i*4+1] = (uint8_t)(h[i] >> 16);
			digest[i*4+2] = (uint8_t)(h[i] >> 8); digest[i*4+3] = (uint8_t)h[i];
		}
	}
#if defined(__GIT_REPO_VERSION)
	_TCHAR _git_revision[256];
#endif
	
public:
	VM_TEMPLATE(EMU* parent_emu) : emu(parent_emu), raw_catalog_generation(0),
		raw_catalog_candidate_generation(0), raw_catalog_building(false), raw_catalog_build_failed(false),
		raw_direct_access_enabled(false)
	{
		emu = parent_emu;
		raw_catalog_machine_name[0] = raw_catalog_config_name[0] = '\0';
#if defined(__GIT_REPO_VERSION)
		memset(_git_revision, 0x00, sizeof(_git_revision));
#endif
	}
	virtual ~VM_TEMPLATE() {}

	void begin_raw_catalog_generation(const char* machine_name, const char* config_name)
	{
		raw_catalog_staging.clear();
		raw_catalog_building = true;
		raw_catalog_build_failed = false;
		raw_catalog_candidate_generation = raw_catalog_generation + 1;
		raw_copy_string(raw_catalog_machine_name, sizeof(raw_catalog_machine_name), machine_name);
		raw_copy_string(raw_catalog_config_name, sizeof(raw_catalog_config_name), config_name);
	}

	bool register_raw_region(const raw_region_metadata_t& source, void* owner, uint32_t cookie,
		raw_read_callback_t read, raw_validate_write_callback_t validate_write, raw_write_callback_t write,
		uint8_t* direct_base = NULL)
	{
		if(!raw_catalog_building) return false;
		raw_region_entry_t entry;
		memset(&entry.metadata, 0, sizeof(entry.metadata));
		entry.metadata = source;
		entry.metadata.schema_version = 1;
		entry.metadata.slot_index = (uint32_t)raw_catalog_staging.size();
		raw_copy_string(entry.metadata.machine_name, sizeof(entry.metadata.machine_name), raw_catalog_machine_name);
		raw_copy_string(entry.metadata.config_name, sizeof(entry.metadata.config_name), raw_catalog_config_name);
		char full_id[sizeof(entry.metadata.slot_id)];
		snprintf(full_id, sizeof(full_id), "%s.%s", raw_catalog_config_name, source.slot_id);
		raw_copy_string(entry.metadata.slot_id, sizeof(entry.metadata.slot_id), full_id);
		entry.owner = owner;
		entry.cookie = cookie;
		entry.read = read;
		entry.validate_write = validate_write;
		entry.write = write;
		entry.direct_base = direct_base;
		entry.metadata.direct_accessible = (direct_base != NULL) ? 1 : 0;
		if(source.slot_id[0] == '\0' || source.size_bytes == 0 || read == NULL ||
		   (source.writable && (validate_write == NULL || write == NULL)) ||
		   (!source.writable && (validate_write != NULL || write != NULL)) ||
		   source.field_count > RAW_REGION_MAX_FIELDS) {
			raw_catalog_build_failed = true;
			return false;
		}
		for(size_t i = 0; i < raw_catalog_staging.size(); i++) {
			if(strcmp(raw_catalog_staging[i].metadata.slot_id, entry.metadata.slot_id) == 0) {
				raw_catalog_build_failed = true;
				return false;
			}
		}
		raw_catalog_staging.push_back(entry);
		return true;
	}

	bool finalize_raw_catalog_generation()
	{
		if(!raw_catalog_building || raw_catalog_build_failed) {
			raw_catalog_staging.clear();
			raw_catalog_building = false;
			return false;
		}
		raw_catalog.swap(raw_catalog_staging);
		raw_catalog_staging.clear();
		raw_catalog_generation = raw_catalog_candidate_generation;
		raw_catalog_building = false;
		return true;
	}

	uint64_t get_raw_catalog_generation() const { return raw_catalog_generation; }

	raw_transfer_status_t get_raw_slot_count(uint64_t generation, uint32_t* count) const
	{
		if(count == NULL) return RAW_TRANSFER_INVALID_REQUEST;
		if(generation != raw_catalog_generation) return RAW_TRANSFER_STALE_GENERATION;
		*count = (uint32_t)raw_catalog.size();
		return RAW_TRANSFER_OK;
	}

	raw_transfer_status_t get_raw_header(uint64_t generation, uint32_t slot_index, raw_region_metadata_t* out) const
	{
		if(out == NULL) return RAW_TRANSFER_INVALID_REQUEST;
		if(generation != raw_catalog_generation) return RAW_TRANSFER_STALE_GENERATION;
		if(slot_index >= raw_catalog.size()) return RAW_TRANSFER_NOT_FOUND;
		*out = raw_catalog[slot_index].metadata;
		return RAW_TRANSFER_OK;
	}

	raw_transfer_result_t copy_raw_out(uint64_t generation, const char* slot_id, uint64_t offset,
		uint8_t* destination, size_t requested, size_t capacity)
	{
		raw_transfer_result_t result;
		result.catalog_generation = raw_catalog_generation;
		if(generation != raw_catalog_generation) { result.status = RAW_TRANSFER_STALE_GENERATION; return result; }
		if(slot_id == NULL || (requested != 0 && destination == NULL) || capacity < requested) {
			result.status = RAW_TRANSFER_INVALID_REQUEST; return result;
		}
		for(size_t i = 0; i < raw_catalog.size(); i++) if(strcmp(raw_catalog[i].metadata.slot_id, slot_id) == 0) {
			raw_region_entry_t& entry = raw_catalog[i];
			if(offset > entry.metadata.size_bytes || requested > entry.metadata.size_bytes - offset) {
				result.status = RAW_TRANSFER_OUT_OF_RANGE; return result;
			}
			lock_raw_catalog();
			result.status = entry.read(entry.owner, entry.cookie, offset, destination, requested);
			unlock_raw_catalog();
			if(result.status == RAW_TRANSFER_OK) result.bytes_transferred = requested;
			return result;
		}
		result.status = RAW_TRANSFER_NOT_FOUND;
		return result;
	}

	raw_transfer_result_t copy_raw_in(uint64_t generation, const char* slot_id, uint64_t offset,
		const uint8_t* source, size_t requested, const raw_write_options_t& options = raw_write_options_t())
	{
		raw_transfer_result_t result;
		result.catalog_generation = raw_catalog_generation;
		if(generation != raw_catalog_generation) { result.status = RAW_TRANSFER_STALE_GENERATION; return result; }
		if(slot_id == NULL || (requested != 0 && source == NULL)) { result.status = RAW_TRANSFER_INVALID_REQUEST; return result; }
		for(size_t i = 0; i < raw_catalog.size(); i++) if(strcmp(raw_catalog[i].metadata.slot_id, slot_id) == 0) {
			raw_region_entry_t& entry = raw_catalog[i];
			if(!entry.metadata.writable) { result.status = RAW_TRANSFER_NOT_WRITABLE; return result; }
			if(offset > entry.metadata.size_bytes || requested > entry.metadata.size_bytes - offset) {
				result.status = RAW_TRANSFER_OUT_OF_RANGE; return result;
			}
			result.status = entry.validate_write(entry.owner, entry.cookie, offset, source, requested);
			if(result.status != RAW_TRANSFER_OK) return result;
			lock_raw_catalog();
			if(options.expected_sha256 != NULL) {
				std::vector<uint8_t> bytes((size_t)entry.metadata.size_bytes);
				uint8_t actual[32];
				result.status = entry.read(entry.owner, entry.cookie, 0, bytes.empty() ? NULL : &bytes[0], bytes.size());
				if(result.status == RAW_TRANSFER_OK) raw_sha256(bytes.empty() ? NULL : &bytes[0], bytes.size(), actual);
				if(result.status != RAW_TRANSFER_OK || memcmp(actual, options.expected_sha256, 32) != 0) {
					unlock_raw_catalog();
					result.status = (result.status == RAW_TRANSFER_OK) ? RAW_TRANSFER_CONFLICT : result.status;
					return result;
				}
			}
			result.status = entry.write(entry.owner, entry.cookie, offset, source, requested, &result.changed_units);
			unlock_raw_catalog();
			if(result.status == RAW_TRANSFER_OK) result.bytes_transferred = requested;
			return result;
		}
		result.status = RAW_TRANSFER_NOT_FOUND;
		return result;
	}

	// ------------------------------------------------------------------
	// TEM-0224 direct access mode (UNSUPPORTED / NO GUARANTEE)
	//
	// This is a peaky in-process shortcut that skips the copy round trip.
	// It is disabled by default and it is never used by the copy path.
	// Known risks: pointer staleness after a generation replacement, thread
	// safety is the caller's responsibility, and the internal layout may
	// change without notice.
	// ------------------------------------------------------------------

	void set_raw_direct_access(bool enabled) { raw_direct_access_enabled = enabled; }
	bool get_raw_direct_access() const { return raw_direct_access_enabled; }

	// Acquires an in-process view of a registered slot's backing store.
	// The handle records the current catalog generation; the handle becomes
	// invalid as soon as that generation is replaced.
	raw_transfer_status_t acquire_raw_direct_view(uint64_t generation, const char* slot_id,
		raw_direct_handle_t* out)
	{
		if(out == NULL) return RAW_TRANSFER_INVALID_REQUEST;
		if(!raw_direct_access_enabled) return RAW_TRANSFER_DIRECT_DISABLED;
		if(generation != raw_catalog_generation) return RAW_TRANSFER_STALE_GENERATION;
		if(slot_id == NULL) return RAW_TRANSFER_INVALID_REQUEST;
		for(size_t i = 0; i < raw_catalog.size(); i++) {
			if(strcmp(raw_catalog[i].metadata.slot_id, slot_id) != 0) continue;
			raw_region_entry_t& entry = raw_catalog[i];
			if(entry.direct_base == NULL) return RAW_TRANSFER_DIRECT_UNAVAILABLE;
			out->data = entry.direct_base;
			out->size_bytes = entry.metadata.size_bytes;
			out->generation = raw_catalog_generation;
			out->slot_index = entry.metadata.slot_index;
			// Only storage-semantics slots may be written through the direct
			// view; device_register slots keep their copy-path write rules.
			out->writable = (entry.metadata.writable &&
				entry.metadata.write_semantics == RAW_WRITE_STORAGE) ? 1 : 0;
			out->valid = 1;
			raw_copy_string(out->slot_id, sizeof(out->slot_id), entry.metadata.slot_id);
			return RAW_TRANSFER_OK;
		}
		return RAW_TRANSFER_NOT_FOUND;
	}

	// Generation fence: a handle is valid only while the generation it
	// recorded is still the current catalog generation.
	bool raw_direct_view_valid(const raw_direct_handle_t& handle) const
	{
		return handle.valid != 0 && handle.generation == raw_catalog_generation;
	}

	raw_transfer_result_t raw_direct_read(const raw_direct_handle_t& handle, uint64_t offset,
		uint8_t* destination, size_t requested)
	{
		raw_transfer_result_t result;
		result.catalog_generation = raw_catalog_generation;
		if(handle.valid == 0) { result.status = RAW_TRANSFER_INVALID_REQUEST; return result; }
		if(!raw_direct_access_enabled) { result.status = RAW_TRANSFER_DIRECT_DISABLED; return result; }
		if(handle.generation != raw_catalog_generation) {
			result.status = RAW_TRANSFER_STALE_GENERATION; return result;
		}
		if(handle.data == NULL) { result.status = RAW_TRANSFER_DIRECT_UNAVAILABLE; return result; }
		if(requested != 0 && destination == NULL) { result.status = RAW_TRANSFER_INVALID_REQUEST; return result; }
		if(offset > handle.size_bytes || requested > handle.size_bytes - offset) {
			result.status = RAW_TRANSFER_OUT_OF_RANGE; return result;
		}
		lock_raw_catalog();
		if(requested != 0) memcpy(destination, handle.data + (size_t)offset, requested);
		unlock_raw_catalog();
		result.bytes_transferred = requested;
		return result;
	}

	raw_transfer_result_t raw_direct_write(const raw_direct_handle_t& handle, uint64_t offset,
		const uint8_t* source, size_t requested)
	{
		raw_transfer_result_t result;
		result.catalog_generation = raw_catalog_generation;
		if(handle.valid == 0) { result.status = RAW_TRANSFER_INVALID_REQUEST; return result; }
		if(!raw_direct_access_enabled) { result.status = RAW_TRANSFER_DIRECT_DISABLED; return result; }
		if(handle.generation != raw_catalog_generation) {
			result.status = RAW_TRANSFER_STALE_GENERATION; return result;
		}
		if(handle.data == NULL) { result.status = RAW_TRANSFER_DIRECT_UNAVAILABLE; return result; }
		if(handle.writable == 0) { result.status = RAW_TRANSFER_NOT_WRITABLE; return result; }
		if(requested != 0 && source == NULL) { result.status = RAW_TRANSFER_INVALID_REQUEST; return result; }
		if(offset > handle.size_bytes || requested > handle.size_bytes - offset) {
			result.status = RAW_TRANSFER_OUT_OF_RANGE; return result;
		}
		lock_raw_catalog();
		for(size_t i = 0; i < requested; i++) {
			if(handle.data[(size_t)offset + i] != source[i]) result.changed_units++;
		}
		if(requested != 0) memcpy(handle.data + (size_t)offset, source, requested);
		unlock_raw_catalog();
		result.bytes_transferred = requested;
		return result;
	}
	
	// drive virtual machine
	virtual const _TCHAR *device_name() {
		return _T(DEVICE_NAME);
	}
	virtual void reset() { }
	virtual void special_reset() { }
	virtual void run() { }
	virtual void notify_power_off() { }
	
	virtual double get_frame_rate() { return 59.94; }
	virtual void get_screen_resolution(int *w, int *h) {
		if(w != NULL) *w = 0;
		if(h != NULL) *h = 0;
	}
	
	// debugger
	virtual DEVICE *get_cpu(int num) { return NULL; }
	virtual void initialize(void) { }
	virtual void update_dipswitch(void) { }
	
	// draw screen
	virtual void draw_screen() { }
	
	// multimedia
	virtual void movie_sound_callback(uint8_t *buffer, long size) { }
	
	// sound generation
	virtual void initialize_sound(int rate, int samples) { }
	virtual uint16_t* create_sound(int* extra_frames) { return NULL; }
	virtual int get_sound_buffer_ptr() { return 0; }
	virtual void set_sound_device_volume(int ch, int decibel_l, int decibel_r) { }
	
	// network
	virtual void notify_socket_connected(int ch) { }
	virtual void notify_socket_disconnected(int ch) { }
	virtual uint8_t* get_socket_send_buffer(int ch, int* size)
	{
		if(size != NULL) *size = 0;
		return NULL;
	}
	virtual void inc_socket_send_buffer_ptr(int ch, int size) { }
	virtual uint8_t* get_socket_recv_buffer0(int ch, int* size0, int* size1) {
		if(size0 != NULL) *size0 = 0;
		if(size1 != NULL) *size1 = 0;
		return NULL;
	}
	virtual uint8_t* get_socket_recv_buffer1(int ch) { return NULL; }
	virtual void inc_socket_recv_buffer_ptr(int ch, int size) { }
	
	// notify key
	virtual void key_down(int code, bool repeat) { }
	virtual void key_up(int code) { }
	virtual bool get_caps_locked() { return false; }
	virtual bool get_kana_locked() { return false; }
	virtual uint32_t get_led_status() { return 0; }
	
	// user interface
	virtual void open_floppy_disk(int drv, const _TCHAR *file_path, int bank) { }
	virtual void open_quick_disk(int drv, const _TCHAR *file_path) { }
	virtual void open_hard_disk(int drv, const _TCHAR *file_path) { }
	virtual void open_compact_disc(int drv, const _TCHAR *file_path) { }
	virtual void open_laser_disc(int drv, const _TCHAR *file_path) { }
	virtual void open_bubble_casette(int drv, const _TCHAR *file_path, int bank) { }
	virtual void open_cart(int drv, const _TCHAR *file_path) { }
	virtual void play_tape(int drv, const _TCHAR *file_path) { }
	virtual void rec_tape(int drv, const _TCHAR *file_path) { }
	virtual void load_binary(int drv, const _TCHAR *file_path) { }
	virtual void save_binary(int drv, const _TCHAR *file_path) { }
	
	virtual void close_floppy_disk(int drv) { }
	virtual void close_quick_disk(int drv) { }
	virtual void close_hard_disk(int drv) { }
	virtual void close_compact_disc(int drv) { }
	virtual void close_laser_disc(int drv) { }
	virtual void close_bubble_casette(int drv) { }
	virtual void close_cart(int drv) { }
	virtual void close_tape(int drv) { }
	
	virtual uint32_t is_floppy_disk_accessed() { return 0; }
	virtual uint32_t floppy_disk_indicator_color() { return 0; }
	virtual uint32_t is_quick_disk_accessed() { return 0; }
	virtual uint32_t is_hard_disk_accessed() { return 0; }
	virtual uint32_t is_compact_disc_accessed() { return 0; }
	virtual uint32_t is_laser_disc_accessed() { return 0; }
	
	virtual bool is_floppy_disk_connected(int drv) { return true; }
	virtual bool is_quick_disk_connected(int drv) { return true; }
	virtual bool is_hard_disk_connected(int drv) { return true; }
	virtual bool is_compact_disc_connected(int drv) { return true; }
	
	virtual bool is_floppy_disk_inserted(int drv) { return false; }
	virtual bool is_quick_disk_inserted(int drv) { return false; }
	virtual bool is_hard_disk_inserted(int drv) { return false; }
	virtual bool is_compact_disc_inserted(int drv) { return false; }
	virtual bool is_cart_inserted(int drv) { return false; }
	virtual bool is_bubble_casette_inserted(int drv) { return false; }
	virtual bool is_laser_disc_inserted(int drv) { return false; }
	virtual bool is_tape_inserted(int drv) { return false; }
	
	virtual void is_floppy_disk_protected(int drv, bool value) { }
	virtual bool is_floppy_disk_protected(int drv) { return false; }
	virtual void is_bubble_casette_protected(int drv, bool flag) { }
	virtual bool is_bubble_casette_protected(int drv) { return false; }
	
	virtual bool is_tape_playing(int drv) { return false; }
	virtual bool is_tape_recording(int drv) { return false; }
	virtual int get_tape_position(int drv) { return 0; }
	virtual const _TCHAR* get_tape_message(int drv) { return (const _TCHAR *) ""; }
	
	virtual void push_play(int drv) { }
	virtual void push_stop(int drv) { }
	virtual void push_fast_forward(int drv) { }
	virtual void push_fast_rewind(int drv) { }
	virtual void push_apss_forward(int drv) { }
	virtual void push_apss_rewind(int drv) { }
	
	virtual void update_config() { }
	virtual bool process_state(FILEIO* state_fio, bool loading) { return true; }
	
	// devices
	virtual void set_cpu_clock(DEVICE *cpu, uint32_t clocks) { }
	virtual void set_vm_frame_rate(double fps) { }
	virtual double get_vm_frame_rate() { return 59.94; }
	virtual bool is_frame_skippable() { return false; }
	virtual bool is_screen_changed() { return true; }
	virtual int max_draw_ranges() { return 0; }
	virtual DEVICE* get_device(int id) { return first_device; }
	
	// misc
#if defined(__GIT_REPO_VERSION)
	virtual const _TCHAR *get_vm_git_version(void) {
		return (const _TCHAR *)_git_revision;
	}
#endif
	DEVICE* dummy;
	DEVICE* first_device;
	DEVICE* last_device;
};

#endif /* _VM_TEMPLATE_H_ */
