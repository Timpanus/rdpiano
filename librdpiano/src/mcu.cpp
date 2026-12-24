#include "../include/mcu.h"

#include <algorithm>
#include <cmath>
#include <vector>

#define pPPC    m_ppc
#define pPC     m_pc
#define pS      m_s
#define pX      m_x
#define pD      m_d

#define PC      m_pc.w.l
#define PCD     m_pc.d
#define S       m_s.w.l
#define SD      m_s.d
#define X       m_x.w.l
#define D       m_d.w.l
#define A       m_d.b.h
#define B       m_d.b.l
#define CC      m_cc

#define EAD     m_ea.d
#define EA      m_ea.w.l

/* memory interface */

/****************************************************************************/
/* Read a byte from given memory location                                   */
/****************************************************************************/
// #define RM(Addr) (m_program.read_byte(Addr))
#define RM(Addr) (read_byte(Addr))

/****************************************************************************/
/* Write a byte to given memory location                                    */
/****************************************************************************/
// #define WM(Addr,Value) (m_program.write_byte(Addr,Value))
#define WM(Addr,Value) (write_byte(Addr,Value))

/****************************************************************************/
/* M6800_RDOP() is identical to M6800_RDMEM() except it is used for reading */
/* opcodes. In case of system with memory mapped I/O, this function can be  */
/* used to greatly speed up emulation                                       */
/****************************************************************************/
// #define M_RDOP(Addr) (m_copcodes.read_byte(Addr))
#define M_RDOP(Addr) (read_byte(Addr))

/****************************************************************************/
/* M6800_RDOP_ARG() is identical to M6800_RDOP() but it's used for reading  */
/* opcode arguments. This difference can be used to support systems that    */
/* use different encoding mechanisms for opcodes and opcode arguments       */
/****************************************************************************/
// #define M_RDOP_ARG(Addr) (m_cprogram.read_byte(Addr))
#define M_RDOP_ARG(Addr) (read_byte(Addr))

/* macros to access memory */
#define IMMBYTE(b)  b = M_RDOP_ARG(PCD); PC++
#define IMMWORD(w)  w.d = (M_RDOP_ARG(PCD)<<8) | M_RDOP_ARG((PCD+1)&0xffff); PC+=2

#define PUSHBYTE(b) WM(SD,b); --S
#define PUSHWORD(w) WM(SD,w.b.l); --S; WM(SD,w.b.h); --S
#define PULLBYTE(b) S++; b = RM(SD)
#define PULLWORD(w) S++; w.d = RM(SD)<<8; S++; w.d |= RM(SD)

/* CC masks                       HI NZVC
                                7654 3210   */
#define CLR_HNZVC   CC&=0xd0
#define CLR_NZV     CC&=0xf1
#define CLR_HNZC    CC&=0xd2
#define CLR_NZVC    CC&=0xf0
#define CLR_Z       CC&=0xfb
#define CLR_ZC      CC&=0xfa
#define CLR_C       CC&=0xfe

/* macros for CC -- CC bits affected should be reset before calling */
#define SET_Z(a)        if(!(a))SEZ
#define SET_Z8(a)       SET_Z(u8(a))
#define SET_Z16(a)      SET_Z(u16(a))
#define SET_N8(a)       CC|=(((a)&0x80)>>4)
#define SET_N16(a)      CC|=(((a)&0x8000)>>12)
#define SET_H(a,b,r)    CC|=((((a)^(b)^(r))&0x10)<<1)
#define SET_C8(a)       CC|=(((a)&0x100)>>8)
#define SET_C16(a)      CC|=(((a)&0x10000)>>16)
#define SET_V8(a,b,r)   CC|=((((a)^(b)^(r)^((r)>>1))&0x80)>>6)
#define SET_V16(a,b,r)  CC|=((((a)^(b)^(r)^((r)>>1))&0x8000)>>14)

const u8 Mcu::flags8i[256]= /* increment */
{
0x04,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
0x0a,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,
0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,
0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,
0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,
0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,
0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,
0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,
0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08
};


const u8 Mcu::flags8d[256]= /* decrement */
{
0x04,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x02,
0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,
0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,
0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,
0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,
0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,
0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,
0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,
0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08
};

#define SET_FLAGS8I(a)      {CC|=flags8i[(a)&0xff];}
#define SET_FLAGS8D(a)      {CC|=flags8d[(a)&0xff];}

/* combos */
#define SET_NZ8(a)          {SET_N8(a);SET_Z8(a);}
#define SET_NZ16(a)         {SET_N16(a);SET_Z16(a);}
#define SET_FLAGS8(a,b,r)   {SET_N8(r);SET_Z8(r);SET_V8(a,b,r);SET_C8(r);}
#define SET_FLAGS16(a,b,r)  {SET_N16(r);SET_Z16(r);SET_V16(a,b,r);SET_C16(r);}

/* for treating an u8 as a signed s16 */
#define SIGNED(b) (s16(b&0x80?b|0xff00:b))

/* Macros for addressing modes */
#define DIRECT IMMBYTE(EAD)
#define IMM8 EA=PC++
#define IMM16 {EA=PC;PC+=2;}
#define EXTENDED IMMWORD(m_ea)
#define INDEXED {EA=X+(u8)M_RDOP_ARG(PCD);PC++;}

