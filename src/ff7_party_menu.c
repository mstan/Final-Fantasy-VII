#include "ff7_party_menu.h"
#include "ff7_party_game.h"
#include "cpu_state.h"
#include "mod_plugins.h"
#include "gpu.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Original NTSC-U menus, independently inspected on all three owner discs.
 * Instruction hooks do not call guest functions: branch/load delay state is
 * still live. Every hook has a thirteen-word original-code context guard.
 */
enum Menu { MENU_FORMMENU, MENU_EQIPMENU, MENU_STATMENU, MENU_ITEMMENU, MENU_MGICMENU };
enum Action { OFFSET, ALIAS, PORTRAIT, PORTRAIT_ALIAS, DRAW, PHS_READY,
              PHS_SWAP, ELIGIBILITY, LIST_BASE, LIST_CLEAR, LIST_FILL, LIST_APPEND,
              ITEM_LIMIT_MESSAGE, WEAPON_NAME, WEAPON_NAME_SELECTED,
              /* Story actions stay last: apply_site treats >= STORY_SCAN_RECORD
               * as one guarded transaction. */
              STORY_SCAN_RECORD, STORY_REMOVE_RECORD,
              STORY_MASK, STORY_MORE, STORY_RETURN_RECORD, STORY_RETURN_MASK,
              STORY_RETURN_NEXT };
typedef struct { uint32_t pc; enum Menu menu; enum Action action; unsigned reg;
                 uint32_t words[13]; } MenuSite;
static const MenuSite s_sites[] = {
#include "ff7_party_menu_sites.inc"
};

enum { EXTRA_CAPACITY = 16, STORAGE_SIZE = 4096,
       FLAG = 0, ALIAS_WORD = 4, PORTRAIT_WORD = 68, EXCHANGE = 144,
       PORTRAIT_EXTENTS = 176,
       ITEM_NOTICE = 200,
       /* One FF7-text weapon-name buffer per catalog slot (32 bytes each). */
       WEAPON_NAMES = 256, WEAPON_NAME_BYTES = 32,
       BANK_CELL = 16, BANK_BASE = 0xF700, PORTRAIT_SIZE = 48,
       PORTRAIT_PIXELS = 2304, RING_TRIANGLES = 64, PACKET_BYTES = 40 };
static const uint32_t NATIVE = 0x8009c738u, ACTIVE = 0x8009cbdcu;
static const uint32_t ALIAS_TABLE = 0x800491d0u, RESERVE = 0x801d3424u;
/* EQIPMENU Materia screen: selected member (alias value, i.e. the guest) and
 * the record base it indexes, stored by the stock code at 801D6CFC+. */
static const uint32_t SELECTED_GUEST = 0x801d8b0cu, SELECTED_BASE = 0x801df6c0u;
static const uint32_t OT_POINTER = 0x80062fc4u; /* stock AddPrim ordering table */
static uint32_t s_storage, s_ring, s_ring_pos;
/* Host cache of each profile's validated portrait TIM, keyed by the profile's
 * stable catalog slot (never roster position: a restored save may order its
 * members differently). Dropped on init and on every state restore. */
static uint8_t s_tim[EXTRA_CAPACITY][FF7_PARTY_PORTRAIT_BYTES];
static uint8_t s_tim_state[EXTRA_CAPACITY]; /* 0 unknown, 1 valid, 2 rejected */
static unsigned extra_count(void) {
    unsigned count=ff7_party_game_extra_count();
    return count<EXTRA_CAPACITY ? count : EXTRA_CAPACITY;
}
static const uint8_t* tim_of_slot(unsigned k) {
    if (k>=EXTRA_CAPACITY) return NULL;
    if (!s_tim_state[k]) {
        const FF7PartyProfile* p=ff7_party_game_profile_at(k);
        s_tim_state[k]=p && ff7_party_game_portrait_tim(p,s_tim[k]) ? 1 : 2;
        if (s_tim_state[k]==2) psx_mod_counter_add("ff7.party_menu.portrait_reject",1);
    }
    return s_tim_state[k]==1 ? s_tim[k] : NULL;
}
static int slot_of_guest(uint8_t guest) {
    return ff7_party_game_is_extra(guest) ?
        ff7_party_game_profile_slot(ff7_party_game_profile(guest)) : -1;
}
static const uint8_t* tim_of_guest(uint8_t guest) {
    int k=slot_of_guest(guest);
    return k<0 ? NULL : tim_of_slot((unsigned)k);
}
/* Portrait cell id the stock menu code carries in its cell register: natives
 * and native-presenting extras keep cells 0..8; every extra with its own
 * portrait gets the virtual cell BANK_CELL+catalog slot, drawn from a texture bank
 * (never from VRAM). -1 = no portrait available (not offered in PHS). */
