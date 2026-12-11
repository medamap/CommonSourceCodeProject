/*
	MB8877 Compatibility Layer for WD FDC
	
	This wrapper provides MB8877 interface compatibility using MAME's wd_fdc implementation approach
	
	Author : Claude AI Assistant
	Date   : 2025.01.11
	
	[ MB8877 / MB8876 / MB8866 / MB89311 Compatibility Wrapper ]
	
	Based on MAME's wd_fdc implementation (BSD-3-Clause)
	Original copyright: Olivier Galibert
*/

#if defined(_MB8877_COMPAT)

#include "mb8877_compat.h"
#include "disk.h"
#include "noise.h"


#ifndef _TRUNCATE
#define _TRUNCATE ((size_t)-1)
#endif

#define STATE_VERSION 6
#include "../fileio.h"

// MB8877 Register addresses
#define FDC_STATUS	0
#define FDC_COMMAND	0
#define FDC_TRACK	1
#define FDC_SECTOR	2
#define FDC_DATA	3

// MB8877 Status register bits
#define FDC_ST_BUSY		0x01
#define FDC_ST_INDEX		0x02
#define FDC_ST_DRQ		0x02
#define FDC_ST_TRACK00		0x04
#define FDC_ST_LOSTDATA		0x04
#define FDC_ST_CRCERR		0x08
#define FDC_ST_SEEKERR		0x10
#define FDC_ST_RECNFND		0x10
#define FDC_ST_HEADENG		0x20
#define FDC_ST_RECTYPE		0x20
#define FDC_ST_WRITEFAULT	0x20
#define FDC_ST_WRITEP		0x40
#define FDC_ST_NOTREADY		0x80

// MB8877 Command bits
#define FDC_CMD_TYPE_1		0
#define FDC_CMD_TYPE_2		1
#define FDC_CMD_TYPE_3		2
#define FDC_CMD_TYPE_4		3

// Event IDs
#define EVENT_SEEK		0
#define EVENT_SEEKEND		1
#define EVENT_SEARCH		2
#define EVENT_DRQ		3
#define EVENT_MULTI1		4
#define EVENT_MULTI2		5
#define EVENT_LOST		6
#define EVENT_INDEX_HOLE	7
#define EVENT_IRQ		8

// Drive mask
#define DRIVE_MASK		3

// Command types
#define TYPE_I			0
#define TYPE_II			1
#define TYPE_III		2
#define TYPE_IV			3

// FDC Command codes
#define FDC_CMD_RD_SEC		0x80
#define FDC_CMD_RD_MSEC		0x90
#define FDC_CMD_WR_SEC		0xA0
#define FDC_CMD_WR_MSEC		0xB0

MB8877::~MB8877()
{
	release();
}

void MB8877::initialize()
{
	
	// Initialize DISK handlers
	for(int i = 0; i < MAX_DRIVE; i++) {
#ifndef _ANY2D88
		disk[i] = new DISK(emu);
#else
		disk[i] = new DISK();
#endif
		if(disk[i]) {
			_TCHAR name[64];
			snprintf(name, sizeof(name), "MB8877 Disk #%d", i + 1);
			disk[i]->set_device_name(name);
		} else {
		}
	}
	disks_initialized = true;
	
	// Initialize noise
	
	// Add safety check - only configure if pointer looks valid
	if(d_noise_seek != NULL && (uintptr_t)d_noise_seek > 0x1000) {
		d_noise_seek->set_device_name(_T("Noise Player (FDD Seek)"));
		if(!d_noise_seek->load_wav_file(_T("FDDSEEK.WAV"))) {
			if(!d_noise_seek->load_wav_file(_T("FDDSEEK1.WAV"))) {
				d_noise_seek->load_wav_file(_T("SEEK.WAV"));
			}
		}
		d_noise_seek->set_mute(!config.sound_noise_fdd);
	}
	if(d_noise_head_down != NULL) {
		d_noise_head_down->set_device_name(_T("Noise Player (FDD Head Load)"));
		d_noise_head_down->load_wav_file(_T("HEADDOWN.WAV"));
		d_noise_head_down->set_mute(!config.sound_noise_fdd);
	}
	if(d_noise_head_up != NULL) {
		d_noise_head_up->set_device_name(_T("Noise Player (FDD Head Unload)"));
		d_noise_head_up->load_wav_file(_T("HEADUP.WAV"));
		d_noise_head_up->set_mute(!config.sound_noise_fdd);
	}
	
	// Initialize FDC state
	memset(fdc, 0, sizeof(fdc));
	
	// Setup initial state
	reset();
}

void MB8877::release()
{
	// Release DISK handlers
	for(int i = 0; i < MAX_DRIVE; i++) {
		if(disk[i]) {
			delete disk[i];
			disk[i] = NULL;
		}
	}
	disks_initialized = false;
}

void MB8877::handle_disk_error(SafetyError /*error*/, const char* /*operation*/)
{
#ifdef _FDC_DEBUG_LOG
	const char* error_msg = "Unknown error";
	switch(error) {
	case SAFETY_INVALID_DRIVE:
		error_msg = "Invalid drive number";
		break;
	case SAFETY_DISK_NULL:
		error_msg = "Disk object is NULL";
		break;
	case SAFETY_NOT_INITIALIZED:
		error_msg = "Disks not initialized";
		break;
	case SAFETY_OUT_OF_BOUNDS:
		error_msg = "Out of bounds access";
		break;
	default:
		break;
	}
	this->force_out_debug_log(_T("MB8877 SAFETY ERROR: %s during %s\n"), error_msg, operation);
#endif
}

void MB8877::reset()
{
	// Finish previous command - only if disk array is initialized
	if(disks_initialized) {
		if(cmdtype == FDC_CMD_TYPE_2 && (cmdreg & 0x20)) {
			// Write sector command
			if(sector_changed) {
				DISK* disk_safe = get_disk_safe(drvreg);
				if(disk_safe) {
					disk_safe->set_data_crc_error(false);
				}
			}
		} else if(cmdtype == FDC_CMD_TYPE_3 && (cmdreg & 0xf0) == 0xf0) {
			// Write track command
			DISK* disk_safe = get_disk_safe(drvreg);
			if(disk_safe && !disk_safe->write_protected) {
				if(fdc[drvreg].id_written && !fdc[drvreg].sector_found) {
					// data mark of last sector is not written
					disk_safe->set_data_mark_missing();
				}
				disk_safe->sync_buffer();
			}
		}
	}
	
	// Cancel all events
	for(int i = 0; i < MAX_EVENTS; i++) {
		register_id[i] = -1;
	}
	
	// Reset registers
	status = status_tmp = 0;
	cmdreg = cmdreg_tmp = 0;
	trkreg = 0;
	secreg = 0;
	datareg = 0;
	cmdtype = TYPE_NONE;
	
	// Reset state machine
	main_state = IDLE;
	sub_state = IDLE;
	
	// Reset IRQ state
	irq_active = false;
	
	// Reset state flags
	now_search = now_seek = false;
	sector_changed = false;
	no_command = 0;
	seektrk = 0;
	seekvct = false;
	
	
#ifdef HAS_MB89311
	extended_mode = true;
	mb89311_format_mode = false;
	mb89311_use_params = false;
	for(int i = 0; i < 8; i++) {
		mb89311_params[i] = 0;
	}
#endif
	
	// Reset drive info
	memset(fdc, 0, sizeof(fdc));
	
	// Reset timing
	prev_drq_clock = 0;
	seekend_clock = 0;
	
	// Note: disks_initialized is reset by memset(fdc). This is intentional because
	// reset() can be called before initialize(). It will be set to true in initialize().
	
	// Update ready signal (only if disks are initialized)
	if(disks_initialized) {
		update_ready();
	}
}

