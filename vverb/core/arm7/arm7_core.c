/* The single translation unit that owns the vendored SkyEmu core (MIT, unmodified; see
 * vendor/skyemu/README.md). Only the ARMv4T (ARM7TDMI) path is used. */
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include "sb_types.h"
#include "arm7.h"
#include "arm7_core.h"

struct vv_arm7 {
	arm7_t cpu;
	vv_arm7_bus bus;
};

static uint32_t r32(void *ud, uint32_t a) { vv_arm7_bus *b = ud; return b->read32(b->ud, a & ~3u); }
static uint32_t r16(void *ud, uint32_t a) { vv_arm7_bus *b = ud; return b->read16(b->ud, a & ~1u); }
static uint32_t r32s(void *ud, uint32_t a, bool seq) { (void)seq; return r32(ud, a); }
static uint32_t r16s(void *ud, uint32_t a, bool seq) { (void)seq; return r16(ud, a); }
static uint8_t r8(void *ud, uint32_t a) { vv_arm7_bus *b = ud; return b->read8(b->ud, a); }
static void w32(void *ud, uint32_t a, uint32_t v) { vv_arm7_bus *b = ud; b->write32(b->ud, a & ~3u, v); }
static void w16(void *ud, uint32_t a, uint16_t v) { vv_arm7_bus *b = ud; b->write16(b->ud, a & ~1u, v); }
static void w8(void *ud, uint32_t a, uint8_t v) { vv_arm7_bus *b = ud; b->write8(b->ud, a, v); }
static uint32_t cpr(void *ud, int cp, int op, int cn, int cm, int cpop) {
	vv_arm7_bus *b = ud; return b->cp_read ? b->cp_read(b->ud, cp, op, cn, cm, cpop) : 0;
}
static void cpw(void *ud, int cp, int op, int cn, int cm, int cpop, uint32_t v) {
	vv_arm7_bus *b = ud; if (b->cp_write) b->cp_write(b->ud, cp, op, cn, cm, cpop, v);
}

vv_arm7 *vv_arm7_new(const vv_arm7_bus *bus) {
	vv_arm7 *c = calloc(1, sizeof *c);
	c->bus = *bus;
	c->cpu = arm7_init(&c->bus);
	c->cpu.read32 = r32; c->cpu.read16 = r16; c->cpu.read32_seq = r32s; c->cpu.read16_seq = r16s;
	c->cpu.read8 = r8; c->cpu.write32 = w32; c->cpu.write16 = w16; c->cpu.write8 = w8;
	c->cpu.coprocessor_read = cpr; c->cpu.coprocessor_write = cpw;
	c->cpu.irq_table_address = 0;           /* vectors at 0x0 (ARM7TDMI has no high vectors) */
	c->cpu.registers[CPSR] = 0xd3;          /* reset state: SVC, I and F masked, ARM */
	return c;
}
void vv_arm7_free(vv_arm7 *c) { free(c); }

void vv_arm7_jump(vv_arm7 *c, uint32_t pc) {
	arm7_set_thumb_bit(&c->cpu, pc & 1);
	c->cpu.registers[PC] = pc & ~1u;
	c->cpu.prefetch_pc = -1;
	c->cpu.phase = 0;
	c->cpu.phased_op_id = ARM_PHASED_FILL_PIPE;
}
void vv_arm7_set_cpsr(vv_arm7 *c, uint32_t v) { c->cpu.registers[CPSR] = v; }
uint32_t vv_arm7_cpsr(vv_arm7 *c) { return c->cpu.registers[CPSR]; }
uint32_t vv_arm7_reg(vv_arm7 *c, int r) { return arm7_reg_read(&c->cpu, r); }
void vv_arm7_set_reg(vv_arm7 *c, int r, uint32_t v) { arm7_reg_write(&c->cpu, r, v); }
uint32_t vv_arm7_bank(vv_arm7 *c, int i) { return c->cpu.registers[i]; }
void vv_arm7_set_bank(vv_arm7 *c, int i, uint32_t v) { c->cpu.registers[i] = v; }
int vv_arm7_settled(vv_arm7 *c) { return c->cpu.phased_op_id == 0; }

uint64_t vv_arm7_run(vv_arm7 *c, uint64_t n, const volatile int *irq, uint32_t stop_pc,
                     const volatile int *stop) {
	arm7_t *cpu = &c->cpu;
	uint64_t i = 0;
	for (; i < n; i++) {
		if (cpu->registers[PC] == stop_pc && cpu->phased_op_id == 0) break;
		if (*stop) break;
		if (*irq) arm7_process_interrupts(cpu);
		arm7_exec_instruction(cpu);
	}
	return i;
}

void vv_arm7_disasm(vv_arm7 *c, uint32_t addr, char *out, int n) {
	arm9_get_disasm(&c->cpu, addr, out, (size_t)n); /* the core only defines the v5 disassembler; text only */
}

void vv_arm7_get_state(vv_arm7 *c, vv_arm7_state *s) {
	const arm7_t *p = &c->cpu;
	memset(s, 0, sizeof *s);
	memcpy(s->r, p->registers, sizeof s->r);
	s->prefetch_pc = p->prefetch_pc;
	memcpy(s->prefetch_opcode, p->prefetch_opcode, sizeof s->prefetch_opcode);
	s->phased_opcode = p->phased_opcode;
	s->phased_op_id = p->phased_op_id;
	s->phase = p->phase;
	s->block[0] = p->block.addr, s->block[1] = p->block.r15_off, s->block[2] = p->block.last_bank;
	s->block[3] = p->block.base_addr, s->block[4] = p->block.cycle, s->block[5] = p->block.num_regs;
	s->seq = p->next_fetch_sequential;
	s->wfi = p->wait_for_interrupt;
}
void vv_arm7_set_state(vv_arm7 *c, const vv_arm7_state *s) {
	arm7_t *p = &c->cpu;
	memcpy(p->registers, s->r, sizeof s->r);
	p->prefetch_pc = s->prefetch_pc;
	memcpy(p->prefetch_opcode, s->prefetch_opcode, sizeof s->prefetch_opcode);
	p->phased_opcode = s->phased_opcode;
	p->phased_op_id = s->phased_op_id;
	p->phase = s->phase;
	p->block.addr = s->block[0], p->block.r15_off = s->block[1], p->block.last_bank = s->block[2];
	p->block.base_addr = s->block[3], p->block.cycle = s->block[4], p->block.num_regs = s->block[5];
	p->next_fetch_sequential = s->seq;
	p->wait_for_interrupt = s->wfi;
}
uint32_t vv_arm7_icycles(vv_arm7 *c) { return c->cpu.i_cycles; }
void vv_arm7_add_icycles(vv_arm7 *c, uint32_t n) { c->cpu.i_cycles += n; }
