/*
	SHARP X1 Emulator 'eX1'
	SHARP X1twin Emulator 'eX1twin'
	SHARP X1turbo Emulator 'eX1turbo'
	SHARP X1turboZ Emulator 'eX1turboZ'

	Author : Takeda.Toshiya
	Date   : 2009.03.14-

	[ memory ]
*/

#include "memory.h"
#ifdef _X1TURBO_FEATURE
#include "../i8255.h"
#else
#include "../z80.h"
#endif

#define SET_BANK(s, e, w, r) { \
	int sb = (s) >> 12, eb = (e) >> 12; \
	for(int i = sb; i <= eb; i++) { \
		wbank[i] = (w) + 0x1000 * (i - sb); \
		rbank[i] = (r) + 0x1000 * (i - sb); \
	} \
}

void MEMORY::initialize()
{
	// init memory
	memset(rom, 0xff, sizeof(rom));
	memset(ram, 0, sizeof(ram));
	
	// load ipl
	FILEIO* fio = new FILEIO();
	if(fio->Fopen(create_local_path(IPL_ROM_FILE_NAME), FILEIO_READ_BINARY)) {
		// xmillenium rom
		fio->Fread(rom, IPL_ROM_FILE_SIZE, 1);
		fio->Fclose();
	} else if(fio->Fopen(create_local_path(_T("IPL.ROM")), FILEIO_READ_BINARY)) {
		fio->Fread(rom, IPL_ROM_FILE_SIZE, 1);
		fio->Fclose();
	}
	delete fio;
#ifndef _X1TURBO_FEATURE
	for(int ofs = 0x1000; ofs < 0x8000; ofs += 0x1000) {
		memcpy(rom + ofs, rom, 0x1000);
	}
#endif
	raw_region_metadata_t metadata;
	init_raw_region_metadata(&metadata, "main_ram", "Main RAM", "Memory Bus", "ram", "main_memory",
		"raw_bytes", sizeof(ram), 1, sizeof(ram), true, RAW_ATOMICITY_RANGE, RAW_WRITE_STORAGE, "always for X1 family");
	register_raw_region("main_ram", metadata, 0, raw_read, raw_validate, raw_write, ram);
	init_raw_region_metadata(&metadata, "ipl_rom", "IPL ROM", "Memory Bus", "rom", "firmware",
		"raw_bytes", sizeof(rom), 1, sizeof(rom), false, RAW_ATOMICITY_READ_ONLY, RAW_WRITE_NONE, "always for X1 family");
	register_raw_region("ipl_rom", metadata, 1, raw_read, NULL, NULL, rom);
#ifdef _X1TURBO_FEATURE
	init_raw_region_metadata(&metadata, "extra_ram", "Extra RAM", "Memory Bus", "ram", "bank_memory",
		"raw_bytes", 0x80000, 1, 0x80000, true, RAW_ATOMICITY_RANGE, RAW_WRITE_STORAGE, "X1turbo and X1turboZ only; reachable 16 banks");
	register_raw_region("extra_ram", metadata, 2, raw_read, raw_validate, raw_write, extram);
#endif
}

raw_transfer_status_t MEMORY::raw_read(void* owner, uint32_t cookie, uint64_t offset, uint8_t* dst, size_t size)
{
	MEMORY* self = (MEMORY*)owner;
	const uint8_t* source = cookie == 0 ? self->ram : self->rom;
#ifdef _X1TURBO_FEATURE
	if(cookie == 2) source = self->extram;
#endif
	if(size != 0) memcpy(dst, source + (size_t)offset, size);
	return RAW_TRANSFER_OK;
}

raw_transfer_status_t MEMORY::raw_validate(void*, uint32_t, uint64_t, const uint8_t*, size_t)
{
	return RAW_TRANSFER_OK;
}