void MB8877::write_io8(uint32_t addr, uint32_t data)
{
	bool ready;
	
	switch(addr & 3) {
	case 0:
		// Command register
		cmdreg_tmp = cmdreg;
#if defined(HAS_MB8866) || defined(HAS_MB8876)
		cmdreg = (~data) & 0xff;
#else
		cmdreg = data;
#endif
		process_cmd();
		no_command = 0;
		break;
		
	case 1:
		// Track register (updates logical register only; physical head does not move)
#if defined(HAS_MB8866) || defined(HAS_MB8876)
		trkreg = (~data) & 0xff;
#else
		trkreg = data;
#endif
		if((status & S_BUSY) && (fdc[drvreg].index == 0)) {
			// Track reg is written after command starts
			if(main_state == READ_SECTOR || main_state == WRITE_SECTOR) {
				process_cmd();
			}
		}
		break;
		
	case 2:
		// Sector register
#if defined(HAS_MB8866) || defined(HAS_MB8876)
		secreg = (~data) & 0xff;
#else
		secreg = data;
#endif
		if((status & S_BUSY) && (fdc[drvreg].index == 0)) {
			// Sector reg is written after command starts
			if(main_state == READ_SECTOR || main_state == WRITE_SECTOR) {
				process_cmd();
			}
		}
		break;
		
	case 3:
		// Data register
#if defined(HAS_MB8866) || defined(HAS_MB8876)
		datareg = (~data) & 0xff;
#else
		datareg = data;
#endif
		ready = ((status & S_DRQ) && !now_search);
#if defined(_FM7) || defined(_FM8) || defined(_FM77_VARIANTS) || defined(_FM77AV_VARIANTS)
		{
			DISK* disk_check = get_disk_safe(drvreg);
			if(disk_check && disk_check->is_special_disk != SPECIAL_DISK_FM7_RIGLAS)
			{
				if(!motor_on) ready = false;
			}
		}
#else
		if(!motor_on) ready = false;
#endif
		if(ready) {
			if(main_state == WRITE_SECTOR) {
				// Write sector
				DISK* disk_write = get_disk_safe(drvreg);
				if(disk_write) {
					if(fdc[drvreg].index < disk_write->sector_size.sd && disk_write->sector != NULL) {
						if(!disk_write->write_protected) {
							if(disk_write->sector[fdc[drvreg].index] != datareg) {
								disk_write->sector[fdc[drvreg].index] = datareg;
								sector_changed = true;
							}
							// Set deleted data mark if needed
							disk_write->set_deleted((cmdreg & 1) != 0);
						} else {
							status |= S_WP;
							status &= ~S_BUSY;
							main_state = IDLE;
							set_irq(true);
						}
					}
					if((fdc[drvreg].index + 1) >= disk_write->sector_size.sd) {
						if(sector_changed) {
							disk_write->set_data_crc_error(false);
						}
						if(cmdreg & 0x10) {
							// Multiple sector
							register_my_event(EVENT_MULTI1, 30);
							register_my_event(EVENT_MULTI2, 60);
						} else {
							// Single sector
							status &= ~S_BUSY;
							main_state = IDLE;
							set_irq(true);
						}
						sector_changed = false;
					} else if(status & S_DRQ) {
						if(fdc[drvreg].index == 0) {
							register_drq_event(fdc[drvreg].bytes_before_2nd_drq > 0 ? fdc[drvreg].bytes_before_2nd_drq : 1);
						} else {
							register_drq_event(1);
						}
					}
				}
				status &= ~S_DRQ;
			} else if(main_state == WRITE_TRACK) {
				// Write track implementation
				// Process format data byte
				uint8_t val = datareg;
				DISK* disk_format = get_disk_safe(drvreg);
				if(!disk_format) {
					// No disk - abort
					cmd_forceint();
					return;
				}
				if(disk_format->write_protected) {
					// Write protect error already handled in command
					cmd_forceint();
					return;
				}
				
				// First byte? Format the track
				if(fdc[drvreg].index == 0) {
					disk_format->format_track(fdc[drvreg].track, sidereg);
					fdc[drvreg].id_written = false;
					fdc[drvreg].side = sidereg;
					fdc[drvreg].side_changed = false;
				}
				
				// Check for side change
				if(fdc[drvreg].side != sidereg) {
					fdc[drvreg].side_changed = true;
				}
				
				if(fdc[drvreg].side_changed) {
					// Abort write track because disk side is changed
				} else if(val == 0xf5) {
					// Write A1h in missing clock - special marker
				} else if(val == 0xf6) {
					// Write C2h in missing clock - special marker
				} else if(val == 0xf7) {
					// Write CRC
					if(!fdc[drvreg].id_written) {
						// Insert new sector with data CRC error
write_id:
						uint8_t c = 0, h = 0, r = 0, n = 0;
						fdc[drvreg].id_written = true;
						fdc[drvreg].sector_found = false;
						if(fdc[drvreg].index >= 4) {
							// Get sector ID from previous 4 bytes in track buffer
							c = fdc[drvreg].track_buffer[0];
							h = fdc[drvreg].track_buffer[1];
							r = fdc[drvreg].track_buffer[2];
							n = fdc[drvreg].track_buffer[3];
						}
						fdc[drvreg].sector_length = 0x80 << (n & 3);
						fdc[drvreg].sector_index = 0;
						disk_format->insert_sector(c, h, r, n, false, true, 0xe5, fdc[drvreg].sector_length);
					} else if(fdc[drvreg].sector_found) {
						// Clear data CRC error if all sector data are written
						if(fdc[drvreg].sector_index == fdc[drvreg].sector_length) {
							disk_format->set_data_crc_error(false);
						}
						fdc[drvreg].id_written = false;
					} else {
						// Data mark of current sector is not written
						disk_format->set_data_mark_missing();
						goto write_id;
					}
				} else if(fdc[drvreg].id_written) {
					if(fdc[drvreg].sector_found) {
						// Sector data
						if(fdc[drvreg].sector_index < fdc[drvreg].sector_length) {
							if(disk_format->sector != NULL && fdc[drvreg].sector_index < disk_format->sector_size.sd) {
								disk_format->sector[fdc[drvreg].sector_index] = val;
							}
						}
						fdc[drvreg].sector_index++;
					} else if(val == 0xf8 || val == 0xfb) {
						// Data mark
						disk_format->set_deleted(val == 0xf8);
						fdc[drvreg].sector_found = true;
					}
				}
				
				// Store bytes in track buffer for sector ID detection
				if(fdc[drvreg].index < 4) {
					fdc[drvreg].track_buffer[fdc[drvreg].index] = val;
				} else {
					// Shift buffer
					fdc[drvreg].track_buffer[0] = fdc[drvreg].track_buffer[1];
					fdc[drvreg].track_buffer[1] = fdc[drvreg].track_buffer[2];
					fdc[drvreg].track_buffer[2] = fdc[drvreg].track_buffer[3];
					fdc[drvreg].track_buffer[3] = val;
				}
				
				// Store raw track byte
				if(fdc[drvreg].index >= 0 && fdc[drvreg].index < TRACK_BUFFER_SIZE) {
					disk_format->track[fdc[drvreg].index] = val;
				}
				
				// Check for track completion (index is incremented on EVENT_DRQ, matching READ/WRITE_SECTOR)
				if(disk_format && (fdc[drvreg].index + 1) >= disk_format->get_track_size()) {
					if(fdc[drvreg].id_written && !fdc[drvreg].sector_found) {
						// Data mark of last sector is not written
						disk_format->set_data_mark_missing();
					}
					// Sync buffer
					disk_format->sync_buffer();
					// Complete
					status &= ~S_BUSY;
					main_state = IDLE;
					set_irq(true);
				} else if(status & S_DRQ) {
					register_drq_event(1);
				}
				status &= ~S_DRQ;
			}
			// Cancel lost-data timer and clear DRQ after data written
			if(!(status & S_DRQ)) {
				cancel_my_event(EVENT_LOST);
				set_drq(false);
				fdc[drvreg].access = true;
			}
		}
		break;
	}
}

uint32_t MB8877::read_io8(uint32_t addr)
{
	bool ready;
	uint32_t val = 0xff;
	
	// Safety check for drive register
	if(!is_drive_valid(drvreg)) {
		handle_disk_error(SAFETY_INVALID_DRIVE, "read_io8");
		return 0xff;
	}
	
	switch(addr & 3) {
	case 0:
		// Status register
		if(now_search) {
			// During sector search, still return the actual status
			// Tests expect to see BUSY flag during search
			val = status;
		} else {
			// Check ready status
			DISK* disk_safe = get_disk_safe(drvreg);
			if(disk_safe && disk_safe->inserted) {
				if(motor_on) {
					status &= ~S_NRDY;
				} else {
					status |= S_NRDY;
				}
			} else {
				status |= S_NRDY;
			}
			val = status;
			
			// Update TRACK00 bit only for Type I status (bit 2 is LOST DATA for Type II/III)
			if(cmdtype == TYPE_I) {
				if(fdc[drvreg].track == 0) {
					val |= S_TR00;
				} else {
					val &= ~S_TR00;
				}
			}
		}
#ifdef _FDC_DEBUG_LOG
		if(!(status & S_DRQ)) {
			this->force_out_debug_log(_T("FDC\tSTATUS=%2x\n"), val);
		}
#endif
		// Clear IRQ
		if(!(status & S_BUSY)) {
			set_irq(false);
		}
#if defined(HAS_MB8866) || defined(HAS_MB8876)
		return (~val) & 0xff;
#else
		return val;
#endif
		
	case 1:
		// Track register
#if defined(HAS_MB8866) || defined(HAS_MB8876)
		return (~trkreg) & 0xff;
#else
		return trkreg;
#endif
		
	case 2:
		// Sector register
#if defined(HAS_MB8866) || defined(HAS_MB8876)
		return (~secreg) & 0xff;
#else
		return secreg;
#endif
		
	case 3:
		// Data register
		ready = ((status & S_DRQ) && !now_search);
#if defined(_FM7) || defined(_FM8) || defined(_FM77_VARIANTS) || defined(_FM77AV_VARIANTS)
		{
			DISK* disk_check = get_disk_safe(drvreg);
			if(disk_check && disk_check->is_special_disk != SPECIAL_DISK_FM7_RIGLAS)
			{
				if(!motor_on) ready = false;
			}
		}
#else
		if(!motor_on) ready = false;
#endif
		if(ready) {
			if(main_state == READ_SECTOR) {
				// Read sector
				DISK* disk_sector = get_disk_safe(drvreg);
				if(disk_sector) {
					// Use FDC buffer instead of disk sector directly
					if(fdc[drvreg].index < fdc[drvreg].count) {
						datareg = fdc[drvreg].buffer[fdc[drvreg].index];
						// Don't increment index here - it's done in EVENT_DRQ handler
						// fdc[drvreg].index++;
					}
					if((fdc[drvreg].index + 1) >= fdc[drvreg].count) {
						if(cmdreg & 0x10) {
							// Multiple sector
							register_my_event(EVENT_MULTI1, 30);
							register_my_event(EVENT_MULTI2, 60);
						} else {
							// Single sector
							if(disk_sector->data_crc_error && !disk_sector->ignore_crc()) {
								// Data CRC error
								status |= S_CRC;
							}
							status &= ~S_BUSY;
							main_state = IDLE;
							set_irq(true);
						}
					} else {
						register_drq_event(1);
					}
				}
				status &= ~S_DRQ;
			} else if(main_state == READ_ID) {
				// Read address
				DISK* disk_id = get_disk_safe(drvreg);
				if(disk_id) {
					if(fdc[drvreg].index < 6) {
						datareg = disk_id->id[fdc[drvreg].index];
					}
					if((fdc[drvreg].index + 1) >= 6) {
						if(disk_id->addr_crc_error && !disk_id->ignore_crc()) {
							// ID CRC error
							status |= S_CRC;
						}
						status &= ~S_BUSY;
						main_state = IDLE;
						set_irq(true);
					} else {
						register_drq_event(1);
					}
				}
				status &= ~S_DRQ;
			} else if(main_state == READ_TRACK) {
				// Read track
				DISK* disk_track = get_disk_safe(drvreg);
				if(disk_track) {
					if(fdc[drvreg].index < disk_track->get_track_size()) {
						datareg = disk_track->track[fdc[drvreg].index];
					}
					if((fdc[drvreg].index + 1) >= disk_track->get_track_size()) {
						status &= ~S_BUSY;
						status |= S_LOST;
						main_state = IDLE;
						set_irq(true);
					} else {
						register_drq_event(1);
					}
				}
				status &= ~S_DRQ;
			}
			if(!(status & S_DRQ)) {
				cancel_my_event(EVENT_LOST);
				set_drq(false);
				fdc[drvreg].access = true;
			}
		}
#ifdef _FDC_DEBUG_LOG
		this->force_out_debug_log(_T("FDC\tDATA=%2x\n"), datareg);
#endif
#if defined(HAS_MB8866) || defined(HAS_MB8876)
		return (~datareg) & 0xff;
#else
		return datareg;
#endif
	}
	return 0xff;
}

