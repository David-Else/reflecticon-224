// What the 68340 sees of one ESP2: 32 byte-wide host registers (spec §12.3).
// EspStub is a stand-in with no DSP behind it: instruction and register transfers complete
// at once into plain arrays, so the OS's load and read-back paths can run before the real
// core (src/esp2) is attached.
#pragma once
#include <cstdint>
#include <cstring>

namespace dppro {

struct EspPort {
	virtual ~EspPort() {}
	virtual uint8_t host_read(unsigned a) = 0;
	virtual void host_write(unsigned a, uint8_t v) = 0;
};

struct EspStub : EspPort {
	uint8_t reg[32] = {};
	uint8_t imem[1024][12] = {};
	uint32_t rfile[1024] = {};
	unsigned inst_writes = 0, inst_reads = 0, gpr_writes = 0, gpr_reads = 0;
	unsigned addr_writes[1024] = {}, addr_reads[1024] = {};

	uint8_t host_read(unsigned a) override {
		a &= 31;
		if (a == 0x0f) return (uint8_t)(0x04 | (reg[0x0f] & 1)); // revision 2 in bits 6:1, never pending
		if (a == 0x17) return reg[0x17] & 1;
		if (a == 0x19) return reg[0x19] & 0x7f;
		return reg[a];
	}
	void host_write(unsigned a, uint8_t v) override {
		a &= 31;
		reg[a] = v;
		if (a == 0x0f && (v & 0x80)) {
			unsigned ad = ((reg[0x0c] & 3) << 8) | reg[0x0d];
			if (v & 1) { std::memcpy(reg, imem[ad], 12); inst_reads++; }
			else { std::memcpy(imem[ad], reg, 12); inst_writes++; }
		} else if (a == 0x17 && (v & 0x80)) {
			unsigned ad = ((reg[0x14] & 3) << 8) | reg[0x15];
			if (v & 1) {
				uint32_t x = rfile[ad];
				reg[0x11] = x >> 16; reg[0x12] = x >> 8; reg[0x13] = x;
				gpr_reads++;
				addr_reads[ad]++;
			} else {
				rfile[ad] = (uint32_t)reg[0x11] << 16 | reg[0x12] << 8 | reg[0x13];
				gpr_writes++;
				addr_writes[ad]++;
			}
		}
	}
};

} // namespace dppro
