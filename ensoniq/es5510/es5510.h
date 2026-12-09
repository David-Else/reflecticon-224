// license:BSD-3-Clause
// copyright-holders:Christian Brunschen
/**********************************************************************************************
 *
 *   es5510.h - Ensoniq ES5510 (ESP) core, standalone C++17 port
 *
 *   Ported from MAME src/devices/cpu/es5510/es5510.{h,cpp} by Christian Brunschen
 *   (BSD-3-Clause). The MAME device framework, logging, save states and disassembler hooks
 *   are removed. The execution pipeline, ALU, MAC and address generator follow MAME.
 *   Every deliberate difference from MAME is a field of ES5510::Options, listed with its
 *   evidence in README.md next to this file; Options::mame() turns all of them off.
 *
 *   Merged 2026-12-01 from two ports of the same MAME code: ensoniq/dp4/core/es5510.* (DP/4)
 *   and ensoniq/dp2/emu/es5510.* (DP/2).
 *
 **********************************************************************************************/
#pragma once
#include <cstdint>
#include <vector>

namespace ensoniq {

struct ES5510Options {
	// Words of delay DRAM. DP/4: one 64K x 16 DRAM per ESP. MAME: 1M.
	uint32_t dram_words = 1u << 16;

	// Delay-line address. Mame: ((DBASE + offset) % (DLENGTH + inc)) & mask, so fraction bits
	// below the address LSB (DBASE = $FFFFFF on the DP/4) can carry into the address.
	// Masked: DBASE, offset and DLENGTH are masked to the MEMSIZ address bits first.
	enum class DelayAddr { Mame, Masked };
	DelayAddr delay_addr = DelayAddr::Masked;

	// 24 -> 16-bit conversion into the DOL FIFO. Mame: floor (truncate toward -inf). A real ES5510
	// (rev 6) floors too: Giulio Zausa's measurement, MAME PR #15527 (comment of 2026-06-15).
	enum class DolRound { Floor, TowardZero };
	DolRound dol_round = DolRound::Floor;

	// MAME feeds DIL to the ALU as (int16 << 8), sign bits above bit 23 included, which sets
	// the carry flag of ADD/SUB/CMP for negative DIL and changes Z of OR/XOR. false = the
	// 24-bit pattern only (a 24-bit ALU). The MAC is the same either way.
	bool dil_alu_sign_extend = false;

	// Host GPR/INSTR select writes ($80/$A0/$C0/$E0). true: while running, the transfer waits
	// for the next END and Host Access OK/ (host control bit 2) reads 1 until then; while
	// halted it happens at once (spec 5.1.2, 5.2.1, 5.4.1). false (MAME): always at once.
	bool host_transfer_at_end = true;

	// Host read of $12. true: bit 0 Refresh Disable as written, bit 1 RAM Clear in progress,
	// bit 2 Host Access OK/ (1 = busy). false (MAME): always 0.
	bool host_status_real = true;

	// Host read of $16. true: the PC (running: PC at the frame start + set_frame_slot();
	// halted: a free-running count, since the PC drives internal refresh while halted, spec
	// 5.4.1; the count's range is a guess). false (MAME): always $27.
	bool host_pc_real = true;

	// Halted-state DRAM activity, one location per instruction slot of idle() (spec 5.4.1):
	// RAM Clear (host control bit 1) clears DLENGTH/MEMSIZ locations from DBASE = DLENGTH
	// down and bit 1 reads 1 until done; with Refresh Disable clear, refresh decrements DBASE.
	// false (MAME): RAM Clear zeroes all of DRAM at once; DBASE does not move while halted.
	bool halt_dram_timed = true;

	// Host read-back of DLENGTH/ABASE/BBASE/SIGREG ($F5/$F6/$F7/$F9) returns the low 4 bits
	// as 1s. Evidence: the DP/4 OS ORs $0F into the expected value before comparing the
	// read-back of exactly these four (esp_write_gpr, $C5CB). MAME: the stored value.
	bool spr_readback_low_ones = true;