static int portrait_cell(uint8_t guest) {
    unsigned presentation=ff7_party_game_presentation(guest);
    if (presentation<9) return (int)presentation;
    if (!ff7_party_game_is_extra(guest)) return -1;
    int k=slot_of_guest(guest);
    return k>=0 && tim_of_slot((unsigned)k) ? (int)(BANK_CELL+k) : -1;
}

static int matches(const MenuSite* site) {
    for (unsigned i=0; i<13; ++i)
        if (psx_mod_read_word(site->pc-24+4*i)!=site->words[i]) return 0;
    return 1;
}

/* Same synchronous GP0 image transfer used by the runtime's PsyQ service, but
 * sourced from host TIM bytes (that service only accepts main RAM). Used only
 * for the stock party-slot portrait VRAM, which the original code owns and
 * rewrites on every slot load; no other VRAM is ever touched. */
static void upload(unsigned x, unsigned y, unsigned w, unsigned h, const uint8_t* bytes) {
    gpu_write_gp1(0x04000000u);
    gpu_write_gp0(0x01000000u);
    gpu_write_gp0(0xa0000000u);
    gpu_write_gp0(x|(y<<16));
    gpu_write_gp0(w|(h<<16));
    for (unsigned i=0; i<w*h/2; ++i) {
        const uint8_t* p=bytes+4*i;
        gpu_write_gp0((uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24));
    }
    gpu_write_gp1(0x04000002u);
}

/* Retained texture bank per extra: the portrait as 48x48 16-bit direct colour
 * (the TIM's own CLUT applied; a CLUT entry of 0x0000 stays transparent exactly
 * as in the stock indexed draw). Banks live outside PS1 VRAM, are immutable and
 * not savestated; the resolver rebuilds one on demand. */
static int define_bank(unsigned e) {
    const uint8_t* tim=tim_of_slot(e);
    uint16_t pixels[PORTRAIT_PIXELS];
    if (!tim) return 0;
    for (unsigned i=0;i<PORTRAIT_PIXELS;++i) {
        const uint8_t* c=tim+20+2*tim[544+i];
        pixels[i]=(uint16_t)(c[0]|c[1]<<8);
    }
    return psx_mod_define_texture_bank((uint16_t)(BANK_BASE+e),PORTRAIT_SIZE,PORTRAIT_SIZE,pixels);
}
static int resolve_bank(uint16_t id) {
    return id>=BANK_BASE && id<BANK_BASE+EXTRA_CAPACITY && define_bank((unsigned)(id-BANK_BASE));
}
static uint32_t vertex(int x,int y) { return ((uint32_t)y<<16)|((uint32_t)x&0xffffu); }
static void emit_triangle(uint32_t ot,uint16_t bank,const int xy[6],const unsigned uv[6]) {
    uint32_t p=s_ring+PACKET_BYTES*(s_ring_pos++%RING_TRIANGLES);
    /* GT3, raw texture (code 0x35), 15-bit direct tpage, bank id in C1/C2's
     * spare high bytes. Linked at the stock draw's position in its OT. */
    uint32_t head=psx_mod_read_word(ot);
    psx_mod_write_word(p,(9u<<24)|(head&0xffffffu));
    psx_mod_write_word(p+4,0x35808080u);
    psx_mod_write_word(p+8,vertex(xy[0],xy[1]));
    psx_mod_write_word(p+12,uv[1]<<8|uv[0]);
    psx_mod_write_word(p+16,0x00808080u|((uint32_t)(bank&0xffu)<<24));
    psx_mod_write_word(p+20,vertex(xy[2],xy[3]));
    psx_mod_write_word(p+24,(0x0100u<<16)|(uv[3]<<8)|uv[2]);
    psx_mod_write_word(p+28,0x00808080u|((uint32_t)(bank>>8)<<24));
    psx_mod_write_word(p+32,vertex(xy[4],xy[5]));
    psx_mod_write_word(p+36,(uv[5]<<8)|uv[4]);
    psx_mod_write_word(ot,(head&0xff000000u)|(p&0xffffffu));
}
/* regs = CPU GPRs at the JAL into the stock sprite routine: a0/a1 x,y, a2/a3
 * w,h. Draws the extra's portrait as two bank-sampling GT3 triangles in the
 * same OT position and zeroes the stock sprite's size, so it adds nothing. */
