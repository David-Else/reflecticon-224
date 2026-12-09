// license:BSD-3-Clause
// copyright-holders:Christian Brunschen
/***************************************************************************************
 *
 *   es5510.cpp - Ensoniq ES5510 (ESP) core, standalone C++17 port
 *
 *   Ported from MAME src/devices/cpu/es5510/es5510.cpp by Christian Brunschen
 *   (BSD-3-Clause, fetched 2026-12-01). Deviations from MAME are switched by
 *   ES5510::Options and marked "Options::<name>:" below; see README.md.
 *
 ***************************************************************************************/
#include "es5510.h"
#include <cstring>
#include <algorithm>
#include <iterator>

namespace ensoniq {

static inline int32_t sext(int32_t v, int bits) { return int32_t(uint32_t(v) << (32 - bits)) >> (32 - bits); }
static inline int64_t sext64(int64_t v, int bits) { return int64_t(uint64_t(v) << (64 - bits)) >> (64 - bits); }
#define BIT(x, n) (((x) >> (n)) & 1)

constexpr uint8_t FLAG_N = 1 << 7;
constexpr uint8_t FLAG_C = 1 << 6;
constexpr uint8_t FLAG_V = 1 << 5;
constexpr uint8_t FLAG_LT = 1 << 4;
constexpr uint8_t FLAG_Z = 1 << 3;
constexpr uint8_t FLAG_NOT = 1 << 2;
constexpr uint8_t FLAG_MASK = FLAG_N | FLAG_C | FLAG_V | FLAG_LT | FLAG_Z;

static inline uint8_t setFlag(uint8_t ccr, uint8_t flag) { return ccr | flag; }
static inline uint8_t clearFlag(uint8_t ccr, uint8_t flag) { return ccr & ~flag; }
static inline uint8_t setFlagTo(uint8_t ccr, uint8_t flag, bool set) { return set ? setFlag(ccr, flag) : clearFlag(ccr, flag); }
static inline bool isFlagSet(uint8_t ccr, uint8_t flag) { return (ccr & flag) != 0; }

static inline int32_t add(int32_t a, int32_t b, uint8_t &flags) {
	int32_t const aSign = a & 0x00800000;
	int32_t const bSign = b & 0x00800000;
	int32_t const result = a + b;
	int32_t const resultSign = result & 0x00800000;
	bool const overflow = (aSign == bSign) && (aSign != resultSign);
	bool const carry = result & 0x01000000;
	bool const negative = resultSign != 0;
	bool const lessThan = (overflow && !negative) || (!overflow && negative);
	flags = setFlagTo(flags, FLAG_C, carry);
	flags = setFlagTo(flags, FLAG_N, negative);
	flags = setFlagTo(flags, FLAG_Z, (result & 0x00ffffff) == 0);
	flags = setFlagTo(flags, FLAG_V, overflow);
	flags = setFlagTo(flags, FLAG_LT, lessThan);
	return result & 0x00ffffff;
}


static inline int32_t saturate(int32_t value, uint8_t &flags, bool negative) {
	if (isFlagSet(flags, FLAG_V)) {
		flags = setFlagTo(flags, FLAG_N, negative);
		flags = clearFlag(flags, FLAG_Z);
		return negative ? 0x00800000 : 0x007fffff;
	}
	return value;
}

static inline int32_t negate(int32_t value) { return ((value ^ 0x00ffffff) + 1) & 0x00ffffff; }

static inline int32_t asl(int32_t value, int shift, uint8_t &flags) {
	const int32_t src24 = value & 0x00ffffff;
	const bool carry = BIT(src24, 24 - shift);
	const int64_t shifted = int64_t(sext(src24, 24)) << shift;
	const bool overflow = (shifted > 0x007fffffLL) || (shifted < -0x00800000LL);
	const int32_t result = overflow ? ((shifted < 0) ? 0x00800000 : 0x007fffff) : (int32_t(shifted) & 0x00ffffff);
	flags = setFlagTo(flags, FLAG_C, carry);
	flags = setFlagTo(flags, FLAG_V, overflow);
	flags = setFlagTo(flags, FLAG_N, (result & 0x00800000) != 0);
	flags = setFlagTo(flags, FLAG_Z, (result & 0x00ffffff) == 0);
	return result;
}

const ES5510::alu_op_t ES5510::ALU_OPS[16] = {
	{ 2, "ADD" }, { 2, "SUB" }, { 2, "ADDU" }, { 2, "SUBU" }, { 2, "CMP" }, { 2, "AND" }, { 2, "OR" }, { 2, "XOR" },
	{ 1, "ABS" }, { 1, "MOV" }, { 1, "ASL2" }, { 1, "ASL8" }, { 1, "LS15" }, { 1, "DIFF" }, { 1, "ASR" }, { 0, "END" },
};
#define OP_CMP (4)

#define RR SRC_DST_REG
#define DD SRC_DST_DELAY
#define BB SRC_DST_BOTH
const ES5510::op_select_t ES5510::OPERAND_SELECT[16] = {
	{ RR, RR, RR, RR }, { RR, RR, RR, DD }, { RR, RR, RR, BB }, { RR, RR, DD, RR },
	{ RR, RR, DD, BB }, { RR, DD, RR, RR }, { RR, DD, DD, RR }, { RR, BB, RR, RR },
	{ RR, BB, DD, RR }, { DD, RR, RR, RR }, { DD, RR, RR, DD }, { DD, RR, RR, BB },
	{ DD, RR, DD, RR }, { DD, RR, DD, BB }, { DD, BB, RR, RR }, { DD, BB, DD, RR },
};
#undef RR
#undef DD
#undef BB

const ES5510::ram_control_t ES5510::RAM_CONTROL[8] = {
	{ RAM_CYCLE_READ, RAM_CONTROL_DELAY }, { RAM_CYCLE_WRITE, RAM_CONTROL_DELAY },
	{ RAM_CYCLE_READ, RAM_CONTROL_TABLE_A }, { RAM_CYCLE_WRITE, RAM_CONTROL_TABLE_A },
	{ RAM_CYCLE_READ, RAM_CONTROL_TABLE_B }, { RAM_CYCLE_DUMP_FIFO, RAM_CONTROL_DELAY },
	{ RAM_CYCLE_READ, RAM_CONTROL_IO }, { RAM_CYCLE_WRITE, RAM_CONTROL_IO },
};


ES5510::ES5510(const Options &o) : opt(o), dram(o.dram_words), dram_mask(o.dram_words - 1) { reset(); }

void ES5510::reset() {
	state = STATE_RUNNING; pc = 0; ended = false; last_steps = 0;
	std::fill(std::begin(gpr), std::end(gpr), 0);
	std::fill(std::begin(instr), std::end(instr), 0);
	std::fill(dram.begin(), dram.end(), 0);
	ser0r = ser0l = ser1r = ser1l = ser2r = ser2l = ser3r = ser3l = 0;
	machl = 0; mac_overflow = false; dil = 0;
	memsiz = 0x00ffffff; memmask = 0; memincrement = 0x01000000; memshift = 24;
	dlength = abase = bbase = dbase = 0; sigreg = 0; mulshift = 2;
	ccr = cmr = 0; dol[0] = dol[1] = 0; dol_count = 0;
	std::memset(&alu, 0, sizeof(alu)); std::memset(&mulacc, 0, sizeof(mulacc));
	std::memset(&ram, 0, sizeof(ram)); std::memset(&ram_p, 0, sizeof(ram_p)); std::memset(&ram_pp, 0, sizeof(ram_pp));
	gpr_latch = dil_latch = dol_latch = dadr_latch = 0; instr_latch = 0;
	ram_sel = host_serial = refresh_disable = 0; ram_clearing = false;
	pending_select = -1; pending_data = 0; frame_slot = 0; refresh_count = 0;
}

int16_t ES5510::ser_r(int offset) const {
	switch (offset) {
	case 0: return ser0l; case 1: return ser0r; case 2: return ser1l; case 3: return ser1r;
	case 4: return ser2l; case 5: return ser2r; case 6: return ser3l; case 7: return ser3r;
	}
	return 0;
}

void ES5510::ser_w(int offset, int16_t data) {
	switch (offset) {
	case 0: ser0l = data; break; case 1: ser0r = data; break; case 2: ser1l = data; break; case 3: ser1r = data; break;
	case 4: ser2l = data; break; case 5: ser2r = data; break; case 6: ser3l = data; break; case 7: ser3r = data; break;
	}
}

// ---- host interface (MAME host_r / host_w) ----------------------------------------------------

uint8_t ES5510::host_r(uint8_t offset) {
	switch (offset) {
	case 0x00: return (gpr_latch >> 16) & 0xff;
	case 0x01: return (gpr_latch >> 8) & 0xff;
	case 0x02: return (gpr_latch >> 0) & 0xff;
	case 0x03: return (instr_latch >> 40) & 0xff;
	case 0x04: return (instr_latch >> 32) & 0xff;
	case 0x05: return (instr_latch >> 24) & 0xff;
	case 0x06: return (instr_latch >> 16) & 0xff;
	case 0x07: return (instr_latch >> 8) & 0xff;
	case 0x08: return (instr_latch >> 0) & 0xff;
	case 0x09: return (dil_latch >> 16) & 0xff;
	case 0x0a: return (dil_latch >> 8) & 0xff;
	case 0x0b: return 0;
	case 0x0c: return (dol_latch >> 16) & 0xff;
	case 0x0d: return (dol_latch >> 8) & 0xff;
	case 0x0e: return 0xff;
	case 0x0f: return (dadr_latch >> 16) & 0xff;
	case 0x10: return (dadr_latch >> 8) & 0xff;
	case 0x11: return (dadr_latch >> 0) & 0xff;
	case 0x12:
		// Options::host_status_real: MAME returns 0
		if (!opt.host_status_real) return 0;
		return uint8_t(refresh_disable | (ram_clearing ? 0x02 : 0) | (pending_select >= 0 ? 0x04 : 0));
	case 0x16:
		// Options::host_pc_real: MAME returns $27
		if (!opt.host_pc_real) return 0x27;
		if (state == STATE_HALTED) return uint8_t(refresh_count + uint32_t(frame_slot));
		return uint8_t(pc + frame_slot);
	}
	return 0x00;
}

void ES5510::do_select(uint8_t sel, uint8_t data) {
	switch (sel) {
	case 0x80:   // read select: GPR + INSTR into the latches
		if (data < 0xa0) instr_latch = instr[data];
		if (data < 0xc0) gpr_latch = gpr[data] & 0xffffff;
		else if (data >= 0xea) gpr_latch = read_reg(data) & 0xffffff;
		// Options::spr_readback_low_ones
		if (opt.spr_readback_low_ones && (data == 0xf5 || data == 0xf6 || data == 0xf7 || data == 0xf9)) gpr_latch |= 0x0f;
		break;
	case 0xa0: write_reg(data, gpr_latch); break;
	case 0xc0: if (data < 0xa0) instr[data] = instr_latch & 0xffffffffffffULL; break;
	case 0xe0:
		if (data < 0xa0) instr[data] = instr_latch & 0xffffffffffffULL;
		write_reg(data, gpr_latch);
		break;
	}
	if (hook) hook(hook_ctx, sel, data, gpr_latch, instr_latch);
}

void ES5510::host_w(uint8_t offset, uint8_t data) {
	switch (offset) {
	case 0x00: gpr_latch = (gpr_latch & 0x00ffff) | (data << 16); break;
	case 0x01: gpr_latch = (gpr_latch & 0xff00ff) | (data << 8); break;
	case 0x02: gpr_latch = (gpr_latch & 0xffff00) | (data << 0); break;
	case 0x03: instr_latch = (instr_latch & 0x00ffffffffffULL) | (uint64_t(data) << 40); break;
	case 0x04: instr_latch = (instr_latch & 0xff00ffffffffULL) | (uint64_t(data) << 32); break;
	case 0x05: instr_latch = (instr_latch & 0xffff00ffffffULL) | (uint64_t(data) << 24); break;
	case 0x06: instr_latch = (instr_latch & 0xffffff00ffffULL) | (uint64_t(data) << 16); break;
	case 0x07: instr_latch = (instr_latch & 0xffffffff00ffULL) | (uint64_t(data) << 8); break;
	case 0x08: instr_latch = (instr_latch & 0xffffffffff00ULL) | (uint64_t(data) << 0); break;
	case 0x0c: dol_latch = (dol_latch & 0x00ffff) | (data << 16); break;
	case 0x0d: dol_latch = (dol_latch & 0xff00ff) | (data << 8); break;
	case 0x0e: dol_latch = (dol_latch & 0xffff00) | (data << 0); break;
	case 0x0f:
		// MAME: writing the DADR high byte performs the RAM access (the DP/4 OS writes $11 once,
		// then $10 and $0F per word, which fits). DADR maps through MEMSIZ like a program access
		// (David Löwenfels' fix, MAME PR #16705).
		dadr_latch = (dadr_latch & 0x00ffff) | (data << 16);
		if (ram_sel) dil_latch = int32_t(dram_r(dram_addr_from_dadr())) * 256;
		else dram_w(dram_addr_from_dadr(), int16_t(dol_latch >> 8));
		break;
	case 0x10: dadr_latch = (dadr_latch & 0xff00ff) | (data << 8); break;
	case 0x11: dadr_latch = (dadr_latch & 0xffff00) | (data << 0); break;
	case 0x12:
		refresh_disable = data & 0x01;
		if (data & 0x02) {   // RAM Clear: halted only (ignored while running, as in MAME)
			if (state == STATE_HALTED) {
				if (opt.halt_dram_timed) { ram_clearing = true; dbase = dlength; }
				else std::fill(dram.begin(), dram.end(), 0);   // MAME
			}
		}
		break;
	case 0x14: ram_sel = data & 0x80; break;
	case 0x18: host_serial = data; break;
	case 0x1f:   // Halt Enable: with HALT high, halt at once
		if (halt_line) state = STATE_HALTED;
		break;
	case 0x80: case 0xa0: case 0xc0: case 0xe0:
		// Options::host_transfer_at_end: MAME transfers at once
		if (opt.host_transfer_at_end && state == STATE_RUNNING) { pending_select = offset; pending_data = data; }
		else do_select(offset, data);
		break;
	}
}

// ---- execution ------------------------------------------------------------------------------

int ES5510::run_frame(int max_steps) {
	ended = false;
	if (state == STATE_HALTED) {
		if (halt_line) { last_steps = 0; return 0; }
		state = STATE_RUNNING;   // MAME execute_run: HALT released -> start at PC 0
		pc = 0;
	}
	int n = 0;
	while (!ended && n < max_steps) { step(); ++n; }
	last_steps = n;
	return n;
}

void ES5510::idle(int slots) {
	if (state != STATE_HALTED || slots <= 0) return;
	refresh_count += uint32_t(slots);
	if (!opt.halt_dram_timed) return;
	if (ram_clearing) {
		while (slots-- > 0) {
			dram_w((dbase & memmask) >> memshift, 0);
			dbase -= memincrement;
			if (dbase < 0) { dbase = dlength; ram_clearing = false; break; }
		}
	} else if (!refresh_disable) {
		while (slots-- > 0) { dbase -= memincrement; if (dbase < 0) dbase = dlength; }
	}
}

void ES5510::step() {
	uint8_t const instr_pc = pc;
	ram_pp = ram_p;
	ram_p = ram;

	// bounds: MAME indexes instr[pc] and gpr[pc] for any 8-bit PC; here PC >= 160 reads instr[pc % 160]
	// and offset 0 (only reachable by a program without END)
	uint64_t cur_instr = instr[instr_pc % 160];

	// RAM cycle N-2 (if a Read cycle): data read from bus is stored in DIL
	if (ram_pp.cycle != RAM_CYCLE_WRITE) {
		if (ram_pp.io) dil = 0;
		else dil = dram_r(ram_pp.address);
	}

	// start of RAM cycle N
	ram_control_t ramControl = RAM_CONTROL[((cur_instr >> 3) & 0x07)];
	ram.cycle = ramControl.cycle;
	ram.io = ramControl.access == RAM_CONTROL_IO;

	int32_t offset = (instr_pc < 0xc0) ? gpr[instr_pc] : 0;
	switch (ramControl.access) {
	case RAM_CONTROL_DELAY:
		if (opt.delay_addr == Options::DelayAddr::Masked) {
			// Options::delay_addr = Masked: the sum and the modulus use only the address bits
			// selected by MEMSIZ, so fraction bits below the address LSB (DP/4 sets DBASE = $FFFFFF)
			// never carry into the address. With DLENGTH = all memory this is a plain wrap.
			int64_t len = int64_t(dlength & memmask) + memincrement;
			int64_t sum = int64_t(dbase & memmask) + int64_t(offset & memmask);
			ram.address = int32_t((sum % len) >> memshift);
		} else {
			ram.address = (((dbase + offset) % (dlength + memincrement)) & memmask) >> memshift;   // MAME
		}
		break;
	case RAM_CONTROL_TABLE_A: ram.address = ((abase + offset) & memmask) >> memshift; break;
	case RAM_CONTROL_TABLE_B: ram.address = ((bbase + offset) & memmask) >> memshift; break;
	case RAM_CONTROL_IO: ram.address = offset & 0x00fffff0; break;
	}

	uint8_t operandSelect = (uint8_t)((cur_instr >> 8) & 0x0f);
	const op_select_t &opSelect = OPERAND_SELECT[operandSelect];
	bool skippable = (cur_instr & (0x01 << 7)) != 0;
	// Options::skip_after_alu_write = false: test here, before ALU result N-1 is written (MAME)
	bool skip = !opt.skip_after_alu_write && skip_condition(skippable);

	// Write Multiplier result N-1
	if (mulacc.write_result) {
		mulacc.product = (int64_t(sext(mulacc.cValue, 24)) * int64_t(sext(mulacc.dValue, 24))) * (int64_t(1) << mulshift);
		if (mulacc.accumulate) mulacc.result = mulacc.product + machl;
		else mulacc.result = mulacc.product;
		mac_overflow = (mulacc.result < -(int64_t(1) << 47) || mulacc.result >= (int64_t(1) << 47));
		if (mac_overflow) ++mac_overflows;
		machl = mulacc.result;
		int32_t tmp = mac_overflow ? (machl < 0 ? 0x00800000 : 0x007fffff) : int32_t((mulacc.result & 0x0000ffffff000000ULL) >> 24);
		if (mulacc.dst & SRC_DST_REG) write_reg(mulacc.cReg, tmp);
		if (mulacc.dst & SRC_DST_DELAY) write_to_dol(tmp);
	}

	// Start of multiplier cycle N
	mulacc.cReg = (uint8_t)((cur_instr >> 32) & 0xff);
	mulacc.dReg = (uint8_t)((cur_instr >> 40) & 0xff);
	mulacc.src = opSelect.mac_src;
	mulacc.dst = opSelect.mac_dst;
	mulacc.accumulate = ((cur_instr >> 6) & 0x01) != 0;
	if (!opt.skip_after_alu_write) mulacc.write_result = !skip;
	if (mulacc.src == SRC_DST_REG) mulacc.cValue = read_reg(mulacc.cReg);
	else mulacc.cValue = int32_t(uint32_t(uint16_t(dil)) << 8);   // same product as MAME's dil << 8 after sext
	mulacc.dValue = read_reg(mulacc.dReg);

	// Write ALU Result N-1
	if (alu.write_result) {
		uint8_t flags = ccr;
		alu.result = alu_operation(alu.op, alu.aValue, alu.bValue, flags);
		if (alu.op != OP_CMP) {
			if (alu.dst & SRC_DST_REG) write_reg(alu.aReg, alu.result);
			if (alu.dst & SRC_DST_DELAY) write_to_dol(alu.result);
		}
		if (alu.update_ccr) ccr = flags;
	}

	// Options::skip_after_alu_write = true: test after ALU result N-1 is written, so a CCR or
	// CMR written by N-1 decides N (spec 3.3.3). Multiplier result N-1 was written above as before.
	if (opt.skip_after_alu_write) {
		skip = skip_condition(skippable);
		mulacc.write_result = !skip;
	}

	// Start of ALU cycle N
	alu.aReg = (cur_instr >> 16) & 0xff;
	alu.bReg = (cur_instr >> 24) & 0xff;
	alu.op = (cur_instr >> 12) & 0x0f;
	alu.src = opSelect.alu_src;
	alu.dst = opSelect.alu_dst;
	alu.write_result = !skip || (alu.op == OP_CMP);
	alu.update_ccr = !skippable || (alu.op == OP_CMP);

	if (alu.op == 0xf) {
		alu_operation_end();
	} else {
		// Options::dil_alu_sign_extend selects MAME's (int16 << 8) or the 24-bit pattern
		alu_op_t aluOp = ALU_OPS[alu.op];
		if (aluOp.operands == 1) {
			if (alu.src == SRC_DST_REG) alu.bValue = read_reg(alu.bReg);
			else alu.bValue = dil24_alu();
		} else {
			if (alu.src == SRC_DST_REG) alu.aValue = read_reg(alu.aReg);
			else alu.aValue = dil24_alu();
			alu.bValue = read_reg(alu.bReg);
		}
	}

	// RAM cycle N-1
	if (ram_p.cycle != RAM_CYCLE_READ) {
		if (ram_p.cycle == RAM_CYCLE_WRITE) {
			if (!ram_p.io) dram_w(ram_p.address, dol[0]);
		}
		dol[0] = dol[1];
		if (dol_count > 0) --dol_count;
	}

	if (!ended) ++pc;
	++instr_count;
}

// spec 4.2.1: SKIP = NOTm xor ((N.Nm) + (Z.Zm) + (V.Vm) + (C.Cm) + (LT.LTm))
bool ES5510::skip_condition(bool skippable) const {
	if (!skippable) return false;
	bool sat = (ccr & cmr & FLAG_MASK) != 0;
	if (isFlagSet(cmr, FLAG_NOT)) sat = !sat;
	return sat;
}

void ES5510::alu_operation_end() {
	ended = true;
	if (halt_line) state = STATE_HALTED;   // sample the HALT line
	// one host GPR/INSTR transfer per END (Options::host_transfer_at_end)
	if (pending_select >= 0) { uint8_t sel = uint8_t(pending_select); pending_select = -1; do_select(sel, pending_data); }
	dbase -= memincrement;
	if (dbase < 0) dbase = dlength;
	pc = 0;   // MAME leaves PC alone when halting; it restarts at 0 either way
}

int32_t ES5510::read_reg(uint8_t reg) {
	if (reg < 0xc0) return gpr[reg];
	switch (reg) {
	case 234: return ser0r << 8;
	case 235: return ser0l << 8;
	case 236: return ser1r << 8;
	case 237: return ser1l << 8;
	case 238: return ser2r << 8;
	case 239: return ser2l << 8;
	case 240: return ser3r << 8;
	case 241: return ser3l << 8;
	case 242: return mac_overflow ? (machl < 0 ? 0x00000000 : 0x00ffffff) : int32_t((machl >> 0) & 0x00ffffff);
	case 243: return mac_overflow ? (machl < 0 ? 0x00800000 : 0x007fffff) : int32_t((machl >> 24) & 0x00ffffff);
	case 244: return dil << 8;
	case 245: return dlength;
	case 246: return abase;
	case 247: return bbase;
	case 248: return dbase;
	case 249: return sigreg;
	case 250: return ccr << 16;
	case 251: return cmr << 16;
	case 252: return 0x00ffffff;
	case 253: return 0x00800000;
	case 254: return 0x007fffff;
	case 255: return 0;
	default: return 0;
	}
}

static int8_t countLowOnes(int32_t x) {
	int8_t n = 0;
	while ((x & 1) == 1) { ++n; x >>= 1; }
	return n;
}

void ES5510::write_reg(uint8_t reg, int32_t value) {
	value &= 0x00ffffff;
	if (reg < 0xc0) { gpr[reg] = value; return; }
	switch (reg) {
	case 234: ser0r = (value >> 8) & 0xffff; break;
	case 235: ser0l = (value >> 8) & 0xffff; break;
	case 236: ser1r = (value >> 8) & 0xffff; break;
	case 237: ser1l = (value >> 8) & 0xffff; break;
	case 238: ser2r = (value >> 8) & 0xffff; break;
	case 239: ser2l = (value >> 8) & 0xffff; break;
	case 240: ser3r = (value >> 8) & 0xffff; break;
	case 241: ser3l = (value >> 8) & 0xffff; break;
	case 242: {
		int64_t masked = machl & (int64_t(0x00ffffffU) << 24);
		machl = sext64(masked | int64_t(value & 0x00ffffff), 48);
		break;
	}
	case 243: {
		int64_t masked = machl & int64_t(0x00ffffffU);
		machl = sext64(masked | (int64_t(value & 0x00ffffff) << 24), 48);
		mac_overflow = false;
		break;
	}
	case 244:
		memshift = countLowOnes(value);
		memsiz = 0x00ffffff >> (24 - memshift);
		memmask = 0x00ffffff & ~memsiz;
		memincrement = 1 << memshift;
		dbase &= memmask;
		break;
	case 245: dlength = value; break;
	case 246: abase = value; break;
	case 247: bbase = value; break;
	case 248: dbase = value; break;
	case 249: sigreg = value; mulshift = BIT(sigreg, 22) ? 1 : 2; break;
	case 250: ccr = (value >> 16) & FLAG_MASK; break;
	case 251: cmr = (value >> 16) & (FLAG_MASK | FLAG_NOT); break;
	default: break;
	}
}

int16_t ES5510::round_24_to_16(int32_t dol24) const {
	// Options::dol_round: MAME floors (its DOL_ROUND_TOWARDS_ZERO alternative is off by default)
	if (opt.dol_round == Options::DolRound::TowardZero) {
		bool const add = BIT(dol24, 23) && ((dol24 & 0xff) != 0);
		return int16_t((dol24 >> 8) + (add ? 1 : 0));
	}
	return int16_t(dol24 >> 8);
}

void ES5510::write_to_dol(int32_t value) {
	int16_t dol16 = round_24_to_16(value);
	if (dol_count >= 2) { dol[0] = dol[1]; dol[1] = dol16; }
	else dol[dol_count++] = dol16;
}

int32_t ES5510::alu_operation(uint8_t op, int32_t a, int32_t b, uint8_t &flags) {
	int32_t tmp;
	switch (op) {
	case 0x0: tmp = add(a, b, flags); if (isFlagSet(flags, FLAG_V)) ++alu_saturations; return saturate(tmp, flags, (a & 0x00800000) != 0);
	case 0x1: tmp = add(a, negate(b), flags); if (isFlagSet(flags, FLAG_V)) ++alu_saturations; return saturate(tmp, flags, (a & 0x00800000) != 0);
	case 0x2: return add(a, b, flags);
	case 0x3: return add(a, negate(b), flags);
	case 0x4: add(a, negate(b), flags); return a;
	case 0x5: a &= b; flags = setFlagTo(flags, FLAG_N, (a & 0x00800000) != 0); flags = setFlagTo(flags, FLAG_Z, a == 0); return a;
	case 0x6: a |= b; flags = setFlagTo(flags, FLAG_N, (a & 0x00800000) != 0); flags = setFlagTo(flags, FLAG_Z, a == 0); return a;
	case 0x7: a ^= b; flags = setFlagTo(flags, FLAG_N, (a & 0x00800000) != 0); flags = setFlagTo(flags, FLAG_Z, a == 0); return a;
	case 0x8: {
		flags = clearFlag(flags, FLAG_N);
		bool isNegative = (b & 0x00800000) != 0;
		flags = setFlagTo(flags, FLAG_C, isNegative);
		int32_t result = isNegative ? (0x00ffffff ^ b) : b;   // one's complement, as in MAME
		flags = setFlagTo(flags, FLAG_Z, (result & 0x00ffffff) == 0);
		return result;
	}
	case 0x9: return b;
	case 0xa: return asl(b, 2, flags);
	case 0xb: return asl(b, 8, flags);
	case 0xc:
		flags = clearFlag(flags, FLAG_N);
		flags = setFlagTo(flags, FLAG_C, (b & 0x00800000) != 0);
		return (b << 15) & 0x007fffff;
	case 0xd: return add(0x007fffff, negate(b), flags);
	case 0xe:
		flags = setFlagTo(flags, FLAG_N, (b & 0x00800000) != 0);
		flags = setFlagTo(flags, FLAG_C, (b & 1) != 0);
		return (b >> 1) | (b & 0x00800000);
	default: return 0;
	}
}

} // namespace ensoniq
