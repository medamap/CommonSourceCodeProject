/*
	SHARP X1 Emulator 'eX1'
	SHARP X1twin Emulator 'eX1twin'
	SHARP X1turbo Emulator 'eX1turbo'
	SHARP X1turboZ Emulator 'eX1turboZ'

	Author : Takeda.Toshiya
	Date   : 2009.03.14-

	[ display ]
*/

#ifndef _DISPLAY_H_
#define _DISPLAY_H_

#include "../vm.h"
#include "../../emu.h"
#include "../device.h"

#define SIG_DISPLAY_VBLANK		0
#define SIG_DISPLAY_COLUMN40		1
#define SIG_DISPLAY_DETECT_VBLANK	2
#define SIG_DISPLAY_DISP		3

class HD46505;

class DISPLAY : public DEVICE
{
private:
#ifdef _X1TURBO_FEATURE
	DEVICE *d_cpu;
#endif
	HD46505 *d_crtc;
	uint8_t* regs;
	uint8_t vram_t[0x800];
	uint8_t vram_a[0x800];
#ifdef _X1TURBO_FEATURE
	uint8_t vram_k[0x800];
#endif
	uint8_t* vram_ptr;
	uint8_t pcg_b[256][8];
	uint8_t pcg_r[256][8];
	uint8_t pcg_g[256][8];
#ifdef _X1TURBO_FEATURE
	uint8_t gaiji_b[128][16];
	uint8_t gaiji_r[128][16];
	uint8_t gaiji_g[128][16];
#endif
	uint8_t font[0x800];
	uint8_t kanji[0x4bc00];
	
	uint8_t cur_code, cur_line;
	
	int kaddr, kofs, kflag;
	uint8_t* kanji_ptr;
	
	uint8_t pal[3];
	uint8_t priority, pri[8][8];	// pri[cg][txt]
	
	bool column40;
#ifdef _X1TURBO_FEATURE
	uint8_t mode1, mode2;
	bool hireso;
#endif
#ifdef _X1TURBOZ
	uint8_t zmode1;
	uint8_t zpriority;
	uint8_t zadjust;
	uint8_t zmosaic;
	uint8_t zchromakey;
	uint8_t zscroll;
	uint8_t zmode2;
	uint8_t ztpal[8];
	struct {
		uint8_t b, r, g;
	} zpal[4096];
	int zpal_num;
#endif
	
#ifdef _X1TURBO_FEATURE
	uint8_t text[400][640];
	uint8_t cg[400][640];
	uint8_t pri_line[400][8][8];
#else
	uint8_t text[200][640+8];
	uint8_t cg[200][640];
	uint8_t pri_line[200][8][8];
#endif
#ifdef _X1TURBOZ
	uint16_t zcg[2][400][640];
	bool aen_line[400];
	scrntype_t zpalette_tmp[8+8+4096];
	bool zpalette_changed;
	scrntype_t zpalette_pc[8+8+4096];	// 0-7:text, 8-15:cg, 16-:4096cg
#endif
	scrntype_t palette_pc[8+8];		// 0-7:text, 8-15:cg
	bool prev_vert_double;
	int raster, cblink;
	
	int ch_height; // HD46505
	int hz_total, hz_disp, vt_disp, vt_ofs;
	int st_addr;
	uint32_t vblank_clock;
	int cur_vline;
	bool cur_blank;
	
	void update_crtc();
	void update_pal();
	uint8_t get_cur_font(uint32_t addr);
	void get_cur_pcg(uint32_t addr);
	void get_cur_code_line();
	
	void draw_line(int v);
	void draw_text(int y);
	void draw_cg(int line, int plane);
	
#ifdef _X1TURBOZ
	int get_zpal_num(uint32_t addr, uint32_t data);
	void update_zpalette();
	scrntype_t get_zpriority(uint8_t text, uint16_t cg0, uint16_t cg1);
#endif
	
	// kanji rom (from X1EMU by KM)
	void write_kanji(uint32_t addr, uint32_t data);
	uint32_t read_kanji(uint32_t addr);
	
	uint16_t jis2adr_x1(uint16_t jis);
	uint32_t adr2knj_x1(uint16_t adr);
#ifdef _X1TURBO_FEATURE
	uint32_t adr2knj_x1t(uint16_t adr);
#endif
	uint32_t jis2knj(uint16_t jis);
	uint16_t jis2sjis(uint16_t jis);