void MB8877::write_dma_io8(uint32_t /*addr*/, uint32_t data)
{
	// DMA write is same as regular write to data register
	write_io8(3, data);
}

uint32_t MB8877::read_dma_io8(uint32_t /*addr*/)
{
	// DMA read is same as regular read from data register
	return read_io8(3);
}

void MB8877::write_signal(int id, uint32_t data, uint32_t mask)
{
	if(id == SIG_MB8877_DRIVEREG) {
		// Drive select
		drvreg = data & DRIVE_MASK;
		drive_sel = true;
		seekend_clock = get_current_clock();
		update_ready();
	} else if(id == SIG_MB8877_SIDEREG) {
		// Side select
		sidereg = (data & mask) ? 1 : 0;
	} else if(id == SIG_MB8877_MOTOR) {
		// Motor control
		bool prev_motor = motor_on;
		motor_on = ((data & mask) != 0);
		
		// Check for ready transitions for Force Interrupt
		if(prev_motor != motor_on) {
			check_ready_transitions();
		}
		
		update_ready();
	}
}

uint32_t MB8877::read_signal(int ch)
{
	if(ch == SIG_MB8877_DRIVEREG) {
		return drvreg & DRIVE_MASK;
	} else if(ch == SIG_MB8877_SIDEREG) {
		return sidereg & 1;
	} else if(ch == SIG_MB8877_MOTOR) {
		return motor_on ? 1 : 0;
	}
	
	// Get access status
	uint32_t stat = 0;
	for(int i = 0; i < MAX_DRIVE; i++) {
		if(fdc[i].access) {
			stat |= 1 << i;
		}
		fdc[i].access = false;
	}
	if(now_search) {
		stat |= 1 << drvreg;
	}
	return stat;
}

void MB8877::event_callback(int event_id, int /*err*/)
{
	int event = event_id >> 8;
	int cmd = event_id & 0xff;
	register_id[event] = -1;
	
	
	// Cancel event if the command is finished or other command is executed
	if(cmd != cmdtype) {
		if(event == EVENT_SEEK || event == EVENT_SEEKEND) {
			now_seek = false;
		} else if(event == EVENT_SEARCH) {
			now_search = false;
		}
		return;
	}
	
	switch(event) {
	case EVENT_SEEK:
		// Seek operation
		if(seektrk > fdc[drvreg].track) {
			fdc[drvreg].track++;
			if(d_noise_seek != NULL) d_noise_seek->play();
		} else if(seektrk < fdc[drvreg].track) {
			fdc[drvreg].track--;
			if(d_noise_seek != NULL) d_noise_seek->play();
		}
		// Update track register for RESTORE or if U flag is set
		if((cmdreg & 0x10) || ((cmdreg & 0xf0) == 0)) {
			// RESTORE command or U flag set - update track register with current physical track
			// This matches the original behavior where trkreg follows the physical track position
			trkreg = fdc[drvreg].track;
		}
		if(seektrk != fdc[drvreg].track) {
			register_seek_event(false);
			break;
		}
		seekend_clock = get_current_clock();
		// Track register updates for RESTORE / SEEK / STEP(U=1) are already applied above;
		// preserve trkreg when STEP/STEP IN/STEP OUT has U=0.
#ifdef HAS_MB89311
		if(extended_mode) {
			if((cmdreg & 0xf4) == 0x44) {
				// Read-after-seek
				cmd_readdata(true);
				break;
			} else if((cmdreg & 0xf4) == 0x64) {
				// Write-after-seek
				cmd_writedata(true);
				break;
			}
		}
#endif
		status_tmp = status | S_HLD;
		// Update status flags based on track position
		if(fdc[drvreg].track == 0) {
			status_tmp |= S_TR00;
		} else {
			status_tmp &= ~S_TR00;
		}
		if(cmdreg & 4) {
			// Verify - search for track
			uint8_t search_result = search_track();
			if(search_result & FDC_ST_SEEKERR) {
				// Seek error - track not found
				status_tmp |= S_RNF;
			}
			if(search_result & FDC_ST_CRCERR) {
				// CRC error
				status_tmp |= S_CRC;
			}
			double time;
			if(status_tmp & S_RNF) {
				time = get_usec_to_detect_index_hole(5, true);
			} else {
				time = get_usec_to_next_trans_pos(true);
			}
			register_my_event(EVENT_SEEKEND, time);
			break;
		}
		// Fall through
		
	case EVENT_SEEKEND:
		now_seek = false;
		status = status_tmp & ~S_BUSY;
		// Ensure proper flags are set
		if(fdc[drvreg].track == 0) {
			status |= S_TR00;
		} else {
			status &= ~S_TR00;
		}
		if(cmdtype == TYPE_I) {
			status |= S_HLD;  // Head loaded for Type I commands
		}
		set_irq(true);
		break;
		
	case EVENT_SEARCH:
		now_search = false;
		if(status_tmp & S_RNF) {
#if defined(_X1) || defined(_X1TWIN) || defined(_X1TURBO) || defined(_X1TURBOZ)
			// For SHARP X1 Batten Tanuki
			{
				DISK* disk_check = get_disk_safe(drvreg);
				if(disk_check && disk_check->is_special_disk == SPECIAL_DISK_X1_BATTEN && drive_sel) {
					status_tmp &= ~S_RNF;
				}
			}
#endif
			status = status_tmp & ~(S_BUSY | S_DRQ);
			main_state = IDLE;
			set_irq(true);
		} else if(status_tmp & S_WP) {
			status = status_tmp & ~S_BUSY;
			status |= S_WP;  // Ensure WP flag is set
			main_state = IDLE;
			set_drq(false);
			set_irq(true);
		} else {
			// Sector found - prepare for data transfer
			status = status_tmp | S_BUSY;
			
			if(main_state == READ_SECTOR) {
				// Read sector - load sector data into buffer
				DISK* disk_data = get_disk_safe(drvreg);
				if(disk_data) {
					// Re-call get_sector using physical track to ensure sector data is valid
					if(disk_data->get_sector(fdc[drvreg].track, sidereg, fdc[drvreg].sector_index)) {
						// Use the sector index found in search_sector()
						
						if(disk_data->sector != nullptr && disk_data->sector_size.sd > 0) {
							
							// Copy sector data to FDC buffer
							fdc[drvreg].count = disk_data->sector_size.sd;
							if(fdc[drvreg].count > (int)sizeof(fdc[drvreg].buffer)) {
								fdc[drvreg].count = sizeof(fdc[drvreg].buffer);
							}
							memcpy(fdc[drvreg].buffer, disk_data->sector, fdc[drvreg].count);
							fdc[drvreg].index = 0;
							
							// Load first byte to data register
							if(fdc[drvreg].count > 0) {
								datareg = fdc[drvreg].buffer[0];
							}
						}
					} else {
					}
				}
				
				// Set DRQ after sector is found and data is ready
				set_drq(true);
				// Register lost data timeout
				register_lost_event(16);  // 16 bytes worth of time
			} else if(main_state == WRITE_SECTOR) {
				// Write sector - ensure sector pointer is active on physical track and set DRQ for first byte
				DISK* disk_w = get_disk_safe(drvreg);
				if(disk_w) {
					disk_w->get_sector(fdc[drvreg].track, sidereg, fdc[drvreg].sector_index);
				}
				set_drq(true);
				// Register lost data timeout
				register_lost_event(8);  // 8 bytes worth of time
			} else if(main_state == WRITE_TRACK) {
				set_drq(true);
				register_lost_event(3);
			} else {
				set_drq(true);
				register_lost_event(1);
			}
			
			fdc[drvreg].cur_position = fdc[drvreg].next_trans_position;
			fdc[drvreg].prev_clock = prev_drq_clock = get_current_clock();
			drive_sel = false;
		}
		break;
		
	case EVENT_DRQ:
		if(status & S_BUSY) {
			// Generate next DRQ for data transfer
			// Always set DRQ (same as original mb8877.cpp)
			status |= S_DRQ;
			set_drq(true);
			register_lost_event(1);
			
			// Update position
			DISK* disk_pos = get_disk_safe(drvreg);
			if(disk_pos) {
				if((main_state == WRITE_SECTOR || main_state == WRITE_TRACK) && fdc[drvreg].index == 0) {
					fdc[drvreg].cur_position = (fdc[drvreg].cur_position + fdc[drvreg].bytes_before_2nd_drq) % disk_pos->get_track_size();
				} else {
					fdc[drvreg].cur_position = (fdc[drvreg].cur_position + 1) % disk_pos->get_track_size();
				}
			}
			
			// Increment byte counter
			if(main_state == READ_SECTOR || main_state == WRITE_SECTOR ||
			   main_state == READ_TRACK || main_state == WRITE_TRACK ||
			   main_state == READ_ID) {
				fdc[drvreg].index++;
			}
			fdc[drvreg].prev_clock = prev_drq_clock = get_current_clock();
		}
		break;
		
	case EVENT_MULTI1:
		secreg++;
		break;
		
	case EVENT_MULTI2:
		if(main_state == READ_SECTOR) {
			cmd_readdata(false);
		} else if(main_state == WRITE_SECTOR) {
			cmd_writedata(false);
		}
		break;
		
	case EVENT_LOST:
		if(status & S_BUSY) {
			// Lost data event
			if(main_state == WRITE_TRACK) {
				DISK* disk_lost = get_disk_safe(drvreg);
				if(disk_lost && !disk_lost->write_protected) {
					if(fdc[drvreg].id_written && !fdc[drvreg].sector_found) {
						disk_lost->set_data_mark_missing();
					}
					disk_lost->sync_buffer();
				}
			}
			status |= S_LOST;
			status &= ~S_BUSY;
			main_state = IDLE;
			set_drq(false);
			set_irq(true);
		}
		break;
		
	case EVENT_INDEX_HOLE:
		// Index hole event for Force Interrupt I2 condition
		if(fdc[drvreg].force_ready_mask & 0x04) {
			// Generate interrupt on index pulse
			set_irq(true);
			
			// Continue monitoring if condition still active
			DISK* disk_index = get_disk_safe(drvreg);
			if(disk_index && disk_index->inserted && (fdc[drvreg].force_ready_mask & 0x04)) {
				double next_index_time = disk_index->get_usec_per_track();
				register_my_event(EVENT_INDEX_HOLE, next_index_time);
			}
		}
		
		// Also used for other index-related operations
		if(status & S_BUSY) {
			fdc[drvreg].index_count++;
		}
		break;
		
	case EVENT_IRQ:
		// Delayed IRQ event
		write_signals(&outputs_irq, 0xffffffff);
		break;
	}
}