/* macros to set status flags */
#if defined(SEC)
#undef SEC
#endif
#define SEC CC|=0x01
#define CLC CC&=0xfe
#define SEZ CC|=0x04
#define CLZ CC&=0xfb
#define SEN CC|=0x08
#define CLN CC&=0xf7
#define SEV CC|=0x02
#define CLV CC&=0xfd
#define SEH CC|=0x20
#define CLH CC&=0xdf
#define SEI CC|=0x10
#define CLI CC&=~0x10

/* macros for convenience */
#define DIRBYTE(b) {DIRECT;b=RM(EAD);}
#define DIRWORD(w) {DIRECT;w.d=RM16(EAD);}
#define EXTBYTE(b) {EXTENDED;b=RM(EAD);}
#define EXTWORD(w) {EXTENDED;w.d=RM16(EAD);}

#define IDXBYTE(b) {INDEXED;b=RM(EAD);}
#define IDXWORD(w) {INDEXED;w.d=RM16(EAD);}

/* Macros for branch instructions */
#define BRANCH(f) {IMMBYTE(t);if(f){PC+=SIGNED(t);}}
#define NXORV  ((CC&0x08)^((CC&0x02)<<2))
#define NXORC  ((CC&0x08)^((CC&0x01)<<3))

#include "../include/mcu_ops.h"

const Mcu::op_func Mcu::hd63701_insn[0x100] = {
&Mcu::trap,   &Mcu::nop,    &Mcu::trap,   &Mcu::trap,   &Mcu::lsrd,   &Mcu::asld,   &Mcu::tap,    &Mcu::tpa,    // 0
&Mcu::inx,    &Mcu::dex,    &Mcu::clv,    &Mcu::sev,    &Mcu::clc,    &Mcu::sec,    &Mcu::cli,    &Mcu::sei,
&Mcu::sba,    &Mcu::cba,    &Mcu::undoc1, &Mcu::undoc2, &Mcu::trap,   &Mcu::trap,   &Mcu::tab,    &Mcu::tba,    // 1
&Mcu::xgdx,   &Mcu::daa,    &Mcu::slp,    &Mcu::aba,    &Mcu::trap,   &Mcu::trap,   &Mcu::trap,   &Mcu::trap,
&Mcu::bra,    &Mcu::brn,    &Mcu::bhi,    &Mcu::bls,    &Mcu::bcc,    &Mcu::bcs,    &Mcu::bne,    &Mcu::beq,    // 2
&Mcu::bvc,    &Mcu::bvs,    &Mcu::bpl,    &Mcu::bmi,    &Mcu::bge,    &Mcu::blt,    &Mcu::bgt,    &Mcu::ble,
&Mcu::tsx,    &Mcu::ins,    &Mcu::pula,   &Mcu::pulb,   &Mcu::des,    &Mcu::txs,    &Mcu::psha,   &Mcu::pshb,   // 3
&Mcu::pulx,   &Mcu::rts,    &Mcu::abx,    &Mcu::rti,    &Mcu::pshx,   &Mcu::mul,    &Mcu::wai,    &Mcu::swi,
&Mcu::nega,   &Mcu::trap,   &Mcu::trap,   &Mcu::coma,   &Mcu::lsra,   &Mcu::trap,   &Mcu::rora,   &Mcu::asra,   // 4
&Mcu::asla,   &Mcu::rola,   &Mcu::deca,   &Mcu::trap,   &Mcu::inca,   &Mcu::tsta,   &Mcu::trap,   &Mcu::clra,
&Mcu::negb,   &Mcu::trap,   &Mcu::trap,   &Mcu::comb,   &Mcu::lsrb,   &Mcu::trap,   &Mcu::rorb,   &Mcu::asrb,   // 5
&Mcu::aslb,   &Mcu::rolb,   &Mcu::decb,   &Mcu::trap,   &Mcu::incb,   &Mcu::tstb,   &Mcu::trap,   &Mcu::clrb,
&Mcu::neg_ix, &Mcu::aim_ix, &Mcu::oim_ix, &Mcu::com_ix, &Mcu::lsr_ix, &Mcu::eim_ix, &Mcu::ror_ix, &Mcu::asr_ix, // 6
&Mcu::asl_ix, &Mcu::rol_ix, &Mcu::dec_ix, &Mcu::tim_ix, &Mcu::inc_ix, &Mcu::tst_ix, &Mcu::jmp_ix, &Mcu::clr_ix,
&Mcu::neg_ex, &Mcu::aim_di, &Mcu::oim_di, &Mcu::com_ex, &Mcu::lsr_ex, &Mcu::eim_di, &Mcu::ror_ex, &Mcu::asr_ex, // 7
&Mcu::asl_ex, &Mcu::rol_ex, &Mcu::dec_ex, &Mcu::tim_di, &Mcu::inc_ex, &Mcu::tst_ex, &Mcu::jmp_ex, &Mcu::clr_ex,
&Mcu::suba_im,&Mcu::cmpa_im,&Mcu::sbca_im,&Mcu::subd_im,&Mcu::anda_im,&Mcu::bita_im,&Mcu::lda_im, &Mcu::trap,   // 8
&Mcu::eora_im,&Mcu::adca_im,&Mcu::ora_im, &Mcu::adda_im,&Mcu::cpx_im ,&Mcu::bsr,    &Mcu::lds_im, &Mcu::trap,
&Mcu::suba_di,&Mcu::cmpa_di,&Mcu::sbca_di,&Mcu::subd_di,&Mcu::anda_di,&Mcu::bita_di,&Mcu::lda_di, &Mcu::sta_di, // 9
&Mcu::eora_di,&Mcu::adca_di,&Mcu::ora_di, &Mcu::adda_di,&Mcu::cpx_di ,&Mcu::jsr_di, &Mcu::lds_di, &Mcu::sts_di,
&Mcu::suba_ix,&Mcu::cmpa_ix,&Mcu::sbca_ix,&Mcu::subd_ix,&Mcu::anda_ix,&Mcu::bita_ix,&Mcu::lda_ix, &Mcu::sta_ix, // A
&Mcu::eora_ix,&Mcu::adca_ix,&Mcu::ora_ix, &Mcu::adda_ix,&Mcu::cpx_ix ,&Mcu::jsr_ix, &Mcu::lds_ix, &Mcu::sts_ix,
&Mcu::suba_ex,&Mcu::cmpa_ex,&Mcu::sbca_ex,&Mcu::subd_ex,&Mcu::anda_ex,&Mcu::bita_ex,&Mcu::lda_ex, &Mcu::sta_ex, // B
&Mcu::eora_ex,&Mcu::adca_ex,&Mcu::ora_ex, &Mcu::adda_ex,&Mcu::cpx_ex ,&Mcu::jsr_ex, &Mcu::lds_ex, &Mcu::sts_ex,
&Mcu::subb_im,&Mcu::cmpb_im,&Mcu::sbcb_im,&Mcu::addd_im,&Mcu::andb_im,&Mcu::bitb_im,&Mcu::ldb_im, &Mcu::trap,   // C
&Mcu::eorb_im,&Mcu::adcb_im,&Mcu::orb_im, &Mcu::addb_im,&Mcu::ldd_im, &Mcu::trap,   &Mcu::ldx_im, &Mcu::trap,
&Mcu::subb_di,&Mcu::cmpb_di,&Mcu::sbcb_di,&Mcu::addd_di,&Mcu::andb_di,&Mcu::bitb_di,&Mcu::ldb_di, &Mcu::stb_di, // D
&Mcu::eorb_di,&Mcu::adcb_di,&Mcu::orb_di, &Mcu::addb_di,&Mcu::ldd_di, &Mcu::std_di, &Mcu::ldx_di, &Mcu::stx_di,
&Mcu::subb_ix,&Mcu::cmpb_ix,&Mcu::sbcb_ix,&Mcu::addd_ix,&Mcu::andb_ix,&Mcu::bitb_ix,&Mcu::ldb_ix, &Mcu::stb_ix, // E
&Mcu::eorb_ix,&Mcu::adcb_ix,&Mcu::orb_ix, &Mcu::addb_ix,&Mcu::ldd_ix, &Mcu::std_ix, &Mcu::ldx_ix, &Mcu::stx_ix,
&Mcu::subb_ex,&Mcu::cmpb_ex,&Mcu::sbcb_ex,&Mcu::addd_ex,&Mcu::andb_ex,&Mcu::bitb_ex,&Mcu::ldb_ex, &Mcu::stb_ex, // F
&Mcu::eorb_ex,&Mcu::adcb_ex,&Mcu::orb_ex, &Mcu::addb_ex,&Mcu::ldd_ex, &Mcu::std_ex, &Mcu::ldx_ex, &Mcu::stx_ex
};