	static raw_transfer_status_t raw_read(void* owner, uint32_t cookie, uint64_t offset, uint8_t* dst, size_t size)
	{
		DISPLAY* self = (DISPLAY*)owner;
		const uint8_t* source = NULL;
		uint8_t fields[15];
		switch(cookie) {
		case 0: source=self->vram_a; break; case 1: source=self->vram_t; break;
#ifdef _X1TURBO_FEATURE
		case 2: source=self->vram_k; break;
#endif
		case 3: source=&self->pcg_b[0][0]; break; case 4: source=&self->pcg_r[0][0]; break; case 5: source=&self->pcg_g[0][0]; break;
#ifdef _X1TURBO_FEATURE
		case 6: source=&self->gaiji_b[0][0]; break; case 7: source=&self->gaiji_r[0][0]; break; case 8: source=&self->gaiji_g[0][0]; break;
#endif
		case 9: source=self->font; break; case 10: source=self->kanji; break;
		case 11:
			fields[0]=self->pal[0]; fields[1]=self->pal[1]; fields[2]=self->pal[2]; fields[3]=self->priority; fields[4]=self->column40 ? 1 : 0;
#ifdef _X1TURBO_FEATURE
			fields[5]=self->mode1; fields[6]=self->mode2; fields[7]=self->hireso ? 1 : 0;
#endif
#ifdef _X1TURBOZ
			fields[8]=self->zmode1; fields[9]=self->zpriority; fields[10]=self->zadjust; fields[11]=self->zmosaic;
			fields[12]=self->zchromakey; fields[13]=self->zscroll; fields[14]=self->zmode2;
#endif
			source=fields; break;
		case 12: fields[0]=self->column40 ? 1 : 0; source=fields; break;
		default: return RAW_TRANSFER_INTERNAL_ERROR;
		}
		if(size != 0) memcpy(dst, source + (size_t)offset, size);
		return RAW_TRANSFER_OK;
	}
	static raw_transfer_status_t raw_validate(void*, uint32_t cookie, uint64_t offset, const uint8_t* src, size_t size)
	{
		if(cookie == 12 && (offset != 0 || size != 1 || src == NULL || src[0] > 1)) return RAW_TRANSFER_INVALID_VALUE;
		return RAW_TRANSFER_OK;
	}
	static raw_transfer_status_t raw_write(void* owner, uint32_t cookie, uint64_t offset, const uint8_t* src, size_t size, uint64_t* changed)
	{
		DISPLAY* self=(DISPLAY*)owner; uint8_t* target=NULL;
		if(cookie == 12) {
			const bool before=self->column40;
			// Use the same DISPLAY signal path driven by PIO port-C bit 6.
			self->write_signal(SIG_DISPLAY_COLUMN40, src[0] ? 0x40 : 0x00, 0x40);
			*changed=(before != self->column40) ? 1 : 0;
			return RAW_TRANSFER_OK;
		}
		switch(cookie) { case 0: target=self->vram_a; break; case 1: target=self->vram_t; break;
#ifdef _X1TURBO_FEATURE
		case 2: target=self->vram_k; break;
#endif
		case 3: target=&self->pcg_b[0][0]; break; case 4: target=&self->pcg_r[0][0]; break; case 5: target=&self->pcg_g[0][0]; break;
		default: return RAW_TRANSFER_INTERNAL_ERROR; }
		*changed=0;
		for(size_t i=0; i<size; i++) { size_t index=(size_t)offset+i; if(target[index]!=src[i]) (*changed)++; target[index]=src[i];
#ifdef _X1TURBO_FEATURE
			if(cookie>=3 && cookie<=5) { size_t code=index>>3, line=index&7; uint8_t* gaiji=cookie==3?&self->gaiji_b[0][0]:(cookie==4?&self->gaiji_r[0][0]:&self->gaiji_g[0][0]); gaiji[(code>>1)*16+(line<<1)+(code&1)]=src[i]; }
#endif
		}
		return RAW_TRANSFER_OK;
	}
	
public:
	DISPLAY(VM_TEMPLATE* parent_vm, EMU* parent_emu) : DEVICE(parent_vm, parent_emu)
	{
		set_device_name(_T("Display"));
	}
	~DISPLAY() {}
	void register_raw_catalog()
	{
		raw_region_metadata_t m;
		init_raw_region_metadata(&m,"attribute_vram","Attribute VRAM","Display","attribute_vram","text_attribute","raw_bytes",sizeof(vram_a),1,sizeof(vram_a),true,RAW_ATOMICITY_RANGE,RAW_WRITE_STORAGE,"always for X1 family"); register_raw_region("attribute_vram",m,0,raw_read,raw_validate,raw_write,vram_a);
		init_raw_region_metadata(&m,"text_vram","Text VRAM","Display","text_vram","text_code","raw_bytes",sizeof(vram_t),1,sizeof(vram_t),true,RAW_ATOMICITY_RANGE,RAW_WRITE_STORAGE,"always for X1 family"); register_raw_region("text_vram",m,1,raw_read,raw_validate,raw_write,vram_t);
#ifdef _X1TURBO_FEATURE
		init_raw_region_metadata(&m,"kanji_vram","Kanji VRAM","Display","kanji_vram","text_code","raw_bytes",sizeof(vram_k),1,sizeof(vram_k),true,RAW_ATOMICITY_RANGE,RAW_WRITE_STORAGE,"X1turbo and X1turboZ only"); register_raw_region("kanji_vram",m,2,raw_read,raw_validate,raw_write,vram_k);
#endif
		const char* ps[3]={"pcg.blue","pcg.red","pcg.green"}; const char* pn[3]={"PCG Blue","PCG Red","PCG Green"};
		for(int i=0;i<3;i++){init_raw_region_metadata(&m,ps[i],pn[i],"Display","pcg","glyph_bitmap","raw_bytes",0x800,1,0x800,true,RAW_ATOMICITY_RANGE,RAW_WRITE_DEVICE_REGISTER,"always for X1 family"); register_raw_region(ps[i],m,3+i,raw_read,raw_validate,raw_write);}
#ifdef _X1TURBO_FEATURE
		const char* gs[3]={"gaiji.blue","gaiji.red","gaiji.green"}; const char* gn[3]={"Gaiji Blue","Gaiji Red","Gaiji Green"};
		for(int i=0;i<3;i++){init_raw_region_metadata(&m,gs[i],gn[i],"Display","gaiji","glyph_bitmap","raw_bytes",0x800,1,0x800,false,RAW_ATOMICITY_READ_ONLY,RAW_WRITE_NONE,"X1turbo and X1turboZ only; derived from PCG writes"); register_raw_region(gs[i],m,6+i,raw_read);}
#endif
		init_raw_region_metadata(&m,"cgrom.ank8","ANK 8x8 CGROM","Display","rom","font","raw_bytes",sizeof(font),1,sizeof(font),false,RAW_ATOMICITY_READ_ONLY,RAW_WRITE_NONE,"always for X1 family"); register_raw_region("cgrom.ank8",m,9,raw_read);
		init_raw_region_metadata(&m,"cgrom.kanji","Kanji CGROM","Display","rom","font","raw_bytes",sizeof(kanji),1,sizeof(kanji),false,RAW_ATOMICITY_READ_ONLY,RAW_WRITE_NONE,"always for X1 family"); register_raw_region("cgrom.kanji",m,10,raw_read);
		uint64_t n=5;
#ifdef _X1TURBO_FEATURE
		n=8;
#endif
#ifdef _X1TURBOZ
		n=15;
#endif
		init_raw_region_metadata(&m,"registers","Display Registers","Display","registers","display_control","canonical_fields/x1-display-v1",n,1,(uint32_t)n,false,RAW_ATOMICITY_READ_ONLY,RAW_WRITE_NONE,"always for X1 family; variant fields are conditional");
		add_raw_field(&m,"palette.blue",0,1,false,0xff); add_raw_field(&m,"palette.red",1,1,false,0xff); add_raw_field(&m,"palette.green",2,1,false,0xff); add_raw_field(&m,"priority",3,1,false,0xff); add_raw_field(&m,"column40",4,1,false,1);
#ifdef _X1TURBO_FEATURE
		add_raw_field(&m,"mode1",5,1,false,0xff); add_raw_field(&m,"mode2",6,1,false,0xff); add_raw_field(&m,"hireso",7,1,false,1);
#endif
#ifdef _X1TURBOZ
		add_raw_field(&m,"zmode1",8,1,false,0xff); add_raw_field(&m,"zpriority",9,1,false,0xff); add_raw_field(&m,"zadjust",10,1,false,0xff); add_raw_field(&m,"zmosaic",11,1,false,0xff); add_raw_field(&m,"zchromakey",12,1,false,0xff); add_raw_field(&m,"zscroll",13,1,false,0xff); add_raw_field(&m,"zmode2",14,1,false,0xff);
#endif
		register_raw_region("registers",m,11,raw_read);
		init_raw_region_metadata(&m,"mode_control","Display 40/80 Column Mode","Display","mode_control","display_mode","canonical_fields/x1-display-mode-control-v1",1,1,1,true,RAW_ATOMICITY_WHOLE_REQUEST,RAW_WRITE_DEVICE_REGISTER,"always for X1 family; 0=80-column, 1=40-column");
		add_raw_field(&m,"column40",0,1,true,1);
		register_raw_region("mode_control",m,12,raw_read,raw_validate,raw_write);
	}
	
	// common functions
	void initialize();
	void reset();
	void write_io8(uint32_t addr, uint32_t data);
	uint32_t read_io8(uint32_t addr);
	void write_signal(int id, uint32_t data, uint32_t mask);
	void event_frame();
	void event_vline(int v, int clock);
#ifdef _X1TURBO_FEATURE
	void event_callback(int event_id, int err);
#endif
	bool process_state(FILEIO* state_fio, bool loading);
	
	// unique functions
#ifdef _X1TURBO_FEATURE
	void set_context_cpu(DEVICE* device)
	{
		d_cpu = device;
	}
#endif
	void set_context_crtc(HD46505* device)
	{
		d_crtc = device;
	}
	void set_vram_ptr(uint8_t* ptr)
	{
		vram_ptr = ptr;
	}
	void set_regs_ptr(uint8_t* ptr)
	{
		regs = ptr;
	}
	void draw_screen();
};

#endif