// Command processing
static const _TCHAR *cmdstr[0x10] = {
	_T("RESTORE "),	_T("SEEK    "),	_T("STEP    "),	_T("STEP    "),
	_T("STEP IN "),	_T("STEP IN "),	_T("STEP OUT"),	_T("STEP OUT"),
	_T("RD DATA "),	_T("RD DATA "),	_T("RD DATA "),	_T("WR DATA "),
	_T("RD ADDR "),	_T("FORCEINT"),	_T("RD TRACK"),	_T("WR TRACK")
};

void MB8877::process_cmd()
{
	
	set_irq(false);
	set_drq(false);
	
	// Set BUSY flag for all commands except Force Interrupt
	if((cmdreg & 0xf0) != 0xd0) {
		status |= S_BUSY;
	}
	
	
#ifdef HAS_MB89311
	// MB89311 mode commands
	if(cmdreg == 0xfc) {
		// Delay - parameter-based delay command
		#ifdef _FDC_DEBUG_LOG
			this->out_debug_log(_T("FDC\tCMD=%2xh (DELAY   ) DATA=%2xh DRV=%d TRK=%3d SIDE=%d SEC=%2d\n"), cmdreg, datareg, drvreg, trkreg, sidereg, secreg);
		#endif
		// Implement delay based on datareg value
		// Each unit represents 16us delay (per MB89311 specification)
		if(datareg > 0) {
			register_my_event(EVENT_LOST, datareg * 16.0);
		}
		cmdtype = status = 0;
		main_state = IDLE;
		return;
	} else if(cmdreg == 0xfd) {
		// Assign parameter - store parameters for later use
		#ifdef _FDC_DEBUG_LOG
			this->out_debug_log(_T("FDC\tCMD=%2xh (ASGN PAR) DATA=%2xh DRV=%d TRK=%3d SIDE=%d SEC=%2d\n"), cmdreg, datareg, drvreg, trkreg, sidereg, secreg);
		#endif
		// Store parameter in mb89311_params array
		// Lower 3 bits of data register specify parameter index
		int param_index = datareg & 0x07;
		if(param_index < 8) {
			mb89311_params[param_index] = datareg >> 3;
		}
		cmdtype = status = 0;
		main_state = IDLE;
		return;
	} else if(cmdreg == 0xfe) {
		// Assign mode - switch between standard and extended mode
		#ifdef _FDC_DEBUG_LOG
			this->out_debug_log(_T("FDC\tCMD=%2xh (ASGN MOD) DATA=%2xh DRV=%d TRK=%3d SIDE=%d SEC=%2d\n"), cmdreg, datareg, drvreg, trkreg, sidereg, secreg);
		#endif
		extended_mode = ((datareg & 1) != 0);
		// Additional mode settings from datareg
		if(datareg & 0x02) {
			// Enable special format mode
			mb89311_format_mode = true;
		}
		if(datareg & 0x04) {
			// Enable parameter usage in format
			mb89311_use_params = true;
		}
		cmdtype = status = 0;
		main_state = IDLE;
		return;
	} else if(cmdreg == 0xff) {
		// Reset - complete chip reset
		#ifdef _FDC_DEBUG_LOG
			this->out_debug_log(_T("FDC\tCMD=%2xh (RESET   ) DATA=%2xh DRV=%d TRK=%3d SIDE=%d SEC=%2d\n"), cmdreg, datareg, drvreg, trkreg, sidereg, secreg);
		#endif
		// Reset all registers and state
		cmdtype = 0;
		status = S_TR00;
		main_state = IDLE;
		extended_mode = true;  // MB89311 defaults to extended mode
		mb89311_format_mode = false;
		mb89311_use_params = false;
		// Clear parameter storage
		for(int i = 0; i < 8; i++) {
			mb89311_params[i] = 0;
		}
		// Reset all drives
		for(int i = 0; i < MAX_DRIVE; i++) {
			fdc[i].track = 0;
		}
		set_irq(true);
		return;
	}
#endif
	
	// Check drive ready (Type I and Type IV commands are accepted even when Not Ready)
	DISK* disk_ready = get_disk_safe(drvreg);
	if(!disk_ready || !disk_ready->inserted || !(motor_on || disk_ready->is_special_disk)) {
#if defined(_FM7) || defined(_FM8) || defined(_FM77_VARIANTS) || defined(_FM77AV_VARIANTS)
		if(disk_ready && disk_ready->is_special_disk == SPECIAL_DISK_FM7_RIGLAS) {
			goto skip;
		}
#endif
		uint8_t nrdy_cmd = cmdreg & 0xf0;
		if(nrdy_cmd == 0xd0) {
			// Force interrupt - handle differently
			// Don't automatically set IRQ, let cmd_forceint handle it
			status = S_NRDY;
			// Continue to cmd_forceint
		} else if(nrdy_cmd <= 0x70) {
			// Type I (RESTORE / SEEK / STEP) executes even when drive is Not Ready
			goto skip;
		} else {
			// Type II/III commands - set NOT READY and IRQ
			status = S_NRDY;
			cmdtype = TYPE_II;
			main_state = IDLE;
			set_irq(true);
			return;
		}
	}
skip:
	
	// Force Interrupt is handled directly without overwriting BUSY or prior cmdtype
	if((cmdreg & 0xf0) == 0xd0) {
#ifdef _FDC_DEBUG_LOG
		this->out_debug_log(_T("FDC\tCMD=%2xh (%s) DATA=%2xh DRV=%d TRK=%3d SIDE=%d SEC=%2d\n"), cmdreg, cmdstr[cmdreg >> 4], datareg, drvreg, trkreg, sidereg, secreg);
#endif
		cmd_forceint();
		return;
	}
	
	// Cancel stale events from any prior command before starting a new command
	for(int i = EVENT_SEEK; i <= EVENT_LOST; i++) {
		cancel_my_event(i);
	}
	
	// Get command type
	uint8_t cmd = cmdreg & 0xf0;
	if(cmd <= 0x70) {
		// Type I: RESTORE (0x00), SEEK (0x10), STEP (0x20/0x30), STEP IN (0x40/0x50), STEP OUT (0x60/0x70)
		cmdtype = TYPE_I;
	} else if(cmd == 0x80 || cmd == 0x90 || cmd == 0xa0 || cmd == 0xb0) {
		// Type II: READ/WRITE SECTOR
		cmdtype = TYPE_II;
	} else if(cmd == 0xc0 || cmd == 0xe0 || cmd == 0xf0) {
		// Type III: READ ADDRESS, READ TRACK, WRITE TRACK
		cmdtype = TYPE_III;
	}
	
#ifdef _FDC_DEBUG_LOG
	this->out_debug_log(_T("FDC\tCMD=%2xh (%s) DATA=%2xh DRV=%d TRK=%3d SIDE=%d SEC=%2d\n"), cmdreg, cmdstr[cmdreg >> 4], datareg, drvreg, trkreg, sidereg, secreg);
#endif
	
	// Reset previous status and set BUSY flag immediately
	// Do NOT preserve NOT READY flag - it will be set by update_ready() if needed
	status = S_BUSY;
	status_tmp = 0;
	
	// Update ready status immediately
	update_ready();
	
	// For Type I commands, also set head load flag if requested
	if(cmdtype == TYPE_I && (cmdreg & 0x08)) {
		status |= S_HLD;
	}
	
	if(cmdtype == TYPE_I || cmdtype == TYPE_II || cmdtype == TYPE_III) {
		// Abort previous write/format command
		DISK* disk_abort = disks_initialized ? get_disk_safe(drvreg) : NULL;
		if(disk_abort) {
			if(main_state == WRITE_SECTOR && sector_changed) {
				disk_abort->set_data_crc_error(false);
			} else if(main_state == WRITE_TRACK) {
				if(!disk_abort->write_protected) {
					if(fdc[drvreg].id_written && !fdc[drvreg].sector_found) {
						// Data mark of last sector is not written  
						disk_abort->set_data_mark_missing();
					}
					disk_abort->sync_buffer();
				}
			}
		}
	}
	
	// Start command
	switch(cmdreg & 0xf0) {
	case 0x00:
		// Restore
		cmd_restore();
		break;
	case 0x10:
		// Seek
		cmd_seek();
		break;
	case 0x20:
	case 0x30:
		// Step
		cmd_step();
		break;
	case 0x40:
	case 0x50:
		// Step in
		cmd_stepin();
		break;
	case 0x60:
	case 0x70:
		// Step out
		cmd_stepout();
		break;
	case 0x80:
	case 0x90:
		// Read sector
		cmd_readdata(true);
		break;
	case 0xa0:
	case 0xb0:
		// Write sector
		cmd_writedata(true);
		break;
	case 0xc0:
		// Read address
		cmd_readaddr();
		break;
	case 0xd0:
		// Force interrupt
		cmd_forceint();
		break;
	case 0xe0:
		// Read track
		cmd_readtrack();
		break;
	case 0xf0:
		// Write track
		cmd_writetrack();
		break;
	}
}

void MB8877::update_config()
{
	// Update configuration if needed
}

#ifdef USE_DEBUGGER
bool MB8877::get_debug_regs_info(_TCHAR *buffer, size_t buffer_len)
{
	snprintf(buffer, buffer_len,
		"CMDREG=$%02X STATREG=$%02X TRKREG=$%02X SECREG=$%02X DATAREG=$%02X\n"
		"CURRENT DRIVE=%d SIDE=%d MOTOR=%s\n",
		cmdreg, status, trkreg, secreg, datareg,
		drvreg, sidereg, motor_on ? "ON" : "OFF");
	return true;
}
#endif

