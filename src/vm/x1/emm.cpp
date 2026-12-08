/*
	SHARP X1 Emulator 'eX1'
	SHARP X1twin Emulator 'eX1twin'
	SHARP X1turbo Emulator 'eX1turbo'
	SHARP X1turboZ Emulator 'eX1turboZ'

	Author : Takeda.Toshiya
	Date   : 2011.02.17-

	[ emm ]
*/

#include "emm.h"

void EMM::initialize()
{
	// init memory
	data_buffer = (uint8_t*)malloc(EMM_BUFFER_SIZE);
	memset(data_buffer, 0, EMM_BUFFER_SIZE);
	modified = false;
	
	// load emm image
	FILEIO* fio = new FILEIO();
	if(fio->Fopen(create_local_path(_T("EMM.ROM")), FILEIO_READ_BINARY)) {
		fio->Fread(data_buffer, EMM_BUFFER_SIZE, 1);
		fio->Fclose();
	} else if(fio->Fopen(create_local_path(_T("EMM.BIN")), FILEIO_READ_BINARY)) {
		fio->Fread(data_buffer, EMM_BUFFER_SIZE, 1);
		fio->Fclose();
	}
	delete fio;

	raw_region_metadata_t metadata;
	init_raw_region_metadata(&metadata, "ram", "EMM RAM", "EMM", "ram", "expanded_memory",
		"raw_bytes", EMM_BUFFER_SIZE, 1, EMM_BUFFER_SIZE, true, RAW_ATOMICITY_RANGE, RAW_WRITE_STORAGE, "always for X1 family");
	register_raw_region("ram", metadata, 0, raw_read, raw_validate, raw_write);
}

raw_transfer_status_t EMM::raw_read(void* owner, uint32_t, uint64_t offset, uint8_t* dst, size_t size)
{
	EMM* self = (EMM*)owner;
	if(size != 0) memcpy(dst, self->data_buffer + (size_t)offset, size);
	return RAW_TRANSFER_OK;
}

raw_transfer_status_t EMM::raw_validate(void*, uint32_t, uint64_t, const uint8_t*, size_t)
{
	return RAW_TRANSFER_OK;
}

raw_transfer_status_t EMM::raw_write(void* owner, uint32_t, uint64_t offset, const uint8_t* src, size_t size, uint64_t* changed)
{
	EMM* self = (EMM*)owner;
	*changed = 0;
	for(size_t i = 0; i < size; i++) if(self->data_buffer[(size_t)offset + i] != src[i]) (*changed)++;
	if(size != 0) memcpy(self->data_buffer + (size_t)offset, src, size);
	if(*changed != 0) self->modified = true;
	return RAW_TRANSFER_OK;
}

void EMM::release()
{
	// save emm image
	if(modified) {
		FILEIO* fio = new FILEIO();
		if(fio->Fopen(create_local_path(_T("EMM.BIN")), FILEIO_WRITE_BINARY)) {
			fio->Fwrite(data_buffer, EMM_BUFFER_SIZE, 1);
			fio->Fclose();
		}
		delete fio;
	}
	
	// release memory
	if(data_buffer != NULL) {
		free(data_buffer);
	}
}

void EMM::reset()
{
	data_addr = 0;
}

void EMM::write_io8(uint32_t addr, uint32_t data)
{
	switch(addr & 3) {
	case 0:
		data_addr = (data_addr & 0xffff00) | data;
		break;
	case 1:
		data_addr = (data_addr & 0xff00ff) | (data << 8);
		break;
	case 2:
		data_addr = (data_addr & 0x00ffff) | (data << 16);
		break;
	case 3:
		if(data_addr < EMM_BUFFER_SIZE) {
			if(data_buffer[data_addr] != (uint8_t)data) {
				data_buffer[data_addr] = data;
				modified = true;
			}
		}
		data_addr = (data_addr + 1) & 0xffffff;
		break;
	}
}

uint32_t EMM::read_io8(uint32_t addr)
{
	uint32_t data = 0xff;
	
	switch(addr & 3) {
	case 3:
		if(data_addr < EMM_BUFFER_SIZE) {
			data = data_buffer[data_addr];
		}
		data_addr = (data_addr + 1) & 0xffffff;
		return data;
	}
	return 0xff;
}

#define STATE_VERSION	2

bool EMM::process_state(FILEIO* state_fio, bool loading)
{
	if(!state_fio->StateCheckUint32(STATE_VERSION)) {
		return false;
	}
	if(!state_fio->StateCheckInt32(this_device_id)) {
		return false;
	}
	state_fio->StateArray(data_buffer, sizeof(data_buffer), 1);
	state_fio->StateValue(data_addr);
	state_fio->StateValue(modified);
	return true;
}