	// When the skip test of a skippable instruction N is made. false (MAME): at the start of N,
	// before ALU result N-1 is written, so a CCR or CMR written by N-1 only acts from N+1 on.
	// true: after ALU result N-1 is written, so N-1's flags (or a CMP/CMR write at N-1) decide N.
	// Spec 3.3.3: CCR bits "will be active for the conditional execution of both the ALU and
	// Multiplier phases of the subsequent microinstruction cycle", and 4.2.1 has a block of
	// skippable steps share the condition set just before it. DP/2 and DP/4 programs set CMR with
	// MOV directly before the skippable step; under MAME's order they fall silent. Reported first by
	// David Löwenfels (MAME issue #16704, 2026-11-03); found again by the DP/2 session (2026-12-01).
	bool skip_after_alu_write = true;

	static ES5510Options dp4() { return ES5510Options(); }
	static ES5510Options mame() {
		ES5510Options o;
		o.dram_words = 1u << 20; o.delay_addr = DelayAddr::Mame; o.dol_round = DolRound::Floor;
		o.dil_alu_sign_extend = true; o.host_transfer_at_end = false; o.host_status_real = false;
		o.host_pc_real = false; o.halt_dram_timed = false; o.spr_readback_low_ones = false;
		o.skip_after_alu_write = false;
		return o;
	}
};

class ES5510 {
public:
	using Options = ES5510Options;

	explicit ES5510(const Options &o = Options());
	const Options &options() const { return opt; }

	void reset();

	// ---- host bus (what the CPU sees at the chip's 8-bit register address) -------------------
	uint8_t host_r(uint8_t offset);
	void host_w(uint8_t offset, uint8_t data);
	void set_halt_line(bool high) { halt_line = high; }
	bool halted() const { return state == STATE_HALTED; }
	bool host_busy() const { return pending_select >= 0; }
	// Running: how many instruction slots of the current (not yet executed) frame have passed
	// when the host reads $16. A frame-stepped machine sets this from its clock before a read.
	void set_frame_slot(int slot) { frame_slot = slot; }

	// ---- execution ------------------------------------------------------------------------------
	// Execute up to max_steps instructions; stops after an END. Returns the instructions executed.
	// Halted with the HALT line high: does nothing (call idle()). Halted with HALT low: starts
	// at PC 0 (MAME execute_run). At END the HALT line is sampled: high -> halted.
	int run_frame(int max_steps = 256);
	// Halted-state housekeeping for `slots` instruction periods: RAM Clear progress and the PC
	// refresh count. Running: no effect.
	void idle(int slots);
	bool frame_ended() const { return ended; }
	int last_frame_steps() const { return last_steps; }

	// ---- direct access (test benches and image runners; same as halted host writes) ----------
	void write_gpr(uint8_t reg, int32_t value) { write_reg(reg, value); }
	void write_instr(uint8_t addr, uint64_t value) { if (addr < 160) instr[addr] = value & 0xffffffffffffULL; }
	int32_t read_gpr(uint8_t reg) { return read_reg(reg); }
	uint64_t read_instr(uint8_t addr) const { return addr < 160 ? instr[addr] : 0; }
	int32_t read_reg(uint8_t reg);
	void write_reg(uint8_t reg, int32_t value);
	int16_t &dram_at(uint32_t addr) { return dram[addr & dram_mask]; }
	int32_t get_dbase() const { return dbase; }
	uint8_t get_pc() const { return pc; }

	// serial registers: offset 0..7 = SER0L, SER0R, SER1L, SER1R, SER2L, SER2R, SER3L, SER3R
	int16_t ser_r(int offset) const;
	void ser_w(int offset, int16_t data);

	// ---- DP/2-port compatible names --------------------------------------------------------------
	void run_once() { run_frame(256); }
	int32_t gpr_raw(int r) const { return r < 0xc0 ? gpr[r] : 0; }
	void write_dram(int addr, int16_t v) { dram[addr & dram_mask] = v; }