int ff7_party_menu_draw_portrait(int cell, uint32_t* regs) {
    if (!s_storage || !s_ring || !regs || cell<BANK_CELL || cell>=BANK_CELL+EXTRA_CAPACITY) return 0;
    unsigned e=(unsigned)(cell-BANK_CELL);
    int x0=(int16_t)regs[4], y0=(int16_t)regs[5];
    int x1=x0+(int)regs[6], y1=y0+(int)regs[7];
    regs[6]=regs[7]=0;
    if (x1==x0 || y1==y0) return 1;
    if (!psx_mod_texture_banks_supported()) {
        psx_mod_counter_add("ff7.party_menu.bank_unsupported",1);
        return 1;
    }
    if (!define_bank(e)) { psx_mod_counter_add("ff7.party_menu.bank_reject",1); return 1; }
    const uint16_t bank=(uint16_t)(BANK_BASE+e);
    const uint32_t ot=psx_mod_read_word(OT_POINTER);
    const int a[6]={x0,y0,x1,y0,x0,y1}, b[6]={x1,y0,x1,y1,x0,y1};
    const unsigned ua[6]={0,0,PORTRAIT_SIZE-1,0,0,PORTRAIT_SIZE-1};
    const unsigned ub[6]={PORTRAIT_SIZE-1,0,PORTRAIT_SIZE-1,PORTRAIT_SIZE-1,0,PORTRAIT_SIZE-1};
    emit_triangle(ot,bank,a,ua);
    emit_triangle(ot,bank,b,ub);
    return 1;
}
/* Main menu / Status / Equip / Magic / Item / Limit / Materia / results draw
 * the three party-slot portraits that stock 80025ED4 copies from the atlas to
 * (960,312+48*slot) and CLUT (256,493+slot): VRAM the original code owns and
 * rewrites on every slot load. Extras with their own portrait are written there
 * directly (so the stock copy is skipped); no atlas cell or other VRAM is used. */
int ff7_party_menu_slot_portrait(uint8_t guest, unsigned party_slot) {
    if(!s_storage || party_slot>=3 || !ff7_party_game_is_extra(guest))return -2;
    if(ff7_party_game_presentation(guest)<9)return (int)ff7_party_game_presentation(guest);
    const uint8_t* tim=tim_of_guest(guest);
    if(!tim){psx_mod_counter_add("ff7.party_menu.slot_portrait_missing",1);return -2;}
    upload(960,312+48*party_slot,24,48,tim+544);
    upload(256,493+party_slot,256,1,tim+20);
    return -1;
}
int ff7_party_menu_prepare_portrait(uint8_t guest) {
    if(!s_storage || !ff7_party_game_is_extra(guest))return -1;
    return portrait_cell(guest);
}
uint32_t ff7_party_menu_portrait_extent(uint8_t guest,unsigned slot) {
    if(!s_storage || slot>=3 || !ff7_party_game_is_extra(guest) ||
       ff7_party_game_presentation(guest)<9)return 0;
    const FF7PartyProfile* p=ff7_party_game_profile(guest);
    uint32_t lba,size;
    if(!p || !tim_of_guest(guest) ||
       !ff7_party_game_portrait_extent(p,&lba,&size) || size!=FF7_PARTY_PORTRAIT_BYTES){
        psx_mod_counter_add("ff7.party_menu.portrait_extent_reject",1);return 0;
    }
    uint32_t extent=s_storage+PORTRAIT_EXTENTS+slot*8;
    psx_mod_write_word(extent,lba);psx_mod_write_word(extent+4,(size+2047u)&~2047u);
    return extent;
}
static void append_reserve(void) {
    for (unsigned e=0;e<extra_count();++e) {
        uint8_t guest=ff7_party_game_extra_guest(e);
        int present=0, cell=portrait_cell(guest);
        if (!ff7_party_game_record(guest) || cell<0) continue;
        for (unsigned i=0;i<3;++i) present|=psx_mod_read_byte(ACTIVE+i)==guest;
        for (unsigned i=0;i<9;++i) present|=psx_mod_read_byte(RESERVE+i)==guest;
        if (present) continue;
        for (unsigned i=0;i<9;++i) if (psx_mod_read_byte(RESERVE+i)==255) {
            psx_mod_write_byte(RESERVE+i,guest);
            psx_mod_counter_add("ff7.party_menu.phs_append",1);
            present=1;
            break;
        }
        if (!present) psx_mod_counter_add("ff7.party_menu.phs_capacity_reject",1);
    }
}