#define XX 4 // illegal opcode unknown cycle count
const u8 Mcu::cycles_63701[256] =
{
    /* 0  1  2  3  4  5  6  7  8  9  A  B  C  D  E  F */
  /*0*/ XX, 1,XX,XX, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
  /*1*/  1, 1,XX,XX,XX,XX, 1, 1, 2, 2, 4, 1,XX,XX,XX,XX,
  /*2*/  3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3,
  /*3*/  1, 1, 3, 3, 1, 1, 4, 4, 4, 5, 1,10, 5, 7, 9,12,
  /*4*/  1,XX,XX, 1, 1,XX, 1, 1, 1, 1, 1,XX, 1, 1,XX, 1,
  /*5*/  1,XX,XX, 1, 1,XX, 1, 1, 1, 1, 1,XX, 1, 1,XX, 1,
  /*6*/  6, 7, 7, 6, 6, 7, 6, 6, 6, 6, 6, 5, 6, 4, 3, 5,
  /*7*/  6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 4, 6, 4, 3, 5,
  /*8*/  2, 2, 2, 3, 2, 2, 2,XX, 2, 2, 2, 2, 3, 5, 3,XX,
  /*9*/  3, 3, 3, 4, 3, 3, 3, 3, 3, 3, 3, 3, 4, 5, 4, 4,
  /*A*/  4, 4, 4, 5, 4, 4, 4, 4, 4, 4, 4, 4, 5, 5, 5, 5,
  /*B*/  4, 4, 4, 5, 4, 4, 4, 4, 4, 4, 4, 4, 5, 6, 5, 5,
  /*C*/  2, 2, 2, 3, 2, 2, 2,XX, 2, 2, 2, 2, 3,XX, 3,XX,
  /*D*/  3, 3, 3, 4, 3, 3, 3, 3, 3, 3, 3, 3, 4, 4, 4, 4,
  /*E*/  4, 4, 4, 5, 4, 4, 4, 4, 4, 4, 4, 4, 5, 5, 5, 5,
  /*F*/  4, 4, 4, 5, 4, 4, 4, 4, 4, 4, 4, 4, 5, 5, 5, 5
};

#define TCSR_IEDG   0x02
#define TCSR_EOCI   0x08
#define TCSR_EICI   0x10
#define TCSR_OCF    0x40
#define TCSR_ICF    0x80
#define CT      m_counter.w.l