	// Called after every host GPR/INSTR select is carried out (sel = $80/$A0/$C0/$E0, addr = the
	// GPR/INSTR number); for machines that log what their firmware loads. Not called by write_gpr().
	using TransferHook = void (*)(void *ctx, uint8_t sel, uint8_t addr, int32_t gpr, uint64_t instr);
	void set_transfer_hook(TransferHook h, void *ctx) { hook = h; hook_ctx = ctx; }

	// statistics
	uint64_t instr_count = 0, mac_overflows = 0, alu_saturations = 0;

private:
	enum op_src_dst_t { SRC_DST_REG = 1, SRC_DST_DELAY = 2, SRC_DST_BOTH = 3 };
	struct op_select_t { op_src_dst_t alu_src, alu_dst, mac_src, mac_dst; };
	enum ram_control_access_t { RAM_CONTROL_DELAY = 0, RAM_CONTROL_TABLE_A, RAM_CONTROL_TABLE_B, RAM_CONTROL_IO };
	enum ram_cycle_t { RAM_CYCLE_READ = 0, RAM_CYCLE_WRITE = 1, RAM_CYCLE_DUMP_FIFO = 2 };
	struct ram_control_t { ram_cycle_t cycle; ram_control_access_t access; };
	struct alu_op_t { int operands; const char *opcode; };
	enum state_t { STATE_RUNNING, STATE_HALTED };

	static const alu_op_t ALU_OPS[16];
	static const op_select_t OPERAND_SELECT[16];
	static const ram_control_t RAM_CONTROL[8];

	struct alu_t {
		uint8_t aReg, bReg; op_src_dst_t src, dst; uint8_t op;
		int32_t aValue, bValue, result; bool update_ccr, write_result;
	};
	struct mulacc_t {
		uint8_t cReg, dReg; op_src_dst_t src, dst; bool accumulate;
		int32_t cValue, dValue; int64_t product, result; bool write_result;
	};
	struct ram_t { int32_t address; bool io; ram_cycle_t cycle; };

	int32_t alu_operation(uint8_t op, int32_t aValue, int32_t bValue, uint8_t &flags);
	void alu_operation_end();
	bool skip_condition(bool skippable) const;
	void step();
	void write_to_dol(int32_t value);
	int16_t round_24_to_16(int32_t v) const;
	int32_t dil24_alu() const { return opt.dil_alu_sign_extend ? int32_t(dil) * 256 : int32_t(uint32_t(uint16_t(dil)) << 8); }
	void do_select(uint8_t sel, uint8_t data);
	int32_t dram_addr_from_dadr() const { return (int32_t(dadr_latch) & memmask) >> memshift; }

	int16_t dram_r(int addr) const { return dram[addr & dram_mask]; }
	void dram_w(int addr, int16_t data) { dram[addr & dram_mask] = data; }

	Options opt;

	// execution state
	state_t state = STATE_RUNNING;
	bool halt_line = false;
	uint8_t pc = 0;
	bool ended = false;
	int last_steps = 0;
	int32_t gpr[0xc0];
	uint64_t instr[160];
	std::vector<int16_t> dram;
	uint32_t dram_mask;
	int16_t ser0r, ser0l, ser1r, ser1l, ser2r, ser2l, ser3r, ser3l;
	int64_t machl;
	bool mac_overflow;
	int16_t dil;
	int32_t memsiz, memmask, memincrement; int8_t memshift;
	int32_t dlength, abase, bbase, dbase, sigreg;
	int mulshift;
	int8_t ccr, cmr;
	int16_t dol[2]; int dol_count;
	alu_t alu; mulacc_t mulacc; ram_t ram, ram_p, ram_pp;

	// host interface state
	int32_t gpr_latch = 0, dil_latch = 0, dol_latch = 0, dadr_latch = 0;
	uint64_t instr_latch = 0;
	uint8_t ram_sel = 0, host_serial = 0;
	uint8_t refresh_disable = 0;
	bool ram_clearing = false;
	int pending_select = -1;   // select register ($80/$A0/$C0/$E0) waiting for END, or -1
	uint8_t pending_data = 0;
	int frame_slot = 0;
	TransferHook hook = nullptr;
	void *hook_ctx = nullptr;
	uint32_t refresh_count = 0;
};

} // namespace ensoniq