/* Guest address of the FF7-text weapon name of an extra whose profile names
 * its weapon, else 0 (natives, NULL weapon_name, unknown guests). Rewritten on
 * every use into the profile's catalog-slot buffer, so it is guest-owned and
 * rewinds with snapshots; the item and KERNEL text are never changed. */
uint32_t ff7_party_menu_weapon_name(uint8_t guest) {
    if (!s_storage || !ff7_party_game_is_extra(guest)) return 0;
    const FF7PartyProfile* p=ff7_party_game_profile(guest);
    int k=slot_of_guest(guest);
    if (!p || !p->weapon_name || k<0 || k>=EXTRA_CAPACITY) return 0;
    uint32_t text=s_storage+WEAPON_NAMES+(uint32_t)k*WEAPON_NAME_BYTES;
    unsigned n=0;
    for (;p->weapon_name[n];++n) {
        unsigned char c=(unsigned char)p->weapon_name[n];
        /* Registration validated the profile; still never emit past the
         * buffer or a non-printable code. */
        if (n>=FF7_PARTY_WEAPON_NAME_CHARS || c<0x20 || c>0x7e) {
            psx_mod_counter_add("ff7.party_menu.weapon_name_reject",1);
            return 0;
        }
        psx_mod_write_byte(text+n,(uint8_t)(c-0x20));
    }
    if (!n) return 0;
    psx_mod_write_byte(text+n,0xff);
    return text;
}
static uint8_t guest_of_record(uint32_t record) {
    for (unsigned e=0;e<extra_count();++e) {
        uint8_t guest=ff7_party_game_extra_guest(e);
        if (record && ff7_party_game_record(guest)==record) return guest;
    }
    return FF7_PARTY_GUEST_EMPTY;
}
static uint32_t story_record(unsigned extra) {
    if(extra>=extra_count())return 0;
    uint32_t p=ff7_party_game_record(ff7_party_game_extra_guest(extra));
    return (p&3u)?0:p;
}
static void apply_site(struct CPUState* cpu, const MenuSite* site) {
    if(site->action>=STORY_SCAN_RECORD){
        /* Bounds and pointer routing are one transaction: never extend a
         * native loop if a neighboring required adapter cannot match. */
        for(size_t i=0;i<sizeof s_sites/sizeof s_sites[0];++i)
            if(s_sites[i].action>=STORY_SCAN_RECORD && !matches(&s_sites[i]))return;
    }
    switch (site->action) {
    case OFFSET:
        /* Before SLL r,r,2, r==33*guest identifies this record arithmetic.
         * The replacement is an unsigned modulo-2^32 base-relative offset;
         * the unchanged following ADDU produces the expansion record address.
         * Keeping the original base is essential: materia exchange uses it
         * for native characters and Sephiroth within the same frame.
         */
        for (unsigned e=0;e<extra_count();++e) {
            uint8_t guest=ff7_party_game_extra_guest(e);
            uint32_t record=ff7_party_game_record(guest);
            if (record && !(record&3u) && cpu->gpr[site->reg]==33u*guest) {
                cpu->gpr[site->reg]=(record-NATIVE)>>2;
                break;
            }
        }
        break;
    case ALIAS:
    case PORTRAIT_ALIAS:
        for (unsigned e=0;e<extra_count();++e) {
            uint8_t guest=ff7_party_game_extra_guest(e);
            int cell=portrait_cell(guest);
            if (ff7_party_game_record(guest) && cpu->gpr[site->reg]==ALIAS_TABLE+4u*guest) {
                if (site->action==PORTRAIT_ALIAS && cell<0) break;
                uint32_t word=s_storage+(site->action==ALIAS ? ALIAS_WORD : PORTRAIT_WORD)+4*e;
                psx_mod_write_word(word,site->action==ALIAS ? guest : (uint32_t)cell);
                cpu->gpr[site->reg]=word;
                break;
            }
        }
        break;
    case PORTRAIT:
        if (cpu->gpr[site->reg]<=255 && ff7_party_game_is_extra((uint8_t)cpu->gpr[site->reg])) {
            int cell=portrait_cell((uint8_t)cpu->gpr[site->reg]);
            if (cell>=0) cpu->gpr[site->reg]=(uint32_t)cell;
        }
        break;
    case DRAW:
        /* At the JAL into the atlas sprite routine, s0 holds the cell. Virtual
         * bank cells are drawn as bank-sampling triangles instead. */
        if (cpu->gpr[site->reg]<0x100u)
            (void)ff7_party_menu_draw_portrait((int)cpu->gpr[site->reg],cpu->gpr);
        break;
    case ELIGIBILITY:
        /* Original equipment inventory and count transactions stay intact.
         * Masamune uses Sephiroth bit10; armor/accessory use Cloud's bit0.
         * This is a compatibility policy, never an identity/record alias.
         */
        if (cpu->gpr[3]<=255 && ff7_party_game_is_extra((uint8_t)cpu->gpr[3])) {
            uint8_t guest=(uint8_t)cpu->gpr[3];
            const FF7PartyProfile* p=ff7_party_game_profile(guest);
            if (p) cpu->gpr[3]=site->reg==10 ? p->weapon_compatibility :
                (site->pc==0x801d046cu ? p->armor_compatibility : p->accessory_compatibility);
            else if (ff7_party_game_presentation(guest)<9)
                cpu->gpr[3]=ff7_party_game_presentation(guest);
        }
        break;
    case PHS_READY: append_reserve(); break;
    case PHS_SWAP:
        /* This instruction is also the three-slot recalculation loop head. */
        if (cpu->gpr[16]==0) ff7_party_game_observe_active();
        break;
    case LIST_CLEAR:
        for (unsigned i=0;i<32;++i) psx_mod_write_byte(s_storage+EXCHANGE+i,255);
        cpu->gpr[2]=s_storage+EXCHANGE+8;
        break;
    case LIST_FILL:
        if (cpu->gpr[4]==0x801df6ecu) cpu->gpr[4]=s_storage+EXCHANGE;
        break;
    case LIST_BASE: cpu->gpr[site->reg]=s_storage+EXCHANGE; break;
    case LIST_APPEND:
        if (cpu->gpr[8]<=9) {
            for (unsigned e=0;e<extra_count();++e) {
                uint8_t guest=ff7_party_game_extra_guest(e);
                if (!ff7_party_game_record(guest)) continue;
                psx_mod_write_byte(s_storage+EXCHANGE+cpu->gpr[8],guest);
                ++cpu->gpr[8];
            }
        }
        break;
    case ITEM_LIMIT_MESSAGE:
        /* Retail refusal text is indexed by raw native identity. An added
         * identity cannot index that fixed message table. Keep item rejection
         * and inventory unchanged, but supply bounded mod-authored text. */
        if(cpu->gpr[4]<=255 && ff7_party_game_is_extra((uint8_t)cpu->gpr[4]))
            cpu->gpr[3]=s_storage+ITEM_NOTICE-cpu->gpr[2];
        break;
    case WEAPON_NAME:
    case WEAPON_NAME_SELECTED:{
        /* On the return from the kernel item-name lookup 80021280: v0 is the
         * stock string, about to become a2 of the text routine. The member is
         * identified by its record (already routed by the OFFSET adapters),
         * never by the item id, so the shared item keeps its own name. */
        uint8_t guest=FF7_PARTY_GUEST_EMPTY;
        if(site->action==WEAPON_NAME)guest=guest_of_record(cpu->gpr[site->reg]);
        else if(psx_mod_read_word(SELECTED_BASE)==NATIVE &&
                psx_mod_read_word(SELECTED_GUEST)<=255)
            guest=(uint8_t)psx_mod_read_word(SELECTED_GUEST);
        uint32_t text=ff7_party_menu_weapon_name(guest);
        if(text){cpu->gpr[2]=text;psx_mod_counter_add("ff7.party_menu.weapon_name",1);}
        break;}
    case STORY_SCAN_RECORD:
    case STORY_REMOVE_RECORD:{
        /* Wutai mode15: native0..8 retain availability/order; registered
         * independent records follow, then the original200-entry inventory.
         * Rank selection,48-entry storage and exact AP-word removal stay MIPS. */
        uint32_t p=story_record(cpu->gpr[site->reg]-9u);
        if(p){
            unsigned weapon=site->action==STORY_SCAN_RECORD?19:7;
            unsigned armor=site->action==STORY_SCAN_RECORD?20:8;
            cpu->gpr[weapon]=p+0x40;cpu->gpr[armor]=p+0x60;
        }
        break;}
    case STORY_MASK:
        if(cpu->gpr[site->reg]>=9)
            cpu->gpr[2]=story_record(cpu->gpr[site->reg]-9u)?1:0;
        break;
    case STORY_MORE:
        if(cpu->gpr[site->reg]>=9)
            cpu->gpr[2]=cpu->gpr[site->reg]<9+extra_count();
        break;
    case STORY_RETURN_RECORD:{
        /* Mode16 still tries native8..0 first. Negative t1 values -2,-3,...
         * enumerate extras afterward without expanding the native bitmask.
         * t0 remains the record-relative gear offset, t3/t4 materia pointers. */
        uint32_t p=story_record(~cpu->gpr[9]-1u);
        if(p){cpu->gpr[8]=p-NATIVE;cpu->gpr[11]=p+0x40;cpu->gpr[12]=p+0x60;}
        break;}
    case STORY_RETURN_MASK:
        if(cpu->gpr[9]&0x80000000u)cpu->gpr[2]=story_record(~cpu->gpr[9]-1u)?1:0;
        break;
    case STORY_RETURN_NEXT:
        /* Before native t1--/BNE t1,-1. All progress remains in snapshot-owned
         * guest registers; success can return early without host iterator state. */
        if(cpu->gpr[9]==0 && extra_count())cpu->gpr[9]=~0u;
        else if((cpu->gpr[9]&0x80000000u) && ~cpu->gpr[9]==extra_count())cpu->gpr[9]=0;
        break;
    }
}
static void menu_instruction(struct CPUState* cpu,uint32_t address) {
    if (!cpu || !s_storage) return;
    address=(address&0x1fffffffu)|0x80000000u;
    for (size_t i=0;i<sizeof s_sites/sizeof s_sites[0];++i) {
        const MenuSite* site=&s_sites[i];
        if (site->pc==address && matches(site)) {
            apply_site(cpu,site);
            psx_mod_counter_add("ff7.party_menu.hook",1);
            return;
        }
    }
    psx_mod_counter_add("ff7.party_menu.context_reject",1);
}
static void reset_caches(void) {
    memset(s_tim_state,0,sizeof s_tim_state);
}
int ff7_party_menu_init(void) {
    reset_caches();
    s_storage=psx_mod_alloc_guest_memory(STORAGE_SIZE,4);
    if (!s_storage) return 0;
    /* Packet arena for bank-sampling GT3s; the resolver rebuilds banks lazily. */
    s_ring=psx_mod_alloc_texture_packet_memory(RING_TRIANGLES*PACKET_BYTES,4);
    s_ring_pos=0;
    psx_mod_set_texture_bank_resolver(resolve_bank);
    psx_mod_write_word(s_storage+FLAG,0);
    for (unsigned i=0;i<32;++i) psx_mod_write_byte(s_storage+EXCHANGE+i,255);
    static const char notice[]="Cannot use this item.";
    for(unsigned i=0;i<sizeof notice;++i)
        psx_mod_write_byte(s_storage+ITEM_NOTICE+i,notice[i]?(uint8_t)(notice[i]-32):255);
    return 1;
}
void ff7_party_menu_restore(void) {
    /* Guest allocation and GPU state rewind together. Backups and presence
     * marker are guest bytes, so a restored active PHS retains its real prior
     * palette/image. This does not provide the bridge's full save lifecycle. */
    reset_caches();
}
PSX_MOD_CONSTRUCTOR(register_ff7_party_menu) {
    for (size_t i=0;i<sizeof s_sites/sizeof s_sites[0];++i) {
        /* Several overlays can share the address and opcode. One dispatcher
         * registration checks every context; never register it twice. */
        int registered=0;
        for(size_t j=0;j<i;++j)
            if(s_sites[j].pc==s_sites[i].pc && s_sites[j].words[6]==s_sites[i].words[6])registered=1;
        if(registered)continue;
        (void)psx_mod_register_instruction_plugin("ff7.party-gameplay",s_sites[i].pc,
                                                s_sites[i].words[6],menu_instruction);
    }
}