bool MB8877::process_state(FILEIO* state_fio, bool loading)
{
	if(!state_fio->StateCheckUint32(STATE_VERSION)) {
		return false;
	}
	if(!state_fio->StateCheckInt32(this_device_id)) {
		return false;
	}
	
	// Save/load registers
	state_fio->StateValue(status);
	state_fio->StateValue(status_tmp);
	state_fio->StateValue(cmdreg);
	state_fio->StateValue(cmdreg_tmp);
	state_fio->StateValue(trkreg);
	state_fio->StateValue(secreg);
	state_fio->StateValue(datareg);
	state_fio->StateValue(drvreg);
	state_fio->StateValue(sidereg);
	state_fio->StateValue(cmdtype);
	
	// Save/load state
	state_fio->StateValue(now_search);
	state_fio->StateValue(now_seek);
	state_fio->StateValue(sector_changed);
	state_fio->StateValue(no_command);
	state_fio->StateValue(seektrk);
	state_fio->StateValue(seekvct);
	state_fio->StateValue(motor_on);
	state_fio->StateValue(drive_sel);
	
#ifdef HAS_MB89311
	state_fio->StateValue(extended_mode);
	state_fio->StateArray(mb89311_params, sizeof(mb89311_params), 1);
	state_fio->StateValue(mb89311_format_mode);
	state_fio->StateValue(mb89311_use_params);
#endif
	
	// Save/load timing
	state_fio->StateValue(prev_drq_clock);
	state_fio->StateValue(seekend_clock);
	
	// Save/load drive info
	for(int i = 0; i < MAX_DRIVE; i++) {
		state_fio->StateValue(fdc[i].track);
		state_fio->StateValue(fdc[i].index);
		state_fio->StateValue(fdc[i].access);
		state_fio->StateValue(fdc[i].head_load);
		state_fio->StateValue(fdc[i].id_written);
		state_fio->StateValue(fdc[i].sector_found);
		state_fio->StateValue(fdc[i].sector_length);
		state_fio->StateValue(fdc[i].sector_index);
		state_fio->StateValue(fdc[i].side);
		state_fio->StateValue(fdc[i].side_changed);
		state_fio->StateValue(fdc[i].cur_position);
		state_fio->StateValue(fdc[i].next_trans_position);
		state_fio->StateValue(fdc[i].bytes_before_2nd_drq);
		state_fio->StateValue(fdc[i].next_am1_position);
		state_fio->StateValue(fdc[i].prev_clock);
	}
	
	// Save/load disk states
	for(int i = 0; i < MAX_DRIVE; i++) {
		if(!disk[i]->process_state(state_fio, loading)) {
			return false;
		}
	}
	
	return true;
}

// Disk management functions
void MB8877::open_disk(int drv, const _TCHAR* file_path, int bank)
{
	
	if(drv < MAX_DRIVE && disk[drv]) {
		try {
			disk[drv]->open(file_path, bank);
			bool inserted = disk[drv]->inserted;
		} catch(...) {
			// Handle open failure gracefully
#ifdef _FDC_DEBUG_LOG
			this->force_out_debug_log(_T("MB8877: Failed to open disk %d: %s\n"), drv, file_path ? file_path : _T("(null)"));
#endif
		}
		update_ready();
	} else {
	}
}

void MB8877::close_disk(int drv)
{
	if(drv < MAX_DRIVE && disk[drv]) {
		disk[drv]->close();
		update_ready();
	}
}

bool MB8877::is_disk_inserted(int drv)
{
	// Remove excessive logging to reduce overhead
	if(!disks_initialized) {
		return false;
	}
	if(drv < MAX_DRIVE && disk[drv]) {
		return disk[drv]->inserted;
	}
	return false;
}

bool MB8877::is_disk_changed(int drv)
{
	if(drv < MAX_DRIVE && disk[drv]) {
		return disk[drv]->changed;
	}
	return false;
}

void MB8877::is_disk_protected(int drv, bool value)
{
	if(drv < MAX_DRIVE && disk[drv]) {
		disk[drv]->write_protected = value;
	}
}

bool MB8877::is_disk_protected(int drv)
{
	if(drv < MAX_DRIVE && disk[drv]) {
		return disk[drv]->write_protected;
	}
	return false;
}

bool MB8877::is_drive_ready()
{
	bool ready = is_drive_ready(drvreg);
	return ready;
}

bool MB8877::is_drive_ready(int drv)
{
	if(!disks_initialized) {
		return false;
	}
	if(drv < MAX_DRIVE) {
		return motor_on && is_disk_inserted(drv);
	}
	return false;
}

uint8_t MB8877::get_media_type(int drv)
{
	if(drv < MAX_DRIVE && disk[drv]) {
		return disk[drv]->media_type;
	}
	return MEDIA_TYPE_UNK;
}

void MB8877::set_drive_type(int drv, uint8_t type)
{
	if(drv < MAX_DRIVE && disk[drv]) {
		disk[drv]->drive_type = type;
	}
}

uint8_t MB8877::get_drive_type(int drv)
{
	if(drv < MAX_DRIVE && disk[drv]) {
		return disk[drv]->drive_type;
	}
	return DRIVE_TYPE_UNK;
}

void MB8877::set_drive_rpm(int drv, int rpm)
{
	// Validate drive number
	if(drv < 0 || drv >= MAX_DRIVE) {
		this->out_debug_log(_T("FDC: set_drive_rpm: invalid drive number %d"), drv);
		return;
	}
	
	// Validate RPM range (240-400 RPM)
	if(rpm < 240 || rpm > 400) {
		this->out_debug_log(_T("FDC: set_drive_rpm: invalid RPM %d (valid range: 240-400)"), rpm);
		return;
	}
	
	// Check if disk is inserted
	if(!disk[drv]) {
		this->out_debug_log(_T("FDC: set_drive_rpm: no disk in drive %d"), drv);
		return;
	}
	
	// Set the drive RPM
	disk[drv]->drive_rpm = rpm;
	
	// Log the RPM setting with standard identification
	const char* rpm_type = "";
	if(rpm == 300) {
		rpm_type = " (5.25\" standard)";
	} else if(rpm == 360) {
		rpm_type = " (3.5\" standard)";
	}
	
	this->out_debug_log(_T("FDC: set_drive_rpm: drive %d set to %d RPM%s"), drv, rpm, rpm_type);
	
	// Calculate and log rotation time for debugging
	double rotation_time_us = 60000000.0 / rpm;
	this->out_debug_log(_T("FDC: drive %d rotation time: %.0f microseconds"), drv, rotation_time_us);
}

void MB8877::set_drive_mfm(int drv, bool mfm)
{
	// Set FM/MFM mode for the specified drive
	if(drv < 0 || drv >= MAX_DRIVE) {
		// Invalid drive number - ignore
		return;
	}
	
	if(disk[drv]) {
		// Set the MFM mode in the disk object
		disk[drv]->drive_mfm = mfm;
		
		// Log the mode change for debugging
#ifdef _DEBUG_LOG
		this->out_debug_log(_T("MB8877: Drive %d set to %s mode\n"), 
			drv, mfm ? _T("MFM (250kbps)") : _T("FM (125kbps)"));
#endif
		
		// Update timing parameters if this is the current drive
		if(drv == drvreg) {
			// FM mode: 125kbps (8us per bit, 64us per byte)
			// MFM mode: 250kbps (4us per bit, 32us per byte)
			// The disk class handles these timing calculations internally
			// based on the drive_mfm flag
		}
	}
}

void MB8877::set_track_size(int drv, int size)
{
	// Validate drive number
	if(drv < 0 || drv >= MAX_DRIVE) {
		// Invalid drive number, log and return
#ifdef _FDC_DEBUG_LOG
		this->out_debug_log(_T("FDC: set_track_size() invalid drive number: %d\n"), drv);
#endif
		return;
	}
	
	// Check if disk is present
	if(!disk[drv]) {
		// No disk in drive, log and return
#ifdef _FDC_DEBUG_LOG
		this->out_debug_log(_T("FDC: set_track_size() no disk in drive %d\n"), drv);
#endif
		return;
	}
	
	// Validate track size range (1024 to 65536 bytes)
	const int MIN_TRACK_SIZE = 1024;
	const int MAX_TRACK_SIZE = 65536;
	
	if(size < MIN_TRACK_SIZE || size > MAX_TRACK_SIZE) {
		// Invalid track size, log and return
#ifdef _FDC_DEBUG_LOG
		this->out_debug_log(_T("FDC: set_track_size() invalid size %d (valid range: %d-%d)\n"), 
			size, MIN_TRACK_SIZE, MAX_TRACK_SIZE);
#endif
		return;
	}
	
	// Set the track size
	disk[drv]->track_size = size;
	
	// Log the operation
#ifdef _FDC_DEBUG_LOG
	this->out_debug_log(_T("FDC: set_track_size() drive %d, size set to %d bytes\n"), drv, size);
	
	// Log special format detection
	if(size == 6250) {
		this->out_debug_log(_T("FDC: Standard 2D/2DD format (6250 bytes)\n"));
	} else if(size == 12500) {
		this->out_debug_log(_T("FDC: Standard 2HD format (12500 bytes)\n"));
	} else {
		this->out_debug_log(_T("FDC: Custom/special format\n"));
	}
#endif
}

uint8_t MB8877::fdc_status()
{
	// Return current status
	// Additional processing may be needed based on current operation
	update_fdc_status();
	return status;
}

// Internal helper methods