// Can be 13 bit or 14 bit depending on the model
#define UNSCRAMBLE_ADDR_CPUB(i) \
  bitswap<14>(i,13,12,11,8,9,10,7,6,5,4,3,2,1,0)
#define UNSCRAMBLE_DATA_CPUB(_data) \
  bitswap<8>(_data,7,0,6,1,5,2,4,3)

#define UNSCRAMBLE_ADDR_PARAMS(i) \
  bitswap<17>(i,16,15,13,12,14,11,8,9,10,7,6,5,4,3,2,1,0)
#define UNSCRAMBLE_DATA_PARAMS(_data) \
  bitswap<8>(_data,7,0,6,1,5,2,4,3)


Mcu::Mcu(const u8 *temp_ic5, const u8 *temp_ic6, const u8 *temp_ic7, const u8 *temp_progrom, const u8 *temp_paramsrom,
         size_t progrom_size)
  : sound_chip(temp_ic5, temp_ic6, temp_ic7)
{
  loadFirmware(temp_progrom, progrom_size);
  selectFirmware(progrom_size >= 0x4000);

  loadSounds(temp_ic5, temp_ic6, temp_ic7, temp_paramsrom, 0x00);
}

void Mcu::loadFirmware(const u8 *temp_progrom, size_t progrom_size)
{
  const int slot = progrom_size >= 0x4000 ? 1 : 0;
  const size_t size = slot ? 0x4000 : 0x2000;
  for (size_t srcpos = 0x00; srcpos < size; srcpos++) {
    firmware_rom[slot][srcpos] = UNSCRAMBLE_DATA_CPUB(temp_progrom[UNSCRAMBLE_ADDR_CPUB(srcpos)]);
  }
  firmware_loaded[slot] = true;
}

bool Mcu::selectFirmware(bool mk80)
{
  const int slot = mk80 ? 1 : 0;
  if (!firmware_loaded[slot])
    return false;
  mk80_firmware = mk80;
  program_rom = firmware_rom[slot];
  program_rom_mask = mk80 ? 0x3fff : 0x1fff;
  if (mk80) {
    // Same handshake code as the RD-200's, at icf_alternate_handler ($C2CB).
    pc_cmd_byte = 0xC2D5;
    pc_data1 = 0xC308;
    pc_data2 = 0xC312;
    pc_clock_high = 0xC304;
  } else {
    pc_cmd_byte = 0xE12B;
    pc_data1 = 0xE15E;
    pc_data2 = 0xE168;
    pc_clock_high = 0xE15A;
  }
  // The MK-80's output-compare interrupt runs auto-release, auto bend and
  // the envelope-rate tick, so the free-running counter has to run.
  timer_counter = mk80;
  return true;
}

void Mcu::reset()
{
  std::fill(std::begin(key_count), std::end(key_count), 0);
  std::fill(std::begin(key_sustained), std::end(key_sustained), false);
  std::fill(std::begin(replay_vel), std::end(replay_vel), 0);
  std::fill(std::begin(strike_vel), std::end(strike_vel), 0);
  std::fill(std::begin(replayed), std::end(replayed), false);
  sustain_down = false;
  sostenuto_down = false;
  soft_down = false;
  std::fill(std::begin(key_sostenuto), std::end(key_sostenuto), false);

  resetCpu();
}

void Mcu::resetCpu()
{
  m_ppc.d = 0;
  m_pc.d = 0;
  m_s.d = 0;
  m_x.d = 0;
  m_d.d = 0;
  m_cc = 0;
  m_wai_state = 0;
  m_nmi_state = 0;
  m_nmi_pending = 0;
  std::fill(std::begin(m_irq_state), std::end(m_irq_state), 0);
  m_tcsr = 0;
  m_pending_tcsr = 0;
  m_counter.d = 0;
  m_output_compare = 0xffff;

  m_cc = 0xc0;
  SEI; /* IRQ disabled */
  PCD = RM16(0xfffe);

  m_wai_state = 0;
  m_nmi_state = 0;
  m_nmi_pending = 0;

  m_in_cmd = false;
  m_cmd_sp = 0;
  // bytes queued for the previous run would reach a firmware that knows
  // nothing of them (e.g. a note-on whose key state was just cleared)
  commands_queue.clear();
  sustain_sent = 0;  // CPU-B starts with the pedals up
  soft_sent = false;
  last_select = 0x30;

  // We need to run the CPU for a bit before being able to send commands to it
  for (size_t i = 0; i < 1024 * 8; i++)
    execute_one();
  m_icount = 0;
}

Mcu::~Mcu() {}

void Mcu::take_trap()
{
  enter_interrupt("TRAP", 0xffee);
}

/* check the IRQ lines for pending interrupts */
void Mcu::check_irq_lines()
{
  if (m_nmi_pending)
  {
    m_wai_state &= ~M6800_SLP;
    m_nmi_pending = false;
    enter_interrupt("NMI", 0xfffc);
  }
  else if (m_irq_state[M6800_IRQ_LINE] != CLEAR_LINE)
  {
    /* standard IRQ */
    m_wai_state &= ~M6800_SLP;

    if (!(CC & 0x10))
    {
      // standard_irq_callback(M6800_IRQ_LINE, m_pc.w.l);
      enter_interrupt("IRQ1", 0xfff8);
    }
  }
  else if ((m_tcsr & (TCSR_EICI|TCSR_ICF)) == (TCSR_EICI|TCSR_ICF))
  {
    // if (!(m_cc & 0x10))
    // 	standard_irq_callback(M6801_TIN_LINE, m_pc.w.l);
    
    m_wai_state &= ~M6800_SLP;

    if (!(CC & 0x10))
      enter_interrupt("ICI", 0xfff6);
  }
  else if ((m_tcsr & (TCSR_EOCI|TCSR_OCF)) == (TCSR_EOCI|TCSR_OCF))
  {
    m_wai_state &= ~M6800_SLP;

    if (!(CC & 0x10))
      enter_interrupt("OCI", 0xfff4);
  }
}

