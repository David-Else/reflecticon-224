// esp2.hpp - Ensoniq ES5511 (ESP2) functional core for the DP Pro emulation. C++17, no dependencies.
//
// Written from the chip's specification: "ESP2, Ensoniq Signal Processor 2", Parts I-III (Ensoniq, 1995), by
// David Andreas, Jon Dattorro and J. William Mauchly, as published at
// https://freeverb3-vst.sourceforge.io/doc/ESP2.pdf. No other ESP2 emulator was used (none was found to compare with).
//
// The paths below are the DP Pro research project's, where this file comes from. A port of tools/esp2sim.py, which
// is the reference: this core matches it bit for bit (src/esp2/test_esp2.cpp checks every output sample and a CRC
// of the final state). The spec as text: the Ensoniq folder's docs/ESP2-spec-1995.txt. The datapath model and the
// 20 spec choices it inherits from the Python are in notes/2026-12-01-0320-dppro-round1.md section 7-8; the choices
// new to this port (mostly the host interface) are in notes/2026-12-03-0420-esp2-cpp-core.md.
//
// ==================================================================================================
// API for a host (68340) emulator
// ==================================================================================================
//
//   esp2::Chip chip(mem_lo, mem_words, trunc);
//       Delay memory is the word window [mem_lo, mem_lo + mem_words) of the 24-bit external address
//       space (esp2sim.py: mem_lo=$700000, mem_words=$200000).  Other addresses alias into it
//       modulo mem_words (the Python raises IndexError there, except just below mem_lo, where its
//       negative list index gives the same alias).  trunc = magnitude truncation of WR data:
//       Trunc::Off (Python default), T16, T24, or FromHardConf (MAG_TRUNC/TRUNC_WIDTH bits 11/12
//       of the HARD_CONF SPR, read at each WR; not in the Python, which takes trunc as an argument).
//       The chip comes up in the spec's reset state: HOST_CNTL = $04, i.e. halted (spec 10.1).
//
//   ---- host bus ----------------------------------------------------------------------------------
//   uint8_t host_read(unsigned a);   void host_write(unsigned a, uint8_t v);
//       a = HA[4:0] (0..31, higher bits ignored).  One call per 68k byte access.  In the DP Pro the
//       68340 sees ESP-A at $440000 + a and ESP-B at $480000 + a (one host register per byte
//       address, notes round 1 section 2; the driver at $30872/$308EA uses these offsets).
//
//       a      register             write                                read
//       $00-0B HOST_INST_DATA_B11-0 byte of the 96-bit word, B11 = W[95:88]   same byte
//       $0C/0D HOST_INST_ADDR1/0    10-bit instruction address               same
//       $0F    HOST_INST_CNTL       bit0 RW\; bit7=1 starts the transfer     bit7 PEND (always 0
//                                   ($80 write, $81 read), bit7=0 no-op      here), bits6:1 = 2
//                                                                            (revision), bit0 RW\.
//       $11-13 HOST_GPR_DATA_B2-0   data byte (also the HOST_GPR_DATA SPR $1CF)   same
//       $14/15 HOST_GPR_ADDR1/0     10-bit GPR/AOR/SPR address               same
//       $17    HOST_GPR_CNTL        bit0 RW\; bit7=1 requests the transfer   bit7 PEND, bit0 RW\
//                                   ($80 write, $81 read); bit7=0 cancels a request still pending
//       $19    HOST_CNTL            bits 6:0 (bit 7 is read-only)            bits 6:0, bit7 HALT_JUMP
//       $1B-1D HOST_ESP_FACE_B2-0   byte (also the HOST_ESP_FACE SPR $1C8)   same
//       other  reserved             ignored                                  $00
//
//       Instruction transfers complete inside host_write (PEND never reads 1).  Equivalent to the
//       hardware's "at the next instruction cycle": spec 12.2 allows an instruction access on
//       every cycle, halted or not, with no hazards; this core fetches the word at the start of
//       each step() and has no prefetch queue, so a word stored between two steps is first used by
//       exactly the step that would follow a next-cycle transfer; and one instruction cycle
//       (100 ns at the nominal 40 MHz clock) is shorter than one 68340 bus access, so no host can
//       poll PEND in time to see it set.  Words are predecoded when written.
//
//       GPR transfers (spec 12.1) complete
//         - at once, inside host_write, while the chip is halted (HOST_HALT, or ESP_HALT with
//           ESP_HALT_EN) or suspended by BIOZ (BIOZ bit set): spec 12.1 and 9.2, the ALU then
//           runs HOST continuously.  A pending request also completes the moment the chip halts
//           or suspends (end of a BIOZ's latent line = the suspension loop's first HOST);
//         - otherwise at the next HOST ALU instruction that executes (not skipped).  A write goes
//           through the normal ALU path (stored at the next line, CMR/CCR at once); a read samples
//           the register at that ALU fetch.  The BIOZ line itself does not transfer: per the spec's
//           pseudo-code BIOZ is "MOV REF > REF", and host access happens in the suspension after
//           its latent line (above).
//       Writes use the same register write as the program's ALU store (esp2sim.py wr()), reads the
//       ALU read path (rd()), so MACP_HC, CMR, CCR etc. behave as for a MOV.  While halted or
//       suspended the host sees the drained pipeline: a host write cancels an ALU store still in
//       flight to the same register, and a host read of a plain register returns the in-flight
//       value.  A host write to the PC while halted or suspended loads the PC and clears a pending
//       jump (spec 9.2, which also clears HALT_JUMP); at run time a PC write is ignored, as the
//       Python ignores program writes to the PC (the spec calls the result indeterminate).
//
//       HOST_CNTL ($19, also the HOST_CNTL_SPR $1CE):
//         bit0 ESP_HALT_EN, bit1 ESP_HALT   halted while both are set (ESP_HALT can also be set by
//                                           the program through HOST_CNTL_SPR; the ALU store delay
//                                           gives the spec's one-line HALT latency).
//         bit2 HOST_HALT                    halted.  Reset value.
//         bit3 IOZ status                   set by ioz_edge() when IOZ_EN; also writable.
//         bit4 IOZ_EN                       ioz_edge() sets IOZ status only when set.
//         bit5 BIOZ                         set when the chip suspends (end of the line after an
//                                           executed BIOZ); suspended while set.  Host-writable.
//                                           IOZ status and BIOZ both set clear each other (resume),
//                                           as the spec's HOST_CNTL test expects ($AE reads $06).
//         bit6 SINGLE_STEP                  after each executed line HOST_HALT is set.
//         bit7 HALT_JUMP (read-only)        halted or suspended with a taken jump still pending.
//       Halt and suspension freeze the whole pipeline (pending ALU store, pending RD, pending jump,
//       BIOZ latency): resuming continues exactly as if no time had passed.  This is what the
//       Python's frame boundary does, and keeps a halted/stepped run identical to a free run (the
//       hardware drains the pipeline instead, so single-stepping there loses latencies, spec 9.3).
//       The DP Pro firmware loads with HOST_CNTL = $04 and starts the chip with $31 (ESP_HALT_EN |
//       IOZ_EN | BIOZ: suspended at PC 0 until the first IOZ edge), 68k code $3112A / $3124E.
//
//   ---- execution ---------------------------------------------------------------------------------
//   int run_frame(int limit = 4096);
//       One sample period, = esp2sim.py run_frame().  If suspended, delivers an IOZ edge (resumes
//       if IOZ_EN is set), then executes lines until the chip suspends again.  Returns the number of
//       lines executed; 0 if it could not run (halted, or suspended with IOZ_EN clear); the count so
//       far if the chip halted mid-frame (ESP_HALT, SINGLE_STEP); -1 if `limit` lines passed with
//       no suspension (the Python raises RuntimeError).  A freshly started chip (not suspended)
//       runs from its PC to the first suspension, like the Python's first frame.
//   bool step();
//       One instruction line, = esp2sim.py step().  Does nothing and returns false while halted or
//       suspended.  Returns true when this line ends the frame (the chip is now suspended).
//   void ioz_edge();
//       A rising edge on the IOZ pin: if IOZ_EN, sets IOZ status (resumes a suspended chip).  Only
//       needed by hosts that drive step() themselves.
//
//   ---- audio in / out ----------------------------------------------------------------------------
//   The Python has no serial shift timing: the SER SPRs are plain registers and its harness pokes
//   inputs before a frame and reads outputs after it.  Same here:
//     ser_write(n, left, right)   before run_frame()   SERnL = $3EF - 2n, SERnR = $3EE - 2n
//     ser_left(n), ser_right(n)   after run_frame()    (sign-extended 24-bit)
//     poke_reg(a, v), peek_reg(a) any register's storage, like esp2sim.py's chip.reg[a] (the
//                                 standalone harness uses gFF/gFE in and gFD/gFC out).
//
//   ---- indirect operands (spec 4; the same in the Python) ----------------------------------------
//   INDIRECT / INDIRINC / INDIRDEC in any operand field take the INDIRA-G pointer instead (not the
//   A operand of MOVcc/Jcc/JScc/RScc, not the B operand of REPT).  Post-modify at the end of the
//   line unless that unit is skipped.  Pointers are 10-bit registers.  See exec_line().
//
//   ---- program flow (the same in the Python; its docstring has the details) ----------------------
//   One line is queued behind the PC.  Jcc/JScc/RScc are latent (the queued line runs, then the
//   branch) and taken only when the condition holds.  JScc pushes the line after the queued one on
//   PCSTACK0-3; RScc pops PCSTACK0 and moves B > C.  REPT sets REPT_END = A, REPT_ST = the queued
//   line, REPT_CNT = the B field, then MOV B > C.  When the block's last line is queued with
//   REPT_CNT != 0, REPT_ST is queued behind it (no latency) and REPT_CNT decrements.
//
//   ---- not modelled (as in the Python) -----------------------------------------------------------
//   SPR hazards (spec 6), the HALT-before-REPT case of spec 3.4, serial interface timing, IFLG,
//   refresh side effects, MAC seed 3.  unimpl_flags() reports when a program hits one; unimpl_spr_read/write(a) name
//   the SPR addresses behind the SPR flags.
// ==================================================================================================
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace esp2 {

enum class Trunc : uint8_t { Off = 0, T16 = 16, T24 = 24, FromHardConf = 1 };

// Predecoded instruction (field layout: notes round 1 section 5).
struct Insn {
	uint16_t A, B, C;       // ALU operands, W[95:86] W[85:76] W[75:66]
	uint16_t D, E, F;       // MAC operands, W[59:50] W[49:40] W[39:30]
	uint16_t G;             // AGEN AOR, W[19:11] | $200
	uint8_t aop, mop, gop;  // W[65:61], W[29:25], W[10:8]
	uint8_t rgn, lat;       // W[7:5], W[4:1]
	int8_t sh;              // W[24:21] - 7
	bool askip, mskip, gskip;  // W[60], W[20], W[0]
	// Derived at predecode, for speed: operand access kinds.  Reads (A B D E G): 0 = plain
	// storage, 1 = constant cX (ZERO REF ONE HALF MINUS1), 2 = special SPR.  Writes (C F):
	// 0 = plain storage, 1 = dropped (ZERO REF REFINST REFPT), 2 = special SPR.
	uint8_t kA, kB, kD, kE, kG, kC, kF;
	uint32_t cA, cB, cD, cE, cG;
	// Indirect operands (spec 4): 2 bits per field, A in bits 1:0 ... G in bits 13:12;
	// 0 = direct, 1 = INDIRECT, 2 = INDIRINC, 3 = INDIRDEC.  Zero on almost every line.
	uint16_t ind;
};

class Chip {
public:
	static constexpr unsigned kLines = 1024;  // 10-bit PC and instruction address

	// HOST_CNTL bits (spec 12.3)
	static constexpr uint8_t HC_ESP_HALT_EN = 0x01, HC_ESP_HALT = 0x02, HC_HOST_HALT = 0x04,
		HC_IOZ = 0x08, HC_IOZ_EN = 0x10, HC_BIOZ = 0x20, HC_SINGLE_STEP = 0x40, HC_HALT_JUMP = 0x80;

	// unimpl_flags() bits: the program used something neither model implements.
	static constexpr uint32_t UNIMPL_SPR_READ = 1, UNIMPL_SPR_WRITE = 2, UNIMPL_ALU_OP = 4,
		UNIMPL_MAC_SEED3 = 8, UNIMPL_PC_WRITE = 16;

	explicit Chip(uint32_t mem_lo = 0x700000, uint32_t mem_words = 0x200000, Trunc trunc = Trunc::Off);

	// Power-on reset: registers, memory and instruction memory zeroed, HOST_CNTL = $04 (halted).
	void reset();

	// ---- host bus (see top of file) ----
	uint8_t host_read(unsigned a);
	void host_write(unsigned a, uint8_t v);

	// ---- execution ----
	int run_frame(int limit = 4096);
	bool step();
	void ioz_edge();
	bool halted() const {
		return (cntl_ & HC_HOST_HALT) || (cntl_ & (HC_ESP_HALT | HC_ESP_HALT_EN)) == (HC_ESP_HALT | HC_ESP_HALT_EN);
	}
	bool suspended() const { return (cntl_ & HC_BIOZ) != 0; }

	// ---- audio I/O and direct register access (no pipeline effects) ----
	void ser_write(unsigned n, int32_t left, int32_t right) { poke_reg(0x3EF - 2 * (n & 7), uint32_t(left)); poke_reg(0x3EE - 2 * (n & 7), uint32_t(right)); }
	int32_t ser_left(unsigned n) const { return sext24(peek_reg(0x3EF - 2 * (n & 7))); }
	int32_t ser_right(unsigned n) const { return sext24(peek_reg(0x3EE - 2 * (n & 7))); }
	uint32_t peek_reg(unsigned a) const;           // storage of register a (24 bits)
	void poke_reg(unsigned a, uint32_t v);         // store v & $FFFFFF into register a's storage
	static int32_t sext24(uint32_t v) { return int32_t(v << 8) >> 8; }

	// ---- back doors for loaders, debuggers and tests ----
	// Program-visible register access: read_reg = the ALU/MAC read path (constants, MACH/MACL,
	// CCR, ...), write_reg = the ALU store (esp2sim.py rd()/wr()).
	uint32_t read_reg(unsigned a) const { return rd(a & 0x3FF); }
	void write_reg(unsigned a, uint32_t v) { wr(a & 0x3FF, v); }
	void write_insn(unsigned addr, const uint8_t bytes[12]);   // bytes[0] = W[95:88]
	void read_insn(unsigned addr, uint8_t bytes[12]) const;
	const Insn &insn(unsigned addr) const { return prog_[addr & (kLines - 1)]; }
	static Insn predecode(const uint8_t bytes[12]);
	// External memory, by 24-bit address (aliased into the window).  No host path exists for
	// these on the chip; the DP Pro firmware fills delay memory with an ESP2 program.
	uint32_t mem_read(uint32_t maddr) const { return mem_[midx(maddr & 0xFFFFFF)]; }
	void mem_write(uint32_t maddr, uint32_t v) { mem_[midx(maddr & 0xFFFFFF)] = v & 0xFFFFFF; }

	// ---- state ----
	unsigned pc() const { return pc_; }
	uint8_t host_cntl() const { return cntl_read(); }
	Trunc trunc() const { return trunc_; }
	void set_trunc(Trunc t) { trunc_ = t; }
	uint32_t mem_lo() const { return mem_lo_; }
	uint32_t mem_words() const { return uint32_t(mem_.size()); }
	uint64_t lines_executed() const { return lines_; }
	uint32_t unimpl_flags() const { return unimpl_; }
	// Debug: which SPR addresses raised UNIMPL_SPR_READ / UNIMPL_SPR_WRITE (bit a of word a/64).
	bool unimpl_spr_read(unsigned a) const { return (unimpl_rd_[(a & 0x3FF) >> 6] >> (a & 63)) & 1; }
	bool unimpl_spr_write(unsigned a) const { return (unimpl_wr_[(a & 0x3FF) >> 6] >> (a & 63)) & 1; }
	// CRC-32 of the full state, the same stream as esp2sim.py state_crc().  The three SPRs shared
	// with the host interface ($1C8, $1CE, $1CF) live outside the register array here and enter
	// as the array's zeros, which is what the Python holds for every ROM program (none uses them).
	uint32_t state_crc() const;

private:
	// register file
	uint32_t rd(unsigned a) const;
	uint32_t rd_special(unsigned a) const;
	void wr(unsigned a, uint32_t v);
	void wr_special(unsigned a, uint32_t v);
	static bool plain_reg(unsigned a);
	static uint8_t read_kind(unsigned a, uint32_t &c);
	static uint8_t write_kind(unsigned a);
	uint32_t rdk(unsigned a, uint8_t k, uint32_t c) const { return k == 0 ? reg_[a] : k == 1 ? c : rd_special(a); }
	void wrk(unsigned a, uint8_t k, uint32_t v) { if (k == 0) reg_[a] = v & 0xFFFFFF; else if (k == 2) wr_special(a, v & 0xFFFFFF); }
	uint32_t ccr_view() const { return ccr_ | ((cntl_ & HC_IOZ) ? 0x100u : 0u); }
	uint8_t cntl_read() const { return uint8_t(cntl_ | (((halted() || suspended()) && jmp_pend_ && !rept_loop_) ? HC_HALT_JUMP : 0)); }
	void cntl_normalize() { if ((cntl_ & (HC_IOZ | HC_BIOZ)) == (HC_IOZ | HC_BIOZ)) cntl_ &= uint8_t(~(HC_IOZ | HC_BIOZ)); }
	uint32_t midx(uint32_t addr) const;
	unsigned trunc_width() const;

	bool exec_line();
	void resolve_indirect(Insn &x) const;   // substitute the pointer SPRs into x's fields
	void post_modify(uint16_t ind, bool alu_go, bool mac_go, bool agen_go);
	void host_alu_access();      // HOST instruction with a GPR request pending
	void gpr_transfer_idle();    // GPR request while halted or suspended

	// execution state (esp2sim.py ESP2 attributes)
	uint32_t reg_[0x400];          // GPR, SPR, AOR share one 10-bit space
	int64_t mac_ = 0, macp_ = 0;   // 52-bit signed MAC latch, preload latch
	uint32_t ccr_ = 0, cmr_ = 0;
	unsigned pc_ = 0;
	bool alu_pend_ = false;  unsigned alu_dest_ = 0;  uint32_t alu_val_ = 0;   // alu_pending
	uint8_t alu_dest_kind_ = 0;                                                 // write_kind(alu_dest_)
	bool rd_pend_ = false;   unsigned rd_dil_ = 0;    uint32_t rd_addr_ = 0;   // rd_pending
	bool jmp_pend_ = false;  unsigned jmp_target_ = 0;   // jmp_pending: the line queued behind pc_, if not pc_ + 1
	bool rept_loop_ = false;                             // rept_loop: ... set by a REPT loop-back, not a JMP-class op
	uint8_t bioz_ = 0;             // halt_after: 0 None, 1 True, 2 'next'
	Trunc trunc_;
	uint32_t mem_lo_;
	uint32_t mem_mask_;            // mem_words - 1 when a power of two, else 0
	std::vector<uint32_t> mem_;
	Insn prog_[kLines];
	uint8_t raw_[kLines][12];
	uint64_t lines_ = 0;
	mutable uint32_t unimpl_ = 0;   // set from the const read path too
	mutable uint64_t unimpl_rd_[16] = {}, unimpl_wr_[16] = {};

	// host interface state
	uint8_t inst_data_[12];
	unsigned inst_addr_ = 0;
	uint8_t inst_rw_ = 0;
	uint32_t gpr_data_ = 0;        // HOST_GPR_DATA_B2..0 = SPR $1CF
	unsigned gpr_addr_ = 0;
	uint8_t gpr_rw_ = 0;
	bool gpr_pend_ = false;
	uint8_t cntl_ = HC_HOST_HALT;  // HOST_CNTL bits 6:0 = SPR $1CE (bit 7 computed)
	uint32_t face_ = 0;            // HOST_ESP_FACE_B2..0 = SPR $1C8
};

}  // namespace esp2