void MB8877::cmd_forceint()
{
	// Force interrupt command (Type IV)
	bool was_busy = (status & S_BUSY) != 0;
	
	// Cancel all pending operations within register_id bounds
	for(int i = 0; i < MAX_EVENTS; i++) {
		cancel_my_event(i);
	}
	
	// Handle abort for specific commands
	DISK* disk_abort = get_disk_safe(drvreg);
	if(disk_abort) {
		if(cmdtype == TYPE_II && sector_changed) {
			// Abort write sector command
			disk_abort->set_data_crc_error(false);
		} else if(cmdtype == TYPE_III && main_state == WRITE_TRACK) {
			// Abort write track command
			if(!disk_abort->write_protected) {
				if(fdc[drvreg].id_written && !fdc[drvreg].sector_found) {
					// Data mark of last sector is not written
					disk_abort->set_data_mark_missing();
				}
				disk_abort->sync_buffer();
			}
		}
	}
	
	// Clear state
	status &= ~S_BUSY;
	main_state = IDLE;
	now_search = false;
	now_seek = false;
	sector_changed = false;
	
	// Clear DRQ if it was set during data transfer
	if((status & S_DRQ) && fdc[drvreg].index < fdc[drvreg].count) {
		status |= S_LOST;  // Data was lost
	}
	set_drq(false);
	
	// Force Interrupt: preserve prior status format if aborting a busy command;
	// otherwise switch to Type I status format per MB8877 specification.
	if(!was_busy) {
		cmdtype = TYPE_I;
	}
	update_head_flag(drvreg, (cmdreg & 0x08) != 0);
	
	// Clear any previous force interrupt monitoring
	fdc[drvreg].force_ready_mask = 0;
	
	// Analyze interrupt condition bits
	uint8_t condition = cmdreg & 0x0f;
	
	// No condition (D0-D3 = 0000) - command abort only, no IRQ
	if(condition == 0x00) {
		// Just abort the command, no interrupt
		// Do NOT generate any IRQ here
		return;
	}
	
	// I3 (0x08) Immediate interrupt / I2 (0x04) Index pulse interrupt
	if(condition & 0x0c) {
		set_irq(true);
		return;
	}
	
	// I1/I0: Ready transition monitoring
	if(condition & 0x03) {
		// Store current ready state for transition detection
		fdc[drvreg].force_ready_mask |= (condition & 0x03);
		fdc[drvreg].prev_ready_state = is_drive_ready();
		// Ready transitions are checked in write_signal
	}
}

// Helper methods
void MB8877::update_fdc_status()
{
	// Update status based on current state
	if(is_drive_ready()) {
		status &= ~FDC_ST_NOTREADY;
	} else {
		status |= FDC_ST_NOTREADY;
	}
	
	// Update track 0 flag only for Type I status
	if(cmdtype == TYPE_I) {
		if(drvreg < MAX_DRIVE && fdc[drvreg].track == 0) {
			status |= FDC_ST_TRACK00;
		} else {
			status &= ~FDC_ST_TRACK00;
		}
	}
	
	// Update write protect flag
	if(is_disk_protected(drvreg)) {
		status |= FDC_ST_WRITEP;
	} else {
		status &= ~FDC_ST_WRITEP;
	}
}

void MB8877::update_head_flag(int drv, bool head_load)
{
	if(drv < MAX_DRIVE) {
		fdc[drv].head_load = head_load;
		// X1 specific: Do NOT set S_HLD (bit 5) in status register
		// The original mb8877.cpp doesn't set this bit, and X1 IPL expects it to be ignored
	}
}

void MB8877::update_ready()
{
	// Update ready signal
	bool ready = is_drive_ready();
	if(outputs_rdy.count > 0 && outputs_rdy.count < MAX_OUTPUT) {
		write_signals(&outputs_rdy, ready ? 0xffffffff : 0);
	}
	
	// Update S_NRDY bit in status register based on ready state
	if(ready) {
		status &= ~S_NRDY;
	} else {
		status |= S_NRDY;
	}
	
	// Check for ready transitions when ready state changes
	check_ready_transitions();
}

void MB8877::check_ready_transitions()
{
	// Check for ready state transitions for Force Interrupt conditions
	if((fdc[drvreg].force_ready_mask & 0x03) == 0) return;
	
	bool current_ready = is_drive_ready();
	bool prev_ready = fdc[drvreg].prev_ready_state;
	
	// Only check if state actually changed
	if(current_ready != prev_ready) {
		// I1: Ready to Not Ready transition
		if((fdc[drvreg].force_ready_mask & 0x02) && prev_ready && !current_ready) {
			set_irq(true);
			fdc[drvreg].force_ready_mask &= ~0x02;  // Clear this condition
		}
		
		// I0: Not Ready to Ready transition
		if((fdc[drvreg].force_ready_mask & 0x01) && !prev_ready && current_ready) {
			set_irq(true);
			fdc[drvreg].force_ready_mask &= ~0x01;  // Clear this condition
		}
		
		fdc[drvreg].prev_ready_state = current_ready;
	}
}

void MB8877::set_irq(bool val)
{
	// Assert or deassert IRQ immediately to match MB8877 INTRQ behavior
	cancel_my_event(EVENT_IRQ);
	if(val) {
		write_signals(&outputs_irq, 0xffffffff);
		irq_active = true;
	} else {
		write_signals(&outputs_irq, 0);
		irq_active = false;
	}
}

void MB8877::set_drq(bool val)
{
	// Set DRQ signal and update status
	if(val) {
		prev_drq_clock = get_current_clock();
		status |= S_DRQ;
	} else {
		status &= ~S_DRQ;
	}
	
	write_signals(&outputs_drq, val ? 0xffffffff : 0);
	
}

// Event management
void MB8877::cancel_my_event(int event)
{
	if(event < 0 || event >= MAX_EVENTS) {
		return;
	}
	if(register_id[event] != -1) {
		cancel_event(this, register_id[event]);
		register_id[event] = -1;
	}
}

void MB8877::register_my_event(int event, double usec)
{
	if(event < 0 || event >= MAX_EVENTS) {
		return;
	}
	cancel_my_event(event);
	register_event(this, (event << 8) | cmdtype, usec, false, &register_id[event]);
}

void MB8877::register_seek_event(bool first)
{
	// Register seek event based on step rate
	double usec = 6000; // Default 6ms
	int step_rate = cmdreg & 3;
	
	if(fdc[drvreg].track == 0 && first) {
		// Additional time for track 0
		usec += 12000;
	}
	
	// Step rates: 6ms, 12ms, 20ms, 30ms
	switch(step_rate) {
	case 0: usec = 6000; break;
	case 1: usec = 12000; break;
	case 2: usec = 20000; break;
	case 3: usec = 30000; break;
	}
	
	register_my_event(EVENT_SEEK, usec);
}


// Search helpers
uint8_t MB8877::search_track()
{
	// Get disk safely
	DISK* disk_safe = get_disk_safe(drvreg);
	if (!disk_safe) {
		return FDC_ST_SEEKERR;
	}
	
	// Get track - use physical position for Type I commands
	int track = fdc[drvreg].track;
	
	if(!disk_safe->get_track(track, sidereg)){
		return FDC_ST_SEEKERR;
	}
	
	// Verify track number
	if(disk_safe->ignore_crc()) {
		// When ignoring CRC, search for any sector with matching track ID
		for(int i = 0; i < disk_safe->sector_num.sd; i++) {
			if(!disk_safe->get_sector(track, sidereg, i)) {
				continue;
			}
			if(disk_safe->drive_mfm != disk_safe->sector_mfm) {
				continue;
			}
			if(disk_safe->id[0] == trkreg) {
				// Found matching track, set position after ID field
				fdc[drvreg].next_trans_position = disk_safe->id_position[i] + 4 + 2;
				fdc[drvreg].next_am1_position = disk_safe->am1_position[i];
				return 0;
			}
		}
	} else {
		// With CRC checking, first look for sector without CRC error
		for(int i = 0; i < disk_safe->sector_num.sd; i++) {
			if(!disk_safe->get_sector(track, sidereg, i)) {
				continue;
			}
			if(disk_safe->drive_mfm != disk_safe->sector_mfm) {
				continue;
			}
			if(disk_safe->id[0] == trkreg && !disk_safe->addr_crc_error) {
				// Found matching track without CRC error
				fdc[drvreg].next_trans_position = disk_safe->id_position[i] + 4 + 2;
				fdc[drvreg].next_am1_position = disk_safe->am1_position[i];
				return 0;
			}
		}
		// If not found without CRC error, check with CRC error
		for(int i = 0; i < disk_safe->sector_num.sd; i++) {
			if(!disk_safe->get_sector(track, sidereg, i)) {
				continue;
			}
			if(disk_safe->drive_mfm != disk_safe->sector_mfm) {
				continue;
			}
			if(disk_safe->id[0] == trkreg) {
				// Found matching track but with CRC error
				return FDC_ST_SEEKERR | FDC_ST_CRCERR;
			}
		}
	}
	// Track not found
	return FDC_ST_SEEKERR;
}

uint8_t MB8877::search_sector()
{
	
	// Get disk safely
	DISK* disk_safe = get_disk_safe(drvreg);
	if (!disk_safe) {
		return FDC_ST_RECNFND;
	}
	
	
	// Write protect check
	if(cmdtype == TYPE_II && (cmdreg & 0x20)) {
		if(disk_safe->write_protected) {
			return S_WP;
		}
	}
	
	// Read from physical head track; ID field C is compared against logical trkreg below
	int track = fdc[drvreg].track;
	
	if(!disk_safe->get_track(track, sidereg)) {
		return FDC_ST_RECNFND;
	}
	
	// Get current position on track
	int sector_num = disk_safe->sector_num.sd;
	if(sector_num <= 0) {
		disk_safe->sector_size.sd = 0;
		return FDC_ST_RECNFND;
	}
	int position = get_cur_position();
	
	
	// Handle wraparound
	if(position > disk_safe->am1_position[sector_num - 1]) {
		position -= disk_safe->get_track_size();
	}
	
	// Find first sector to scan based on current position
	int first_sector = 0;
	for(int i = 0; i < sector_num; i++) {
		if(position < disk_safe->am1_position[i]) {
			first_sector = i;
			break;
		}
	}
	
	// Scan sectors starting from current position
	for(int i = 0; i < sector_num; i++) {
		// Get sector in rotation order
		int index = (first_sector + i) % sector_num;
		
		
		if(!disk_safe->get_sector(track, sidereg, index)) {
			continue;
		}
		
		
		if(disk_safe->drive_mfm != disk_safe->sector_mfm) {
			continue;
		}
		// Check track ID
		if(disk_safe->id[0] != trkreg) {
			continue;
		}
#if !defined(HAS_MB8866)
		// Check side (for non-MB8866)
		if((cmdreg & 2) && (disk_safe->id[1] & 1) != ((cmdreg >> 3) & 1)) {
			continue;
		}
#endif
		// Check sector ID
		if(disk_safe->id[2] != secreg) {
			continue;
		}
		if(disk_safe->sector_size.sd == 0) {
			continue;
		}
		// Check CRC error
		if(disk_safe->addr_crc_error && !disk_safe->ignore_crc()) {
			// ID CRC error
			disk_safe->sector_size.sd = 0;
			return FDC_ST_RECNFND | FDC_ST_CRCERR;
		}
		
		// Sector found - calculate transfer position
		
		// Save the sector index for later use in EVENT_SEARCH
		fdc[drvreg].sector_index = index;
		
		if(cmdtype == TYPE_II && (cmdreg & 0x20)) {
			// For write commands, position after ID field
			fdc[drvreg].next_trans_position = disk_safe->id_position[index] + 4 + 2;
			fdc[drvreg].bytes_before_2nd_drq = disk_safe->data_position[index] - fdc[drvreg].next_trans_position;
			if(fdc[drvreg].bytes_before_2nd_drq < 1) {
				fdc[drvreg].bytes_before_2nd_drq = 1;
			}
		} else {
			// For read commands, position at data field
			fdc[drvreg].next_trans_position = disk_safe->data_position[index] + 1;
		}
		fdc[drvreg].next_am1_position = disk_safe->am1_position[index];
		fdc[drvreg].index = 0;
		
		
		// Return deleted data mark status
		return (disk_safe->deleted ? FDC_ST_RECTYPE : 0);
	}
	
	// Sector not found
	disk_safe->sector_size.sd = 0;
	return FDC_ST_RECNFND;
}