void Mcu::eat_cycles()
{
  if (m_icount > 0)
    increment_counter(m_icount);
}

u32 Mcu::RM16(u32 Addr)
{
  u32 result = RM(Addr) << 8;
  return result | RM((Addr+1) & 0xffff);
}

void Mcu::WM16(u32 Addr, PAIR *p)
{
  WM(Addr, p->b.h);
  WM((Addr+1) & 0xffff, p->b.l);
}

/* IRQ enter */
void Mcu::enter_interrupt(const char *message, u16 irq_vector)
{
  int cycles_to_eat = 0;

  if (m_wai_state & M6800_WAI)
  {
    cycles_to_eat = 4;
    m_wai_state &= ~M6800_WAI;
  }
  else
  {
    if (irq_vector == 0xfff6 && !m_in_cmd)
    {
      // Command (timer input capture) handler entered: remember where its
      // RTI will bring the stack back to.
      m_in_cmd = true;
      m_cmd_sp = S;
    }
    PUSHWORD(pPC);
    PUSHWORD(pX);
    PUSHBYTE(A);
    PUSHBYTE(B);
    PUSHBYTE(CC);
    cycles_to_eat = 12;
  }
  SEI;
  PCD = RM16(irq_vector);

  increment_counter(cycles_to_eat);
}

void Mcu::increment_counter(int amount)
{
  m_icount -= amount;
  if (timer_counter && amount > 0) {
    u16 before = CT;
    CT = (u16)(before + amount);
    // Output compare matched on one of the counts just passed
    if ((u16)(m_output_compare - before - 1) < (u16)amount) {
      m_tcsr |= TCSR_OCF;
      m_pending_tcsr |= TCSR_OCF;
    }
  }
}

void Mcu::execute_set_input(int irqline, int state)
{
  switch (irqline)
  {
  case INPUT_LINE_NMI:
    if (!m_nmi_state && state != CLEAR_LINE)
      m_nmi_pending = true;
    m_nmi_state = state;
    break;

  case M6801_TIN_LINE:
    if (state != m_irq_state[M6801_TIN_LINE])
    {
      // printf("irq state %x\n", m_irq_state[irqline]);
      m_irq_state[M6801_TIN_LINE] = state;
      //edge = (state == CLEAR_LINE) ? 2 : 0;
      if (((m_tcsr & TCSR_IEDG) ^ (state == CLEAR_LINE ? TCSR_IEDG : 0)) == 0)
        return;
      /* active edge in */
      m_tcsr |= TCSR_ICF;
      m_pending_tcsr |= TCSR_ICF;
      m_input_capture = CT;
    }
    break;

  default:
    m_irq_state[irqline] = state;
    break;
  }
}

void Mcu::execute_run()
{
  // Strobe the next command in only while CPU-B is not handling one; on the
  // board CPU-A waits for CPU-B's handshake before sending the next byte.
  if (!commands_queue.empty() && !m_in_cmd)
    execute_set_input(M6801_TIN_LINE, ASSERT_LINE);

  if (sound_chip.m_irq_triggered)
      execute_set_input(0, ASSERT_LINE);
  check_irq_lines();

  // do
  // {
  //   // failsafe
  //   if (m_icount > 10000)
  //     m_icount = 0;
    
  //   if (m_wai_state & (M6800_WAI | M6800_SLP))
  //     eat_cycles();
  //   else
  //     execute_one();
  // } while (m_icount > 0);

  execute_one();
}

void Mcu::execute_one()
{
  pPPC = pPC;
  u8 ireg = M_RDOP(PCD);
  PC++;
  // printf("PC: %04x, ireg: %02x\n", PCD, ireg);
  (this->*hd63701_insn[ireg])();
  increment_counter(cycles_63701[ireg]);

  // RTI that returns from the command handler (not from an IRQ nested in it)
  if (ireg == 0x3B && m_in_cmd && S == m_cmd_sp)
  {
    m_in_cmd = false;
    // make sure the next pending command produces a fresh capture edge
    execute_set_input(M6801_TIN_LINE, CLEAR_LINE);
  }
}

u8 Mcu::tcsr_r()
{
  m_pending_tcsr = 0;
  return m_tcsr;
}

void Mcu::tcsr_w(u8 data)
{
  data &= 0x1f;

  m_tcsr = data | (m_tcsr & 0xe0);
  m_pending_tcsr &= m_tcsr;
  check_irq_lines();
}


