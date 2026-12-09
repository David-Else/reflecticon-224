// esp2.cpp - Ensoniq ES5511 (ESP2) functional core.  See esp2.hpp for the API and the host
// interface choices.  exec_line() follows esp2sim.py ESP2.step() statement by statement; the
// numbered comments are the Python's unit order:
//   1. condition (cc-class ALU op loads CMR from A first)   2. MAC and AGEN operand fetch
//   3. ALU store of line n-1   4. ALU fetch/compute (result held for 3 of line n+1, CCR now)
//   5. MAC compute and store   6. AGEN: RD of line n-1 lands in DIL, new RD queued, WR, UPDATE
// then the PC (Jcc latency 1) and the BIOZ frame boundary (after the BIOZ's latent line).
#include "esp2.hpp"

#include <algorithm>
#include <array>
#include <cstring>

namespace esp2 {

namespace {

constexpr uint32_t M24 = 0xFFFFFF;
constexpr int64_t M52 = (int64_t(1) << 52) - 1;
constexpr int64_t MAX47 = (int64_t(1) << 47) - 1, MIN47 = -(int64_t(1) << 47);

// SPR addresses (esp2.py SPR table)
constexpr unsigned ZERO = 0x3FF, REF = 0x3F1, REFPT = 0x3FD, REFINST = 0x3FE;
constexpr unsigned MINUS1 = 0x1CB, ONE = 0x1CC, HALF = 0x1CD;
constexpr unsigned MACP_LS = 0x1D0, MACL = 0x1D1, MACP_HC = 0x1D2, MACH = 0x1D3, MACRL = 0x1D4;
constexpr unsigned PC_SPR = 0x1DD, CMR_SPR = 0x1DE, CCR_SPR = 0x1DF;
constexpr unsigned PCSTACK0 = 0x1DC;                    // PCSTACK0 (top) .. PCSTACK3 = $1D9 (bottom)
constexpr unsigned REPT_ST = 0x1D8, REPT_END = 0x1D7, REPT_CNT = 0x1D6;
constexpr unsigned HARD_CONF = 0x3F3, SER_CONF = 0x3F2;
constexpr unsigned HOST_ESP_FACE = 0x1C8, HOST_CNTL_SPR = 0x1CE, HOST_GPR_DATA = 0x1CF;
constexpr unsigned INDIRECT = 0x3F9, INDIRINC = 0x3F8, INDIRDEC = 0x3F0;
// pointer SPR per operand field, A B C D E F G (10-bit registers)
constexpr unsigned IND_PTR[7] = {0x3FC, 0x3FB, 0x3FA, 0x3C7, 0x3C6, 0x3C5, 0x3C4};
inline bool ind_ptr(unsigned a) { return a - 0x3C4u < 4u || a - 0x3FAu < 3u; }

// CCR flags
constexpr uint32_t Z_ = 1, LT_ = 2, V_ = 4, C_ = 8, N_ = 16, NA_ = 32, NB_ = 64;
constexpr uint32_t ARITH = Z_ | LT_ | V_ | C_ | N_ | NA_ | NB_;

constexpr uint8_t kRevision = 2;  // HOST_INST_CNTL bits 6:1 (spec 12.3: "Reads 2 in Revision 2")

inline int64_t s24(uint32_t v) { return int64_t(int32_t((v & M24) << 8) >> 8); }
inline int64_t wrap24(int64_t v) { return int64_t(int32_t(uint32_t(v) << 8) >> 8); }
inline int64_t wrap52(int64_t v) { v &= M52; return (v >> 51) ? v - (int64_t(1) << 52) : v; }
inline int64_t ash(int64_t v, int n) { return n >= 0 ? int64_t(uint64_t(v) << n) : (v >> -n); }
inline int64_t sat24(int64_t v) { return v > 0x7FFFFF ? 0x7FFFFF : (v < -0x800000 ? -0x800000 : v); }

inline uint32_t field(uint32_t hi, uint64_t lo, int msb, int lsb) {
	const int width = msb - lsb + 1;
	uint64_t v;
	if (lsb >= 64) v = uint64_t(hi) >> (lsb - 64);
	else if (msb < 64) v = lo >> lsb;
	else v = (lo >> lsb) | (uint64_t(hi) << (64 - lsb));
	return uint32_t(v & ((uint64_t(1) << width) - 1));
}

// esp2sim.py ESP2.alu().  res is the signed result; mask = 0 means "no flags" (fl is None).
struct AluOut { int64_t res; uint32_t mask, val; };

inline AluOut arith(int64_t raw, bool carry, bool saturate, uint32_t na, uint32_t nb) {
	const int64_t w = wrap24(raw);
	const bool v = raw != w;
	const bool np = w < 0;
	const int64_t res = (saturate && v) ? sat24(raw) : w;
	const uint32_t fl = na | nb | (res < 0 ? N_ : 0) | (carry ? C_ : 0) | (v ? V_ : 0) |
		((np != v) ? LT_ : 0) | (res == 0 ? Z_ : 0);
	return {res, ARITH, fl};
}

inline AluOut alu(unsigned op, uint32_t Ar, uint32_t Br, uint32_t ccr, uint32_t &unimpl) {
	const int64_t a = s24(Ar), b = s24(Br);
	const uint32_t na = a < 0 ? NA_ : 0, nb = b < 0 ? NB_ : 0;
	const int64_t c_in = (ccr & C_) ? 1 : 0;
	switch (op) {
	case 0x00: case 0x01: case 0x02: {                 // ADD ADDV ADDC
		const int64_t ci = op == 2 ? c_in : 0;
		const int64_t raw = a + b + ci;
		const bool carry = ((int64_t(Ar) + int64_t(Br) + ci) >> 24) & 1;
		return arith(raw, carry, op != 1, na, nb);
	}
	case 0x03: case 0x04: case 0x05: case 0x1A: {      // SUB SUBV SUBB SUBREV (C = borrow)
		int64_t raw; bool borrow;
		if (op == 0x1A) { raw = a - b; borrow = Ar < Br; }
		else {
			const int64_t ci = op == 5 ? c_in : 0;
			raw = b - a - ci;
			borrow = int64_t(Br) < int64_t(Ar) + ci;
		}
		return arith(raw, borrow, op != 4, na, nb);
	}
	case 0x08: case 0x09: case 0x0A: {                 // AND OR XOR
		const uint32_t u = op == 8 ? (Ar & Br) : op == 9 ? (Ar | Br) : (Ar ^ Br);
		const int64_t r = s24(u);
		return {r, Z_ | N_ | NA_ | NB_, na | nb | (r < 0 ? N_ : 0) | (r == 0 ? Z_ : 0)};
	}
	case 0x06: case 0x07: {                            // MAX MIN
		const int64_t r = op == 6 ? (a > b ? a : b) : (a < b ? a : b);
		AluOut o = arith(b - a, Br < Ar, true, na, nb);
		o.val = (o.val & ~(Z_ | N_)) | (r < 0 ? N_ : 0) | (a == b ? Z_ : 0);
		o.res = r;
		return o;
	}
	case 0x0D: {                                       // AVG
		const int64_t r = (a + b) >> 1;
		return {r, Z_ | N_ | V_ | NA_ | NB_, na | nb | (r < 0 ? N_ : 0) | (r == 0 ? Z_ : 0)};
	}
	case 0x0C: {                                       // RECT (C unchanged)
		if (b < 0) {
			AluOut o = arith(a - b, Ar < Br, true, na, nb);
			return {o.res, ARITH & ~C_, o.val & ~C_};
		}
		return {b, ARITH & ~C_, na | nb | (b == 0 ? Z_ : 0)};
	}
	case 0x0F: case 0x10: {                            // AS LS
		const int n = int(a > 8 ? 8 : (a < -8 ? -8 : a));
		if (op == 0x0F) {
			const int64_t raw = ash(b, n);
			const bool cbit = n > 0 ? ((b >> (24 - n)) & 1) : n < 0 ? ((b >> (-n - 1)) & 1) : (b < 0);
			const int64_t w = wrap24(raw);
			const bool v = raw != w;
			const int64_t r = v ? sat24(raw) : w;
			return {r, Z_ | N_ | C_ | V_ | NA_ | NB_,
			        na | nb | (r < 0 ? N_ : 0) | (cbit ? C_ : 0) | (v ? V_ : 0) | (r == 0 ? Z_ : 0)};
		}
		const uint32_t u = Br;
		bool cbit; uint32_t ru;
		if (n >= 0) { cbit = n > 0 ? ((u >> (24 - n)) & 1) : 0; ru = (u << n) & M24; }
		else { cbit = (u >> (-n - 1)) & 1; ru = u >> -n; }
		const int64_t r = s24(ru);
		return {r, Z_ | N_ | C_ | NA_ | NB_, na | nb | (r < 0 ? N_ : 0) | (cbit ? C_ : 0) | (r == 0 ? Z_ : 0)};
	}
	case 0x0B: case 0x18: case 0x19: case 0x1B:        // MOV HOST BIOZ MOVcc
	case 0x1E: case 0x1F:                              // RScc REPT (their MOV B > C)
		return {b, 0, 0};
	default:                                           // 0E, 11-17: unknown, MOV B like the Python
		unimpl |= Chip::UNIMPL_ALU_OP;
		return {b, 0, 0};
	}
}

uint32_t crc32_update(uint32_t crc, const void *data, size_t n) {   // zlib.crc32
	static const std::array<uint32_t, 256> table = [] {
		std::array<uint32_t, 256> t{};
		for (uint32_t i = 0; i < 256; ++i) {
			uint32_t c = i;
			for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
			t[i] = c;
		}
		return t;
	}();
	const uint8_t *p = static_cast<const uint8_t *>(data);
	crc = ~crc;
	while (n--) crc = table[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
	return ~crc;
}

}  // namespace

// ---- construction ---------------------------------------------------------------------------------

Chip::Chip(uint32_t mem_lo, uint32_t mem_words, Trunc trunc)
	: trunc_(trunc), mem_lo_(mem_lo & M24), mem_(mem_words ? mem_words : 1) {
	const uint32_t n = uint32_t(mem_.size());
	mem_mask_ = (n & (n - 1)) == 0 ? n - 1 : 0;
	reset();
}

void Chip::reset() {
	std::memset(reg_, 0, sizeof reg_);
	mac_ = macp_ = 0;
	ccr_ = cmr_ = 0;
	pc_ = 0;
	alu_pend_ = rd_pend_ = jmp_pend_ = rept_loop_ = false;
	alu_dest_ = alu_val_ = rd_dil_ = rd_addr_ = jmp_target_ = 0;
	bioz_ = 0;
	std::fill(mem_.begin(), mem_.end(), 0u);
	std::memset(raw_, 0, sizeof raw_);
	const Insn z = predecode(raw_[0]);
	for (auto &i : prog_) i = z;
	lines_ = 0;
	unimpl_ = 0;
	std::memset(unimpl_rd_, 0, sizeof unimpl_rd_);
	std::memset(unimpl_wr_, 0, sizeof unimpl_wr_);
	std::memset(inst_data_, 0, sizeof inst_data_);
	inst_addr_ = 0; inst_rw_ = 0;
	gpr_data_ = 0; gpr_addr_ = 0; gpr_rw_ = 0; gpr_pend_ = false;
	cntl_ = HC_HOST_HALT;   // spec 10.1: HOST_CNTL = $04, IOZ status / BIOZ / IOZ_EN clear
	face_ = 0;
}

Insn Chip::predecode(const uint8_t b[12]) {
	uint32_t hi = 0;
	uint64_t lo = 0;
	for (int i = 0; i < 4; ++i) hi = (hi << 8) | b[i];
	for (int i = 4; i < 12; ++i) lo = (lo << 8) | b[i];
	Insn x;
	x.A = uint16_t(field(hi, lo, 95, 86));
	x.B = uint16_t(field(hi, lo, 85, 76));
	x.C = uint16_t(field(hi, lo, 75, 66));
	x.aop = uint8_t(field(hi, lo, 65, 61));
	x.askip = field(hi, lo, 60, 60) != 0;
	x.D = uint16_t(field(hi, lo, 59, 50));
	x.E = uint16_t(field(hi, lo, 49, 40));
	x.F = uint16_t(field(hi, lo, 39, 30));
	x.mop = uint8_t(field(hi, lo, 29, 25));
	x.sh = int8_t(int(field(hi, lo, 24, 21)) - 7);
	x.mskip = field(hi, lo, 20, 20) != 0;
	x.G = uint16_t(field(hi, lo, 19, 11) | 0x200);
	x.gop = uint8_t(field(hi, lo, 10, 8));
	x.rgn = uint8_t(field(hi, lo, 7, 5));
	x.lat = uint8_t(field(hi, lo, 4, 1));
	x.gskip = field(hi, lo, 0, 0) != 0;
	x.kA = read_kind(x.A, x.cA);
	x.kB = read_kind(x.B, x.cB);
	x.kD = read_kind(x.D, x.cD);
	x.kE = read_kind(x.E, x.cE);
	x.kG = read_kind(x.G, x.cG);
	x.kC = write_kind(x.C);
	x.kF = write_kind(x.F);
	// Indirection, except the A operand of MOVcc/Jcc/JScc/RScc and the B operand of REPT (Table 7).
	x.ind = 0;
	const uint16_t fv[7] = {x.A, x.B, x.C, x.D, x.E, x.F, x.G};
	for (int k = 0; k < 7; ++k) {
		const unsigned v = fv[k];
		const unsigned m = v == INDIRECT ? 1 : v == INDIRINC ? 2 : v == INDIRDEC ? 3 : 0;
		if (!m || (k == 0 && x.aop - 0x1Bu < 4u) || (k == 1 && x.aop == 0x1F)) continue;
		x.ind = uint16_t(x.ind | (m << (2 * k)));
	}
	return x;
}

// Called at the start of a line with indirect operands, on a copy of the line: each marked
// field becomes the pointer's value, with its access kind recomputed.
void Chip::resolve_indirect(Insn &x) const {
	for (int k = 0; k < 7; ++k) {
		if (!((x.ind >> (2 * k)) & 3)) continue;
		const uint16_t a = uint16_t(reg_[IND_PTR[k]] & 0x3FF);
		switch (k) {
		case 0: x.A = a; x.kA = read_kind(a, x.cA); break;
		case 1: x.B = a; x.kB = read_kind(a, x.cB); break;
		case 2: x.C = a; x.kC = write_kind(a); break;
		case 3: x.D = a; x.kD = read_kind(a, x.cD); break;
		case 4: x.E = a; x.kE = read_kind(a, x.cE); break;
		case 5: x.F = a; x.kF = write_kind(a); break;
		default: x.G = a; x.kG = read_kind(a, x.cG); break;
		}
	}
}

// End of the line: INDIRINC / INDIRDEC step their pointer, unless that unit was skipped.
void Chip::post_modify(uint16_t ind, bool alu_go, bool mac_go, bool agen_go) {
	for (int k = 0; k < 7; ++k) {
		const unsigned m = (ind >> (2 * k)) & 3;
		if (m < 2 || !(k < 3 ? alu_go : k < 6 ? mac_go : agen_go)) continue;
		const unsigned p = IND_PTR[k];
		reg_[p] = (reg_[p] + (m == 2 ? 1u : 0x3FFu)) & 0x3FF;
	}
}

// Read kinds: 0 = rd() returns reg_[a] (esp2sim.py rd(): plain ranges, DIL/DOL, SER and region
// registers, MACRL, SER_CONF, HARD_CONF), 1 = constant, 2 = everything else (rd_special()).
uint8_t Chip::read_kind(unsigned a, uint32_t &c) {
	c = 0;
	if (a < 0x1C8 || a - 0x200u < 0x1C4u || a - 0x1E0u < 0x20u || a - 0x3C8u < 0x28u || a == MACRL ||
	    a == SER_CONF || a == HARD_CONF)
		return 0;
	switch (a) {
	case ZERO: case REF: c = 0; return 1;
	case ONE: c = 1; return 1;
	case HALF: c = 0x400000; return 1;
	case MINUS1: c = 0x800000; return 1;
	default: return 2;
	}
}

uint8_t Chip::write_kind(unsigned a) {
	if (plain_reg(a)) return 0;
	if (a == ZERO || a == REF || a == REFINST || a == REFPT) return 1;
	return 2;
}

void Chip::write_insn(unsigned addr, const uint8_t bytes[12]) {
	addr &= kLines - 1;
	std::memcpy(raw_[addr], bytes, 12);
	prog_[addr] = predecode(bytes);
}

void Chip::read_insn(unsigned addr, uint8_t bytes[12]) const {
	std::memcpy(bytes, raw_[addr & (kLines - 1)], 12);
}

// ---- register file (esp2sim.py rd / wr) ---------------------------------------------------------------

uint32_t Chip::rd(unsigned a) const {
	if (a < 0x1C8 || a - 0x200u < 0x1C4u) return reg_[a];
	return rd_special(a);
}

uint32_t Chip::rd_special(unsigned a) const {
	switch (a) {
	case ZERO: case REF: return 0;
	case ONE: return 1;
	case HALF: return 0x400000;
	case MINUS1: return 0x800000;
	case MACH: return uint32_t((mac_ >> 24) & M24);
	case MACL: return uint32_t(mac_ & M24);
	case CCR_SPR: return ccr_view();
	case CMR_SPR: return cmr_;
	case PC_SPR: return pc_;
	// Host-shared SPRs (spec 11.1/12.3.2).  The Python keeps them as plain registers; no ROM 1.10
	// program addresses them, so sharing them with the host interface changes no ROM program.
	case HOST_ESP_FACE: return face_;
	case HOST_CNTL_SPR: return cntl_read();
	case HOST_GPR_DATA: return gpr_data_;
	default:
		// Python: plain storage, flagged as unimplemented outside the modelled set.
		if (!(a - 0x1E0u < 0x20u || a - 0x3C8u < 0x28u || a == MACRL || a == SER_CONF || a == HARD_CONF ||
		      ind_ptr(a) || a - REPT_CNT < 7u)) {   // REPT_CNT .. PCSTACK0: plain registers
			unimpl_ |= UNIMPL_SPR_READ;
			unimpl_rd_[a >> 6] |= uint64_t(1) << (a & 63);
		}
		return reg_[a];
	}
}

bool Chip::plain_reg(unsigned a) {
	return a < 0x1C8 || a - 0x200u < 0x1C4u || a - 0x1E0u < 0x20u || a - 0x3C8u < 0x28u;
}

void Chip::wr(unsigned a, uint32_t v) {
	v &= M24;
	if (plain_reg(a)) { reg_[a] = v; return; }
	wr_special(a, v);
}

void Chip::wr_special(unsigned a, uint32_t v) {
	switch (a) {
	case ZERO: case REF: case REFINST: case REFPT: return;
	case MACP_HC: macp_ = s24(v) * 0x1000000; return;                        // low half cleared
	case MACH: macp_ = (s24(v) * 0x1000000) | (macp_ & int64_t(M24)); return;  // write alias MACP_H
	case MACL: macp_ = (macp_ & ~int64_t(M24)) | int64_t(v); return;           // write alias MACP_L
	case MACP_LS: macp_ = s24(v); return;
	case CMR_SPR: cmr_ = v & 0x3FF; return;
	case CCR_SPR: ccr_ = (ccr_ & 0x180) | (v & 0x7F); return;                  // IFLG, IOZ read-only
	case PC_SPR: unimpl_ |= UNIMPL_PC_WRITE; return;                           // ignored, as the Python
	case 0x3C4: case 0x3C5: case 0x3C6: case 0x3C7: case 0x3FA: case 0x3FB: case 0x3FC:
		reg_[a] = v & 0x3FF; return;                                           // INDIRA-G pointers
	case 0x1D7: case 0x1D8: case 0x1D9: case 0x1DA: case 0x1DB: case 0x1DC:
		reg_[a] = v & 0x3FF; return;                                           // REPT_END, REPT_ST, PCSTACK3-0
	case REPT_CNT: reg_[a] = v; return;                                        // 24 bits
	case HOST_ESP_FACE: face_ = v; return;
	case HOST_GPR_DATA: gpr_data_ = v; return;
	case HOST_CNTL_SPR:   // only ESP_HALT and IOZ status are writable from the ESP side (SPR map)
		cntl_ = uint8_t((cntl_ & ~(HC_ESP_HALT | HC_IOZ)) | (v & (HC_ESP_HALT | HC_IOZ)));
		cntl_normalize();
		return;
	default:
		reg_[a] = v;
		if (a != HARD_CONF && a != SER_CONF) {
			unimpl_ |= UNIMPL_SPR_WRITE;
			unimpl_wr_[a >> 6] |= uint64_t(1) << (a & 63);
		}
		return;
	}
}

uint32_t Chip::peek_reg(unsigned a) const {
	a &= 0x3FF;
	switch (a) {
	case HOST_ESP_FACE: return face_;
	case HOST_CNTL_SPR: return cntl_read();
	case HOST_GPR_DATA: return gpr_data_;
	default: return reg_[a];
	}
}

void Chip::poke_reg(unsigned a, uint32_t v) {
	a &= 0x3FF;
	v &= M24;
	switch (a) {
	case HOST_ESP_FACE: face_ = v; break;
	case HOST_CNTL_SPR: cntl_ = uint8_t(v & 0x7F); cntl_normalize(); break;
	case HOST_GPR_DATA: gpr_data_ = v; break;
	default: reg_[a] = v; break;
	}
}

uint32_t Chip::midx(uint32_t addr) const {
	if (mem_mask_ || mem_.size() == 1) return (addr - mem_lo_) & mem_mask_;
	const int64_t n = int64_t(mem_.size());
	int64_t d = (int64_t(addr) - int64_t(mem_lo_)) % n;
	return uint32_t(d < 0 ? d + n : d);
}

unsigned Chip::trunc_width() const {
	switch (trunc_) {
	case Trunc::T16: return 16;
	case Trunc::T24: return 24;
	case Trunc::FromHardConf: {   // spec 7.x: MAG_TRUNC bit 11, TRUNC_WIDTH bit 12 (1 = 24 bits)
		const uint32_t hc = reg_[HARD_CONF];
		return (hc & 0x800) ? ((hc & 0x1000) ? 24 : 16) : 0;
	}
	default: return 0;
	}
}

// ---- execution ---------------------------------------------------------------------------------------

bool Chip::exec_line() {
	const Insn *P = &prog_[pc_];
	Insn indirect_line;
	if (P->ind) {                                // indirect operands (spec 4): resolve on a copy
		indirect_line = *P;
		resolve_indirect(indirect_line);
		P = &indirect_line;
	}
	const Insn &I = *P;
	const unsigned aop = I.aop;
	++lines_;

	// 1. condition for this line (CCR from ALU n-1); cc-class ops load CMR from A first
	if (aop - 0x1Bu < 4u) cmr_ = I.A & 0x3FF;
	const bool ok = ((ccr_view() & cmr_ & 0x1FF) != 0) == ((cmr_ & 0x200) != 0);
	const bool mac_go = !I.mskip || ok, alu_go = !I.askip || ok, agen_go = !I.gskip || ok;

	// 2. MAC and AGEN fetch (before the ALU store of line n-1)
	int64_t Dv = 0, Ev = 0, seed_p = 0, seed_m = 0;
	if (mac_go) {
		Dv = s24(rdk(I.D, I.kD, I.cD));
		Ev = s24(rdk(I.E, I.kE, I.cE));
		seed_p = macp_;
		seed_m = mac_;
	}
	const bool agen_on = agen_go && I.gop != 6;
	uint32_t addr = 0;
	if (agen_on) {
		const int64_t aor = rdk(I.G, I.kG, I.cG);
		const unsigned rb = 0x3DF - 3 * I.rgn;
		int64_t ad = aor + int64_t(reg_[rb]) + ((I.gop == 4 || I.gop == 5) ? 1 : 0);
		if (ad > int64_t(reg_[rb - 2])) ad -= int64_t(reg_[rb - 1]) + 1;
		addr = uint32_t(ad) & M24;
	}

	// 3. ALU store of line n-1
	if (alu_pend_) {
		alu_pend_ = false;
		wrk(alu_dest_, alu_dest_kind_, alu_val_);
	}

	// 4. ALU.  JMP-class ops (latent) leave their target in `jump`; the PC update below queues it.
	bool jump = false;
	unsigned jump_to = 0;
	if (alu_go) {
		if (aop == 0x1C) {                       // Jcc: latent; taken if the condition holds
			if (ok) { jump = true; jump_to = I.B; }
		} else if (aop == 0x1D) {                // JScc: push the second queued line, jump to B
			if (ok) {
				jump = true; jump_to = I.B;
				const unsigned q = jmp_pend_ ? jmp_target_ : ((pc_ + 1) & (kLines - 1));
				std::memmove(&reg_[PCSTACK0 - 3], &reg_[PCSTACK0 - 2], 3 * sizeof reg_[0]);
				reg_[PCSTACK0] = (q + 1) & 0x3FF;
			}
		} else if (aop == 0x18 && gpr_pend_) {   // HOST with a host request pending
			host_alu_access();
		} else {
			if (aop == 0x1E && ok) {             // RScc: pop (PCSTACK3 keeps its value), then B > C
				jump = true; jump_to = reg_[PCSTACK0];
				std::memmove(&reg_[PCSTACK0 - 2], &reg_[PCSTACK0 - 3], 3 * sizeof reg_[0]);
			} else if (aop == 0x1F) {            // REPT: loop registers, then B > C on the normal path
				reg_[REPT_END] = I.A & 0x3FF;
				reg_[REPT_ST] = jmp_pend_ ? jmp_target_ : ((pc_ + 1) & (kLines - 1));
				reg_[REPT_CNT] = I.B;
			}
			const uint32_t Ar = aop < 0x1B ? rdk(I.A, I.kA, I.cA) : 0, Br = rdk(I.B, I.kB, I.cB);
			const AluOut o = alu(aop, Ar, Br, ccr_, unimpl_);
			if (aop == 0x19) {                   // BIOZ: suspend after the next line
				// Spec pseudo-code: an IOZ status already set is consumed and there is no
				// suspension.  run_frame() never leaves it set here, so this is the Python's path.
				if (cntl_ & HC_IOZ) cntl_ &= uint8_t(~HC_IOZ);
				else bioz_ = 1;
			}
			if (!I.askip && o.mask) ccr_ = (ccr_ & ~o.mask) | (o.val & o.mask);
			if (I.C == CMR_SPR || I.C == CCR_SPR) wr(I.C, uint32_t(o.res));   // reduced latency
			else if (I.C != ZERO) { alu_pend_ = true; alu_dest_ = I.C; alu_dest_kind_ = I.kC; alu_val_ = uint32_t(o.res) & M24; }
		}
	}

	// 5. MAC
	if (mac_go) {
		const unsigned mop = I.mop;
		const int64_t prod = Dv * Ev * 2;
		const unsigned seed = (mop >> 2) & 3;
		const bool seedshift = (mop >> 4) & 1;
		int64_t sd = seed == 1 ? seed_p : seed == 2 ? seed_m : 0;
		if (seed == 3) unimpl_ |= UNIMPL_MAC_SEED3;
		if (seedshift) sd = wrap52(ash(sd, I.sh));
		const int64_t acc = wrap52((mop & 1) ? sd - prod : sd + prod);
		if (!((mop >> 1) & 1)) mac_ = acc;
		int64_t out = seedshift ? acc : ash(acc, I.sh);
		if (out > MAX47 || out < MIN47) out = acc >= 0 ? MAX47 : MIN47;
		reg_[MACRL] = uint32_t(out) & M24;
		wrk(I.F, I.kF, uint32_t(out >> 24) & M24);
	}

	// 6. AGEN
	if (rd_pend_) {                              // RD issued last line lands now
		rd_pend_ = false;
		reg_[rd_dil_] = mem_[midx(rd_addr_)];
	}
	if (agen_on) {
		switch (I.gop) {
		case 0: case 2: case 4:
			rd_pend_ = true; rd_dil_ = 0x1FF - I.lat; rd_addr_ = addr;
			break;
		case 1: case 3: case 5: {
			uint32_t v = reg_[0x1EF - I.lat];
			const unsigned t = trunc_width();
			if (t && (v & 0x800000)) v = t == 24 ? ((v + 1) & M24) : ((v + 0x100) & 0xFFFF00);
			else if (t == 16) v &= 0xFFFF00;
			mem_[midx(addr)] = v;
			break;
		}
		default: break;
		}
		if (I.gop == 2 || I.gop == 3 || I.gop == 7) reg_[0x3DF - 3 * I.rgn] = addr;
	}

	if (I.ind) post_modify(I.ind, alu_go, mac_go, agen_go);

	// PC: the queued line becomes current, then the line queued behind it is chosen (a JMP-class
	// target, else a REPT loop-back when the new current line ends the block, else the next line).
	// The Python wraps at the program length, this at 1024 lines; the same for every program that
	// jumps back before its end (the standalone harness and the shells end in JMP $000).
	pc_ = jmp_pend_ ? jmp_target_ : ((pc_ + 1) & (kLines - 1));
	jmp_pend_ = rept_loop_ = false;
	if (jump) {
		jmp_pend_ = true; jmp_target_ = jump_to;
	} else if (reg_[REPT_CNT] && pc_ == reg_[REPT_END]) {
		--reg_[REPT_CNT];
		jmp_pend_ = rept_loop_ = true; jmp_target_ = reg_[REPT_ST];
	}

	if (cntl_ & HC_SINGLE_STEP) cntl_ |= HC_HOST_HALT;

	// BIOZ frame boundary: suspend at the end of the line after the BIOZ.
	bool suspend = false;
	if (bioz_ == 1) {
		bioz_ = 2;
	} else if (bioz_ == 2) {
		bioz_ = 0;
		if (cntl_ & HC_IOZ) cntl_ &= uint8_t(~HC_IOZ);   // IOZ arrived during the latent line: no suspension
		else { cntl_ |= HC_BIOZ; suspend = true; }
	}
	if (gpr_pend_ && (suspend || halted())) gpr_transfer_idle();
	return suspend;
}

bool Chip::step() {
	if (halted() || suspended()) return false;
	return exec_line();
}

void Chip::ioz_edge() {
	if (cntl_ & HC_IOZ_EN) {
		cntl_ |= HC_IOZ;
		cntl_normalize();
	}
}

int Chip::run_frame(int limit) {
	if (suspended()) ioz_edge();
	for (int n = 0; n < limit; ++n) {
		if (halted() || suspended()) return n;
		if (exec_line()) return n + 1;
	}
	return -1;
}

// ---- host interface ------------------------------------------------------------------------------------

void Chip::host_alu_access() {
	// The HOST instruction's MOV is replaced by the transfer (spec "HOST" description); no flags,
	// as the Python's HOST.  Write: MOV HOST_GPR_DATA > reg along the normal ALU path.
	// Read: MOV reg > HOST_GPR_DATA; the register is sampled at this ALU fetch.
	if (gpr_rw_) {
		gpr_data_ = rd(gpr_addr_);
	} else if (gpr_addr_ == CMR_SPR || gpr_addr_ == CCR_SPR) {
		wr(gpr_addr_, gpr_data_);
	} else if (gpr_addr_ != ZERO) {
		alu_pend_ = true; alu_dest_ = gpr_addr_; alu_dest_kind_ = write_kind(gpr_addr_); alu_val_ = gpr_data_ & M24;
	}
	gpr_pend_ = false;
}

void Chip::gpr_transfer_idle() {
	// Halted or suspended: the pipeline is frozen, but the host sees it drained.
	const unsigned a = gpr_addr_;
	if (gpr_rw_) {
		gpr_data_ = (alu_pend_ && alu_dest_ == a && plain_reg(a)) ? alu_val_ : rd(a);
	} else {
		if (alu_pend_ && alu_dest_ == a) alu_pend_ = false;
		if (a == PC_SPR) {              // spec 9.2: vectoring while halted/suspended, HALT_JUMP clears
			pc_ = gpr_data_ & (kLines - 1);
			jmp_pend_ = rept_loop_ = false;
		} else {
			wr(a, gpr_data_);
		}
	}
	gpr_pend_ = false;
}

uint8_t Chip::host_read(unsigned a) {
	a &= 31;
	if (a < 12) return inst_data_[a];
	switch (a) {
	case 0x0C: return uint8_t(inst_addr_ >> 8);
	case 0x0D: return uint8_t(inst_addr_);
	case 0x0F: return uint8_t((kRevision << 1) | inst_rw_);   // PEND never pending
	case 0x11: return uint8_t(gpr_data_ >> 16);
	case 0x12: return uint8_t(gpr_data_ >> 8);
	case 0x13: return uint8_t(gpr_data_);
	case 0x14: return uint8_t(gpr_addr_ >> 8);
	case 0x15: return uint8_t(gpr_addr_);
	case 0x17: return uint8_t((gpr_pend_ ? 0x80 : 0) | gpr_rw_);
	case 0x19: return cntl_read();
	case 0x1B: return uint8_t(face_ >> 16);
	case 0x1C: return uint8_t(face_ >> 8);
	case 0x1D: return uint8_t(face_);
	default: return 0;   // reserved: "unspecified data" (spec 12.3)
	}
}

void Chip::host_write(unsigned a, uint8_t v) {
	a &= 31;
	if (a < 12) { inst_data_[a] = v; return; }
	switch (a) {
	case 0x0C: inst_addr_ = (inst_addr_ & 0xFF) | (unsigned(v & 3) << 8); break;
	case 0x0D: inst_addr_ = (inst_addr_ & 0x300) | v; break;
	case 0x0F:
		inst_rw_ = v & 1;
		if (v & 0x80) {
			if (inst_rw_) std::memcpy(inst_data_, raw_[inst_addr_], 12);
			else write_insn(inst_addr_, inst_data_);
		}
		break;
	case 0x11: gpr_data_ = (gpr_data_ & 0x00FFFF) | (uint32_t(v) << 16); break;
	case 0x12: gpr_data_ = (gpr_data_ & 0xFF00FF) | (uint32_t(v) << 8); break;
	case 0x13: gpr_data_ = (gpr_data_ & 0xFFFF00) | v; break;
	case 0x14: gpr_addr_ = (gpr_addr_ & 0xFF) | (unsigned(v & 3) << 8); break;
	case 0x15: gpr_addr_ = (gpr_addr_ & 0x300) | v; break;
	case 0x17:
		gpr_rw_ = v & 1;
		gpr_pend_ = (v & 0x80) != 0;
		if (gpr_pend_ && (halted() || suspended())) gpr_transfer_idle();
		break;
	case 0x19:
		cntl_ = uint8_t(v & 0x7F);
		cntl_normalize();
		if (gpr_pend_ && (halted() || suspended())) gpr_transfer_idle();
		break;
	case 0x1B: face_ = (face_ & 0x00FFFF) | (uint32_t(v) << 16); break;
	case 0x1C: face_ = (face_ & 0xFF00FF) | (uint32_t(v) << 8); break;
	case 0x1D: face_ = (face_ & 0xFFFF00) | v; break;
	default: break;      // reserved
	}
}

// ---- state digest -----------------------------------------------------------------------------------

uint32_t Chip::state_crc() const {
	uint32_t head[0x400 + 18];
	std::memcpy(head, reg_, sizeof reg_);
	uint32_t *p = head + 0x400;
	*p++ = uint32_t(uint64_t(mac_)); *p++ = uint32_t(uint64_t(mac_) >> 32);
	*p++ = uint32_t(uint64_t(macp_)); *p++ = uint32_t(uint64_t(macp_) >> 32);
	*p++ = ccr_; *p++ = cmr_; *p++ = pc_;
	*p++ = alu_pend_; *p++ = alu_pend_ ? alu_dest_ : 0; *p++ = alu_pend_ ? alu_val_ : 0;
	*p++ = rd_pend_; *p++ = rd_pend_ ? rd_dil_ : 0; *p++ = rd_pend_ ? rd_addr_ : 0;
	*p++ = jmp_pend_; *p++ = jmp_pend_ ? jmp_target_ : 0; *p++ = rept_loop_;
	*p++ = bioz_;
	const size_t nhead = size_t(p - head);
	// Little-endian byte stream (the Python packs '<I'); this host is little-endian, checked here.
	const uint32_t probe = 1;
	if (*reinterpret_cast<const uint8_t *>(&probe) != 1) {
		uint32_t crc = 0;
		auto put = [&crc](uint32_t w) { uint8_t b[4] = {uint8_t(w), uint8_t(w >> 8), uint8_t(w >> 16), uint8_t(w >> 24)}; crc = crc32_update(crc, b, 4); };
		for (size_t i = 0; i < nhead; ++i) put(head[i]);
		for (uint32_t w : mem_) put(w);
		return crc;
	}
	uint32_t crc = crc32_update(0, head, nhead * 4);
	return crc32_update(crc, mem_.data(), mem_.size() * 4);
}

}  // namespace esp2