uint8_t MB8877::search_addr()
{
	// Get disk safely
	DISK* disk_safe = get_disk_safe(drvreg);
	if (!disk_safe) {
		return FDC_ST_RECNFND;
	}
	
	// Read address from physical head track and selected side (sidereg)
	int track = fdc[drvreg].track;
	
	if(!disk_safe->get_track(track, sidereg)) {
		return FDC_ST_RECNFND;
	}
	
	// Get current position on track
	int sector_num = disk_safe->sector_num.sd;
	if(sector_num <= 0) {
		disk_safe->sector_size.sd = 0;
		return FDC_ST_RECNFND;
	}
	int position = get_cur_position();
	
	// Handle wraparound
	if(position > disk_safe->am1_position[sector_num - 1]) {
		position -= disk_safe->get_track_size();
	}
	
	// Find first sector after current position
	int first_sector = 0;
	for(int i = 0; i < sector_num; i++) {
		if(position < disk_safe->am1_position[i]) {
			first_sector = i;
			break;
		}
	}
	
	// Get next ID field in rotation order
	for(int i = 0; i < sector_num; i++) {
		int index = (first_sector + i) % sector_num;
		
		if(!disk_safe->get_sector(track, sidereg, index)) {
			continue;
		}
		if(disk_safe->drive_mfm != disk_safe->sector_mfm) {
			continue;
		}
		
		// Found next ID field - set position to start of ID
		fdc[drvreg].next_trans_position = disk_safe->id_position[index] + 1;
		fdc[drvreg].next_am1_position = disk_safe->am1_position[index];
		fdc[drvreg].index = 0;
		
		// Update sector register with track ID from found sector
		secreg = disk_safe->id[0];
		
		return 0;
	}
	
	// No ID field found
	disk_safe->sector_size.sd = 0;
	return FDC_ST_RECNFND;
}

// Type I Commands
void MB8877::cmd_restore()
{
	// Set head load flag
	if(cmdreg & 8) {
		// Set head load
		update_head_flag(drvreg, true);
	}
	
	// Initialize track register to 0xFF to match original behavior
	// X1 IPL may depend on seeing this value count down during seek
	trkreg = 0xff;
	datareg = 0;
	
	// Start restore
	main_state = RESTORE;
	seektrk = 0;
	seekvct = true;
	
	
	// Track 00?
	if(fdc[drvreg].track == 0) {
		// Already at track 0: reset track register to 0
		trkreg = 0;
		status_tmp = S_HLD | S_TR00;
		status = S_BUSY | S_HLD | S_TR00;
		if(cmdreg & 4) {
			uint8_t search_result = search_track();
			if(search_result & FDC_ST_SEEKERR) {
				status_tmp |= S_RNF;
			}
			if(search_result & FDC_ST_CRCERR) {
				status_tmp |= S_CRC;
			}
			double time = (status_tmp & S_RNF)
				? get_usec_to_detect_index_hole(5, true)
				: get_usec_to_next_trans_pos(true);
			register_my_event(EVENT_SEEKEND, time);
		} else {
			// Clear busy flag quickly since we're already at track 0
			register_my_event(EVENT_SEEKEND, 8);
		}
	} else {
		// Start seeking to track 0
		now_seek = true;
		register_seek_event(true);
	}
}

void MB8877::cmd_seek()
{
	// Set head load flag
	if(cmdreg & 8) {
		update_head_flag(drvreg, true);
	}
	
	// Determine target physical track and clamp to drive limit
	DISK* disk_safe = get_disk_safe(drvreg);
	int max_tracks = disk_safe ? disk_safe->get_max_tracks() : 84;
	int cur_trk = fdc[drvreg].track;
	int target = datareg;
	if(max_tracks > 0 && target >= max_tracks) {
		target = max_tracks - 1;
	}
	
	// Start seek and record step direction (false = IN, true = OUT)
	main_state = SEEK;
	seektrk = target;
	if(seektrk > cur_trk) {
		seekvct = false;
	} else if(seektrk < cur_trk) {
		seekvct = true;
	}
	
	// Start seeking
	now_seek = true;
	register_seek_event(true);
}

void MB8877::cmd_step()
{
	// Use previous seek direction
	// seekvct: true = last direction was OUT (towards track 0)
	//          false = last direction was IN (towards center)
	if(seekvct) {
		// Step OUT (towards track 0)
		seektrk = (fdc[drvreg].track > 0) ? (fdc[drvreg].track - 1) : 0;
	} else {
		// Step IN (towards center)
		DISK* disk_safe = get_disk_safe(drvreg);
		int max_tracks = disk_safe ? disk_safe->get_max_tracks() : 84;
		seektrk = fdc[drvreg].track + 1;
		if(max_tracks > 0 && seektrk >= max_tracks) {
			seektrk = max_tracks - 1;
		}
	}
	cmd_step_common();
}

void MB8877::cmd_stepin()
{
	// Step towards center
	DISK* disk_safe = get_disk_safe(drvreg);
	int max_tracks = disk_safe ? disk_safe->get_max_tracks() : 84;
	seektrk = fdc[drvreg].track + 1;
	if(max_tracks > 0 && seektrk >= max_tracks) {
		seektrk = max_tracks - 1;
	}
	seekvct = false;  // false = IN direction (towards center)
	cmd_step_common();
}

void MB8877::cmd_stepout()
{
	// Step towards track 0
	seektrk = (fdc[drvreg].track > 0) ? (fdc[drvreg].track - 1) : 0;
	seekvct = true;   // true = OUT direction (towards track 0)
	cmd_step_common();
}

void MB8877::cmd_step_common()
{
	// Set head load flag
	if(cmdreg & 8) {
		update_head_flag(drvreg, true);
	}
	
	// Start step
	main_state = STEP;
	now_seek = true;
	register_seek_event(true);
}

// Helper function for DRQ event registration
void MB8877::register_drq_event(int bytes)
{
	DISK* disk_safe = get_disk_safe(drvreg);
	double usec = disk_safe ? disk_safe->get_usec_per_bytes(bytes) : (bytes * 32.0);
	if(usec < 1.0) {
		usec = 1.0;
	}
	register_my_event(EVENT_DRQ, usec);
}

// Helper function for lost data event registration  
void MB8877::register_lost_event(int bytes)
{
	DISK* disk_safe = get_disk_safe(drvreg);
	double usec = disk_safe ? disk_safe->get_usec_per_bytes(bytes) : (bytes * 32.0);
	if(usec < 1.0) {
		usec = 1.0;
	}
	register_my_event(EVENT_LOST, usec);
}

// Type II Commands
void MB8877::cmd_readdata(bool first_sector)
{
	
	// Head load
	if(first_sector) {
		// Set head load
		update_head_flag(drvreg, true);
	}
	
	// Start read sector
	main_state = READ_SECTOR;
	status |= S_BUSY;
	fdc[drvreg].index = 0;
	
	// Clear DRQ initially
	set_drq(false);
	
	// Sector search
	sector_changed = false;
	now_search = true;
	
	// Search for sector
	status_tmp = search_sector();
	
	if(status_tmp & S_RNF) {
		// Sector not found - wait 5 index holes
		register_my_event(EVENT_SEARCH, get_usec_to_detect_index_hole(5, false));
	} else if(status_tmp & S_WP) {
		// Write protect error - finish immediately
		register_my_event(EVENT_SEARCH, 10.0);
	} else {
		// Sector found - prepare for data transfer
		double time;
		if(first_sector) {
			time = get_usec_to_start_trans(true);
		} else {
			time = get_usec_to_start_trans(false);
		}
		// Register search complete event
		register_my_event(EVENT_SEARCH, time);
	}
}

void MB8877::cmd_writedata(bool first_sector)
{
	// Write protect check will be done during sector search
	
	// Head load
	if(first_sector) {
		// Set head load
		update_head_flag(drvreg, true);
	}
	
	// Start write sector
	main_state = WRITE_SECTOR;
	status |= S_BUSY;
	fdc[drvreg].index = 0;
	set_drq(false);
	
	// Search sector
	sector_changed = false;
	now_search = true;
	
	// Search for sector
	status_tmp = search_sector();
	
	if(status_tmp & S_RNF) {
		// Sector not found - wait 5 index holes
		register_my_event(EVENT_SEARCH, get_usec_to_detect_index_hole(5, false));
	} else if(status_tmp & S_WP) {
		// Write protect error - finish promptly without issuing DRQ
		register_my_event(EVENT_SEARCH, 10.0);
	} else {
		// Sector found - DRQ and lost-data timeout will start on EVENT_SEARCH completion
		double time;
		if(first_sector) {
			time = get_usec_to_start_trans(true);
		} else {
			time = get_usec_to_start_trans(false);
		}
		register_my_event(EVENT_SEARCH, time);
	}
}