u8 Mcu::read_byte(u16 addr)
{
  // program rom
  if (addr >= 0xc000)
    return program_rom[addr & program_rom_mask];
  
  // port 1 DATA
  else if (addr == 0x0002) {
    u8 data_comm_bus = 0xff;

    // HACK: only works with the RD200 ROM
    if (!commands_queue.empty() && (PCD == pc_cmd_byte || PCD == pc_data1 || PCD == pc_data2))
    // if (!commands_queue.empty() && (PCD == 0xE0E4 || PCD == 0xE111 || PCD == 0xE11B))
    {
      data_comm_bus = commands_queue.front();
      commands_queue.pop();

      // First byte of a program change (0x3n): CPU-B forgets the pedal
      // state. Re-send it if the pedal is still down (once, after the last
      // of several program selects in a row: a repeated pedal-down is what
      // desynchronises CPU-B's voice queues).
      if (PCD == pc_cmd_byte && (data_comm_bus & 0xF0) == 0x30) {
        last_select = data_comm_bus;
        sustain_sent = 0;
        bool another_select = !commands_queue.empty() &&
                              (commands_queue.front() & 0xF0) == 0x30;
        if (sustain_down && !another_select) {
          commands_queue.push(0x5F);
          sustain_sent = 1;
        }
        // the soft pedal too (sostenuto marks voices, which the select
        // drops: replayKeys re-creates it)
        soft_sent = false;
        if (soft_down && !another_select && !mk80_firmware) {
          commands_queue.push(0x7F);
          soft_sent = true;
        }
      }
      // printf("data\n");
    }

    // printf("%04x: read port1 %02x\n", PCD, data_comm_bus);
    return data_comm_bus;
  }
  
  // port 2 CONTROL
  else if (addr == 0x0003) {
    // printf("%04x: read port2\n", PCD);

    // HACK: only works with the RD200 ROM
    if (PCD == pc_clock_high) return 0xFF;
    // if (PCD == 0xE10D) return 0xFF;
    return 0x00;
  }

  // tcsr
  else if (addr == 0x0008)
    return tcsr_r();
  else if (addr == 0x000d) {
    if (!(m_pending_tcsr & TCSR_ICF))
      m_tcsr &= ~TCSR_ICF;
    return (m_input_capture >> 0) & 0xff;
  }
  else if (addr == 0x000e)
    return (m_input_capture >> 8) & 0xff;

  // free-running counter and output compare (used by the MK-80 firmware)
  else if (timer_counter && addr == 0x0009)
    return (CT >> 8) & 0xff;
  else if (timer_counter && addr == 0x000a)
    return CT & 0xff;
  else if (timer_counter && addr == 0x000b)
    return (m_output_compare >> 8) & 0xff;
  else if (timer_counter && addr == 0x000c)
    return m_output_compare & 0xff;
  
  else if (addr < 0x20) {
    printf("%04x: unk device read %04x\n", addr, PCD);
    return 0xFF;
  }
  
  // ram
  else if (addr < 0x1000)
    return ram[addr];
  
  // sound chip
  else if (addr < 0x2000)
    return sound_chip.read(addr - 0x1000);
  
  // params rom
  else if (addr >= 0x4000 && addr <= 0xbfff)
    return params[(addr - 0x4000) | ((latch_val & 0b11) << 15)];
  
  printf("%04x: unk read %04x\n", PCD, addr);
  return 0xFF;
}

void Mcu::write_byte(u16 addr, u8 data)
{
  // port dir
  if (addr == 0x0000 || addr == 0x0001) {
    // noop
  }

  // port 1 DATA
  else if (addr == 0x0002) {
    // printf("%04x: port1 write %04x=%02x\n", PCD, addr, data);
  }
  
  // port 2 CONTROL
  else if (addr == 0x0003) {
    // printf("%04x: port2 write %04x=%02x\n", PCD, addr, data);

    // TODO: Currently not working, investigate
    current_sample_rate = (data >> 2) & 1;

    execute_set_input(M6801_TIN_LINE, CLEAR_LINE);
  }
  
  // tcsr
  else if (addr == 0x0008) {
    tcsr_w(data);
  }

  // output compare register: a write clears OCF once TCSR was read with it set
  else if (timer_counter && (addr == 0x000b || addr == 0x000c)) {
    if (addr == 0x000b)
      m_output_compare = (u16)((data << 8) | (m_output_compare & 0xff));
    else
      m_output_compare = (u16)((m_output_compare & 0xff00) | data);
    if (!(m_pending_tcsr & TCSR_OCF))
      m_tcsr &= ~TCSR_OCF;
  }
  
  else if (addr < 0x20) {
    printf("%04x unk device write %04x=%02x\n", PCD, addr, data);
  }
  
  // ram
  else if (addr < 0x1000) {
    ram[addr] = data;
  }
  
  // sound chip
  else if (addr >= 0x1000 && addr < 0x2000) {
    sound_chip.write(addr - 0x1000, data);
    // printf("%04x: SA write %04x=%02x\n", PCD, addr, data);
    // fflush(stdout);

    if (sound_chip.m_irq_triggered) {
      sound_chip.m_irq_triggered = false;
      execute_set_input(0, CLEAR_LINE);
    }
  }
  
  // latch
  else {
    latch_val = data;
    // printf("latch write %04x=%02x\n", addr, data);
  }
}

void Mcu::run_sample_period(bool sampleRate32)
{
  if (cycle_accurate) {
    // 2 MHz CPU clock: 100 cycles per 20 kHz sample, 62.5 per 32 kHz sample
    int budget = 100;
    if (sampleRate32) {
      budget = m_half_cycle ? 63 : 62;
      m_half_cycle = !m_half_cycle;
    }
    m_icount += budget;
    while (m_icount > 0)
      execute_run();
    return;
  }
  for (size_t cycle = 0; cycle < (sampleRate32 ? 62 : 100); cycle++) {
    execute_run();
  }
  m_icount = 0;  // not used in this mode; keep it from running away
}