raw_transfer_status_t MEMORY::raw_write(void* owner, uint32_t cookie, uint64_t offset, const uint8_t* src, size_t size, uint64_t* changed)
{
	MEMORY* self = (MEMORY*)owner;
	uint8_t* target = self->ram;
#ifdef _X1TURBO_FEATURE
	if(cookie == 2) target = self->extram;
#endif
	*changed = 0;
	for(size_t i = 0; i < size; i++) if(target[(size_t)offset + i] != src[i]) (*changed)++;
	if(size != 0) memcpy(target + (size_t)offset, src, size);
	return RAW_TRANSFER_OK;
}

void MEMORY::reset()
{
	SET_BANK(0x0000, 0x7fff, ram, rom);
	SET_BANK(0x8000, 0xffff, ram + 0x8000, ram + 0x8000);
	romsel = 1;
#ifdef _X1TURBO_FEATURE
	bank = 0x10;
	d_pio->write_signal(SIG_I8255_PORT_B, 0x00, 0x10);
#else
	m1_cycle = 1;
#endif
}

void MEMORY::write_data8(uint32_t addr, uint32_t data)
{
	addr &= 0xffff;
	wbank[addr >> 12][addr & 0xfff] = data;
}

uint32_t MEMORY::read_data8(uint32_t addr)
{
	addr &= 0xffff;
	return rbank[addr >> 12][addr & 0xfff];
}

#ifndef _X1TURBO_FEATURE
uint32_t MEMORY::fetch_op(uint32_t addr, int *wait)
{
	*wait = m1_cycle;
	return read_data8(addr);
}
#endif

void MEMORY::write_io8(uint32_t addr, uint32_t data)
{
	bool update_map_required = false;
	
	switch(addr & 0xff00) {
#ifdef _X1TURBO_FEATURE
	case 0xb00:
		if((bank & 0x1f) != (data & 0x1f)) {
			update_map_required = true;
		}
		bank = data;
		break;
#endif
	case 0x1d00:
		if(!romsel) {
			romsel = 1;
			update_map_required = true;
#ifdef _X1TURBO_FEATURE
			d_pio->write_signal(SIG_I8255_PORT_B, 0x00, 0x10);
#else
			m1_cycle = 1;
#endif
		}
		break;
	case 0x1e00:
		if(romsel) {
			romsel = 0;
			update_map_required = true;
#ifdef _X1TURBO_FEATURE
			d_pio->write_signal(SIG_I8255_PORT_B, 0x10, 0x10);
#else
			m1_cycle = 0;
#endif
		}
		break;
	}
	if(update_map_required) {
		update_map();
	}
}

uint32_t MEMORY::read_io8(uint32_t addr)
{
	switch(addr & 0xff00) {
	case 0x1e00: // thanks Mr.Sato
		if(romsel) {
			romsel = 0;
#ifdef _X1TURBO_FEATURE
			d_pio->write_signal(SIG_I8255_PORT_B, 0x10, 0x10);
#else
			m1_cycle = 0;
#endif
			update_map();
		}
		break;
#ifdef _X1TURBO_FEATURE
	case 0xb00:
		return bank;
#endif
	}
	return 0xff;
}

void MEMORY::update_map()
{
#ifdef _X1TURBO_FEATURE
	if(!(bank & 0x10)) {
		uint8_t *ptr = extram + 0x8000 * (bank & 0x0f);
		SET_BANK(0x0000, 0x7fff, ptr, ptr);
	} else
#endif
	if(romsel) {
		SET_BANK(0x0000, 0x7fff, ram, rom);
	} else {
		SET_BANK(0x0000, 0x7fff, ram, ram);
	}
}

#define STATE_VERSION	1

bool MEMORY::process_state(FILEIO* state_fio, bool loading)
{
	if(!state_fio->StateCheckUint32(STATE_VERSION)) {
		return false;
	}
	if(!state_fio->StateCheckInt32(this_device_id)) {
		return false;
	}
	state_fio->StateArray(ram, sizeof(ram), 1);
	state_fio->StateValue(romsel);
#ifdef _X1TURBO_FEATURE
	state_fio->StateArray(extram, sizeof(extram), 1);
	state_fio->StateValue(bank);
#else
	state_fio->StateValue(m1_cycle);
#endif
	
	// post process
	if(loading) {
		update_map();
	}
	return true;
}