// Type III Commands
void MB8877::cmd_readaddr()
{
	// Set head load
	if((cmdreg & 0xf0) != 0x00) {
		update_head_flag(drvreg, true);
	}
	
	// Start read address on physical track & selected side (sidereg)
	main_state = READ_ID;
	status = S_BUSY;
	status_tmp = 0;
	fdc[drvreg].index = 0;
	set_drq(false);
	
	// Search for next ID field before computing transfer start time
	now_search = true;
	status_tmp = search_addr();
	double time;
	if(status_tmp & S_RNF) {
		// No ID field found (unformatted track or no matching density) - wait 5 revolutions
		time = get_usec_to_detect_index_hole(5, false);
	} else {
		time = get_usec_to_start_trans(true);
	}
	register_my_event(EVENT_SEARCH, time);
}

void MB8877::cmd_readtrack()
{
	// Set head load
	if((cmdreg & 0xf0) != 0x00) {
		update_head_flag(drvreg, true);
	}
	
	// Start read track
	main_state = READ_TRACK;
	status = S_BUSY;
	fdc[drvreg].index = 0;
	
	// Get track
	int track = fdc[drvreg].track;
	int side = sidereg;
	
	DISK* disk_safe = get_disk_safe(drvreg);
	if(!disk_safe || !disk_safe->get_track(track, side)) {
		// No disk or track
		status &= ~S_BUSY;
		main_state = IDLE;
		set_irq(true);
		return;
	}
	
	// Wait for index hole
	now_search = false;
	double time = get_usec_to_detect_index_hole(1, true);
	register_my_event(EVENT_SEARCH, time);
}

void MB8877::cmd_writetrack()
{
	// Check write protect
	DISK* disk_safe = get_disk_safe(drvreg);
	if(!disk_safe) {
		status = S_NRDY;
		main_state = IDLE;
		set_irq(true);
		return;
	}
	if(disk_safe->write_protected) {
		status = S_WP;
		main_state = IDLE;
		set_irq(true);
		return;
	}
	
	// Set head load
	if((cmdreg & 0xf0) != 0x00) {
		update_head_flag(drvreg, true);
	}
	
	// Start write track
	main_state = WRITE_TRACK;
	status = S_BUSY;
	fdc[drvreg].index = 0;
	fdc[drvreg].id_written = false;
	fdc[drvreg].sector_found = false;
	
	// Get track
	// int track = fdc[drvreg].track;  // Currently unused
	int side = sidereg;
	
	// Format track (mock implementation)
	DISK* disk_format_check = get_disk_safe(drvreg);
	if(disk_format_check) {
		// disk_format_check->format_track(track, side); // Not available in mock
	}
	fdc[drvreg].side = side;
	
	// Wait for index hole
	now_search = false;
	double time = get_usec_to_detect_index_hole(1, true);
	
	// Data request after index hole
	time += 100; // Small delay
	register_my_event(EVENT_SEARCH, time);
}

#ifdef HAS_MB89311
void MB8877::cmd_format()
{
	// MB89311 enhanced format command
	#ifdef _FDC_DEBUG_LOG
		this->out_debug_log(_T("FDC\tMB89311 FORMAT: mode=%d use_params=%d\n"), mb89311_format_mode, mb89311_use_params);
	#endif
	
	cmdtype = TYPE_III;
	main_state = WRITE_TRACK;
	status = S_BUSY;
	status_tmp = 0;
	
	// Check write protect
	DISK* disk_format = get_disk_safe(drvreg);
	if(!disk_format || !disk_format->inserted || disk_format->write_protected) {
		status = (disk_format && disk_format->write_protected ? S_WP : 0);
		main_state = IDLE;
		set_irq(true);
		return;
	}
	
	// Initialize format parameters
	fdc[drvreg].index = 0;
	fdc[drvreg].id_written = false;
	fdc[drvreg].sector_found = false;
	fdc[drvreg].sector_length = 0;
	fdc[drvreg].sector_index = 0;
	
	// Apply MB89311 specific format settings
	if(mb89311_format_mode) {
		// Use extended format options
		if(mb89311_use_params) {
			// Apply stored parameters to format operation
			// param[0]: gap length between sectors
			// param[1]: gap length after index
			// param[2]: sector size code
			// param[3]: number of sectors
			if(mb89311_params[2] != 0) {
				// Override sector size
				fdc[drvreg].sector_length = 128 << (mb89311_params[2] & 0x03);
			}
		}
	}
	
	// Set up DRQ for format data
	set_drq(true);
	register_lost_event(3);
	
	// Start format after head load delay
	double time = (cmdreg & 4) ? get_head_load_delay() : 1;
	register_my_event(EVENT_SEARCH, time);
}
#endif

// Timing helper functions
int MB8877::get_cur_position()
{
	// Get disk safely
	DISK* disk_safe = get_disk_safe(drvreg);
	if (!disk_safe || !disk_safe->inserted) {
		return 0;
	}
	
	// Get elapsed time since last position update
	double elapsed_usec = get_passed_usec(fdc[drvreg].prev_clock);
	int elapsed_bytes = disk_safe->get_bytes_per_usec(elapsed_usec);
	
	// Calculate new position (with wraparound)
	int track_size = disk_safe->get_track_size();
	if (track_size == 0) {
		return 0;
	}
	
	return (fdc[drvreg].cur_position + elapsed_bytes) % track_size;
}

double MB8877::get_usec_to_start_trans(bool first_sector)
{
	DISK* disk_safe = get_disk_safe(drvreg);
	if (!disk_safe) {
		return 1000.0; // Return safe default if disk not available
	}
	
	// Calculate time to start data transfer based on sector position
	double time = get_usec_to_next_trans_pos(first_sector && ((cmdreg & 4) != 0));
	
#ifdef MB8877_DELAY_AFTER_SEEK
	// Wait 60ms to start read/write after seek is finished
	if (first_sector && time < MB8877_DELAY_AFTER_SEEK - get_passed_usec(seekend_clock)) {
		time += disk_safe->get_usec_per_track();
	}
#endif
	return time;
}

double MB8877::get_usec_to_next_trans_pos(bool delay)
{
	DISK* disk_safe = get_disk_safe(drvreg);
	if (!disk_safe) {
		return 1000.0; // Return safe default if disk not available
	}
	
	// Calculate time to next transfer position based on current position
	if (!disk_safe->inserted) {
		return 50000.0; // Default delay if no disk
	}
	
	int position = get_cur_position();
	
	// Handle invalid format tracks
	if (disk_safe->invalid_format) {
		return 50000.0;
	}
	
	// When accurate rotational timing is disabled (default config), avoid full-revolution wait stalls
	if (!disk_safe->correct_timing()) {
		double time = disk_safe->get_usec_per_bytes(100);
		if (delay) {
			double delay_after_hld = (disk_safe->drive_type == DRIVE_TYPE_2HD) ? 15000.0 : 30000.0;
			time += delay_after_hld;
		}
		return time;
	}
	
	// Handle head load delay
	if (delay) {
		// DELAY_AFTER_HLD depends on drive type
		double delay_after_hld = (disk_safe->drive_type == DRIVE_TYPE_2HD) ? 15000.0 : 30000.0;
		position = (position + disk_safe->get_bytes_per_usec(delay_after_hld)) % disk_safe->get_track_size();
	}
	
	// Calculate bytes to next transfer position
	int bytes = fdc[drvreg].next_trans_position - position;
	if (fdc[drvreg].next_am1_position < position || bytes < 0) {
		bytes += disk_safe->get_track_size();
	}
	
	// Convert bytes to microseconds
	double time = disk_safe->get_usec_per_bytes(bytes);
	if (delay) {
		double delay_after_hld = (disk_safe->drive_type == DRIVE_TYPE_2HD) ? 15000.0 : 30000.0;
		time += delay_after_hld;
	}
	
	return time;
}

double MB8877::get_usec_to_detect_index_hole(int count, bool delay)
{
	DISK* disk_safe = get_disk_safe(drvreg);
	if (!disk_safe) {
		return 1000.0; // Return safe default if disk not available
	}
	
	// Calculate time to detect index hole based on current position
	if (!disk_safe->inserted) {
		// No disk - use standard rotation time
		double revolution_time = 200000.0; // 200ms per revolution at 300 RPM
		return delay ? (revolution_time * count + 1000.0) : (revolution_time * count);
	}
	
	int position = get_cur_position();
	
	// Handle head load delay
	if (delay) {
		double delay_after_hld = (disk_safe->drive_type == DRIVE_TYPE_2HD) ? 15000.0 : 30000.0;
		position = (position + disk_safe->get_bytes_per_usec(delay_after_hld)) % disk_safe->get_track_size();
	}
	
	// Calculate bytes to index hole(s)
	int track_size = disk_safe->get_track_size();
	int bytes = track_size * count - position;
	if (bytes < 0) {
		bytes += track_size;
	}
	
	// Convert bytes to microseconds
	double time = disk_safe->get_usec_per_bytes(bytes);
	if (delay) {
		double delay_after_hld = (disk_safe->drive_type == DRIVE_TYPE_2HD) ? 15000.0 : 30000.0;
		time += delay_after_hld;
	}
	
	return time;
}

uint32_t MB8877::get_intr_ack()
{
	// Return current IRQ status (non-zero if IRQ is active)
	// Note: This function should NOT clear the IRQ - that's done by reading status register
	return irq_active ? 0xff : 0;
}

double MB8877::get_head_load_delay()
{
	DISK* disk_safe = get_disk_safe(drvreg);
	if (!disk_safe) {
		return 1000.0; // Return safe default if disk not available
	}
	
	// Return head load delay time based on drive type
	// 2HD: 15ms (15000.0 microseconds)
	// 2DD: 30ms (30000.0 microseconds)
	if(disk_safe->drive_type == DRIVE_TYPE_2HD) {
		return 15000.0;  // 15ms for 2HD
	} else {
		return 30000.0;  // 30ms for 2DD
	}
}

#endif // defined(_MB8877_COMPAT)