s32 Mcu::generate_next_sample(bool sampleRate32)
{
  s32 sample = sound_chip.update();
  run_sample_period(sampleRate32);
  frame_count++;
  return sample;
}

void Mcu::setSostenuto(bool down)
{
  if (down == sostenuto_down || commands_queue.space() < 1)
    return;
  sostenuto_down = down;
  if (down) {
    // CPU-B marks the voices whose keys are down (note-ons still queued
    // are taken in first, as the queue keeps their order)
    for (int key = 0; key < 128; key++)
      key_sostenuto[key] = key_count[key] > 0;
    commands_queue.push(0x6F);
  } else {
    std::fill(std::begin(key_sostenuto), std::end(key_sostenuto), false);
    commands_queue.push(0x60);
  }
}

void Mcu::setSoft(bool down)
{
  soft_down = down;
  // The MK-80 firmware has no soft-pedal command (its 0x7n entry is empty)
  if (mk80_firmware)
    return;
  if (down != soft_sent && commands_queue.space() >= 1) {
    commands_queue.push(down ? 0x7F : 0x70);
    soft_sent = down;
  }
}

void Mcu::releaseAllKeys()
{
  for (u8 key = 0; key < 128; key++) {
    if (key_count[key]) {
      if (commands_queue.space() < 3)
        return;
      key_count[key] = 0;
      key_sustained[key] = sustain_down;
      if (!firmwareKey(key))
        continue;
      commands_queue.push(0xB0);
      commands_queue.push(key);
      commands_queue.push(0x00);
    }
  }
}

void Mcu::sendMidiCmd(u8 data1, u8 data2, u8 data3)
{
  uint8_t command = data1 >> 4;
  u8 key = data2 & 0x7f;

  // program change
  if (command == 0xC) {
    // The params ROM image built by loadSounds() only holds the patch that
    // was loaded (as firmware program 0); the other program slots are 0xFF
    // filler and would make CPU-B program voices with garbage. Re-select the
    // loaded patch. Switching patches is done by the host (loadSounds).
    // (On the MK-80 firmware: the program last selected.)
    commands_queue.push(last_select);
  }

  // note off
  else if (command == 0x8 || (command == 0x9 && data3 == 0)) {
    // Ignore note-offs for keys that are not down, and keep a re-struck key
    // sounding until the note-off of its last note-on (overlapping notes of
    // the same pitch, e.g. DAW legato repeats ordered on-before-off).
    if (key_count[key] == 0)
      return;
    if (key_count[key] == 1 && commands_queue.space() < 3)
      return;  // queue full: keep the key down rather than split a message
    if (--key_count[key] > 0)
      return;
    key_sustained[key] = sustain_down;
    if (!firmwareKey(key))
      return;
    commands_queue.push(0xB0);
    commands_queue.push(key);
    commands_queue.push(0x00);
  }

  // note on
  else if (command == 0x9) {
    // Key struck again while still down (overlapping notes from a DAW, or a
    // note-on ordered before the previous note-off on the same tick): CPU-B
    // would lose track of the first voice, which then never gets released.
    // Release it first, like lifting and re-striking the key.
    if (commands_queue.space() < 6)
      return;  // queue full: drop the whole note
    if (key_count[key] && firmwareKey(key)) {
      commands_queue.push(0xB0);
      commands_queue.push(key);
      commands_queue.push(0x00);
    }
    if (key_count[key] < 127)
      key_count[key]++;
    key_sustained[key] = false;
    replay_vel[key] = data3;
    strike_vel[key] = data3;
    replayed[key] = false;
    if (!firmwareKey(key))
      return;  // counted (for a later switch of firmware), not played
    commands_queue.push(0xC0);
    commands_queue.push(key);
    commands_queue.push(data3);
  }

  // sustain
  else if (command == 0xB && data2 == 64) {
    sustain_down = data3 >= 64;
    if (!sustain_down)
      std::fill(std::begin(key_sustained), std::end(key_sustained), false);
    if (sustain_sent != (int)sustain_down) {
      commands_queue.push(0x50 | (sustain_down ? 0xF : 0x0));
      sustain_sent = sustain_down;
    }
  }

  // sostenuto
  else if (command == 0xB && data2 == 66) {
    setSostenuto(data3 >= 64);
  }

  // soft pedal
  else if (command == 0xB && data2 == 67) {
    setSoft(data3 >= 64);
  }

  // all sound off / reset all controllers / all notes off
  else if (command == 0xB && (data2 == 120 || data2 == 121 || data2 == 123)) {
    if (data2 != 121)
      releaseAllKeys();
    if (data2 != 123) {
      sustain_down = false;
      std::fill(std::begin(key_sustained), std::end(key_sustained), false);
      if (sustain_sent != 0) {
        commands_queue.push(0x50);
        sustain_sent = 0;
      }
      setSostenuto(false);
      setSoft(false);
    }
  }
}

void Mcu::loadSounds(const u8 *temp_ic5, const u8 *temp_ic6, const u8 *temp_ic7, const u8 *temp_paramsrom, size_t from_addr)
{
  sound_chip.load_samples(temp_ic5, temp_ic6, temp_ic7);
  buildParamsImage(params_rom, temp_paramsrom, from_addr);
  params = params_rom;
}

