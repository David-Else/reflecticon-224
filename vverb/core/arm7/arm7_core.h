/* Thin C API around the vendored SkyEmu ARM7TDMI core (vendor/skyemu/arm7.h, unmodified).
 * arm7_core.c is the one translation unit that includes the vendored header; everything
 * V-Verb-specific talks to the core only through this API (bus callbacks + registers). */
#ifndef VV_ARM7_CORE_H
#define VV_ARM7_CORE_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct vv_arm7_bus {
	void *ud;
	uint32_t (*read32)(void *ud, uint32_t a);  /* a is 4-aligned by the caller here */
	uint32_t (*read16)(void *ud, uint32_t a);  /* a is 2-aligned */
	uint8_t (*read8)(void *ud, uint32_t a);
	void (*write32)(void *ud, uint32_t a, uint32_t v);
	void (*write16)(void *ud, uint32_t a, uint16_t v);
	void (*write8)(void *ud, uint32_t a, uint8_t v);
	/* coprocessor register transfers (MCR/MRC) */
	uint32_t (*cp_read)(void *ud, int cp, int op, int cn, int cm, int cpop);
	void (*cp_write)(void *ud, int cp, int op, int cn, int cm, int cpop, uint32_t v);
} vv_arm7_bus;

typedef struct vv_arm7 vv_arm7;

/* register indices as in the core: 0..15 = r0..r15 of the current mode, 16 = CPSR */
enum { VV_R13_IRQ = 24, VV_R14_IRQ = 25, VV_R13_SVC = 26, VV_R14_SVC = 27, VV_SPSR_IRQ = 33 };

vv_arm7 *vv_arm7_new(const vv_arm7_bus *bus);
void vv_arm7_free(vv_arm7 *c);
/* jump: set PC (bit 0 selects Thumb) with a refilled pipeline, keeping the other registers */
void vv_arm7_jump(vv_arm7 *c, uint32_t pc);
void vv_arm7_set_cpsr(vv_arm7 *c, uint32_t cpsr);
uint32_t vv_arm7_cpsr(vv_arm7 *c);
/* r0..r15 of the current mode (r15 = address of the next instruction, without the Thumb bit) */
uint32_t vv_arm7_reg(vv_arm7 *c, int r);
void vv_arm7_set_reg(vv_arm7 *c, int r, uint32_t v);
/* raw banked register file index (see enum above) */
uint32_t vv_arm7_bank(vv_arm7 *c, int idx);
void vv_arm7_set_bank(vv_arm7 *c, int idx, uint32_t v);

/* Run up to n core steps. Before each step, if *irq_line is non-zero the core is offered the
 * IRQ (it takes it only when CPSR.I is clear). Stops early when the next instruction is at
 * stop_pc (pass 1 to disable) or when *stop_flag becomes non-zero. Returns steps executed.
 * One step = one arm7_exec_instruction call (an instruction or one pipeline-refill phase). */
uint64_t vv_arm7_run(vv_arm7 *c, uint64_t n, const volatile int *irq_line, uint32_t stop_pc,
                     const volatile int *stop_flag);
/* is the core at an instruction boundary with a full pipeline (no pending refill / block op)? */
int vv_arm7_settled(vv_arm7 *c);
/* The core state that decides what it does next: the register file, the pipeline and a phased
 * operation in progress. Equal states with equal memory and devices give equal futures. Left out:
 * what the core only counts or records for a debugger (i_cycles, its branch and SWI rings). */
typedef struct vv_arm7_state {
	uint32_t r[37];
	uint32_t prefetch_pc, prefetch_opcode[5], phased_opcode, phased_op_id, phase, block[6];
	uint32_t seq, wfi;
} vv_arm7_state;
void vv_arm7_get_state(vv_arm7 *c, vv_arm7_state *s);
/* put back a state vv_arm7_get_state took (what it leaves out is left as it is) */
void vv_arm7_set_state(vv_arm7 *c, const vv_arm7_state *s);
/* the core's i-cycle count (counted, not used here); advanced when the system skips steps */
uint32_t vv_arm7_icycles(vv_arm7 *c);
void vv_arm7_add_icycles(vv_arm7 *c, uint32_t n);
/* disassemble one instruction (core's own disassembler; for traces) */
void vv_arm7_disasm(vv_arm7 *c, uint32_t addr, char *out, int n);

#ifdef __cplusplus
}
#endif
#endif