void Mcu::buildFullParamsImage(u8 *out, const u8 *temp_paramsrom)
{
  for (size_t srcpos = 0x00; srcpos < 0x20000; srcpos++) {
    out[srcpos] = UNSCRAMBLE_DATA_CPUB(temp_paramsrom[UNSCRAMBLE_ADDR_PARAMS(srcpos)]);
  }
}

void Mcu::buildParamsImage(u8 *out, const u8 *temp_paramsrom, size_t from_addr)
{
  std::vector<u8> params_rom_tmp(0x20000);
  for (size_t srcpos = 0x00; srcpos < 0x20000; srcpos++) {
    params_rom_tmp[srcpos] = UNSCRAMBLE_DATA_CPUB(temp_paramsrom[UNSCRAMBLE_ADDR_PARAMS(srcpos)]);
  }

  for (size_t srcpos = 0x00; srcpos < 0x20000; srcpos++) {
    out[srcpos] = 0xff;
  }

  size_t from_addr_aligned = from_addr >> 15 << 15;
  for (size_t srcpos = 0x00; srcpos < 0x8000; srcpos++) {
    out[srcpos+0x8000] = params_rom_tmp[srcpos+from_addr_aligned];
  }

  size_t target = (from_addr - from_addr_aligned) + 0x4000;
  out[0x00] = 0x01;
  out[0x01] = (target >> 8) & 0xff;
  out[0x02] = target & 0xff;
}

void Mcu::useSounds(const SoundChip::WaveRom *wave, const u8 *paramsImage)
{
  sound_chip.use_wave_rom(wave);
  params = paramsImage ? paramsImage : params_rom;
}

void Mcu::prepareReplay()
{
  // Envelope level of the loudest part of each voice (env_value >> 20, a log
  // scale of about 0.38 dB per step). Measured over the patches: a note's
  // attack peaks near 250 at velocity 127 and about 0.63 lower per velocity
  // step; below ~150 (some 37 dB under full level) it is barely audible.
  int level[128] = {0};
  for (int v = 0; v < 16; v++) {
    int lv = sound_chip.voice_level(v);
    // voice -> key: the RD-200 firmware keeps the key at $30+v and marks a
    // voice in use with bit 0 of $50+v; the MK-80 firmware keeps key - 15
    // at $20+v and a non-zero state at $40+v
    int key = mk80_firmware ? (ram[0x20 + v] & 0x7f) + 15 : ram[0x30 + v] & 0x7f;
    bool used = mk80_firmware ? ram[0x40 + v] != 0 : (ram[0x50 + v] & 0x01) != 0;
    if (used && key < 128 && lv > level[key])
      level[key] = lv;
  }
  // note-ons CPU-B has not taken in yet (no voice so far): their velocity
  u8 pending_vel[128] = {0};
  for (size_t i = 0; i + 2 < commands_queue.size(); i++)
    if (commands_queue.at(i) == 0xC0)
      pending_vel[commands_queue.at(i + 1) & 0x7f] = commands_queue.at(i + 2);
  for (int key = 0; key < 128; key++) {
    u8 vel = 0;
    if (!key_count[key] && !key_sustained[key] && !key_sostenuto[key]) {
      vel = 0;
    } else if (pending_vel[key]) {
      vel = pending_vel[key];
    } else if (replayed[key] && replay_vel[key] &&
               frame_count - replay_frame[key] < 1600) {
      // replayed moments ago (switches in quick succession): its attack may
      // not have risen yet, so its level says little; keep its velocity
      vel = replay_vel[key];
    } else if (level[key] >= 150) {
      int v = (int)lround(127.0 - (250.0 - level[key]) / 0.63);
      // never louder than the note was struck (the estimate overshoots
      // slightly, which would build up over repeated switches)
      int cap = strike_vel[key] ? strike_vel[key] : 127;
      vel = (u8)std::min(cap, std::max(1, v));
    }
    replay_vel[key] = vel;
  }
}

void Mcu::replayKeys()
{
  auto audible = [this](int key) {
    return replay_vel[key] && firmwareKey((u8)key) &&
           (key_count[key] || key_sustained[key] || key_sostenuto[key]);
  };
  auto strike = [this](u8 key) {
    commands_queue.push(0xB0);
    commands_queue.push(key);
    commands_queue.push(0x00);
    commands_queue.push(0xC0);
    commands_queue.push(key);
    commands_queue.push(replay_vel[key]);
    replayed[key] = true;
    replay_frame[key] = frame_count;
  };
  auto release = [this](u8 key) {
    commands_queue.push(0xB0);
    commands_queue.push(key);
    commands_queue.push(0x00);
  };

  // Sostenuto marks the voices whose keys are down when CPU-B gets 6F, so:
  // strike the keys it held, press it again, release those of them whose
  // keys are up, and only then strike the other keys.
  bool any_sostenuto = false;
  for (u8 key = 0; key < 128; key++) {
    if (!audible(key) || !key_sostenuto[key])
      continue;
    if (commands_queue.space() < 6)
      return;
    strike(key);
    any_sostenuto = true;
  }
  if (any_sostenuto && sostenuto_down) {
    commands_queue.push(0x6F);
    for (u8 key = 0; key < 128; key++)
      if (audible(key) && key_sostenuto[key] && !key_count[key] &&
          commands_queue.space() >= 3)
        release(key);
  }

  for (u8 key = 0; key < 128; key++) {
    if (!audible(key) || key_sostenuto[key])
      continue;
    if (commands_queue.space() < 9)
      return;
    strike(key);
    if (!key_count[key])  // only held by the sustain pedal: release it again
      release(key);
  }
}
