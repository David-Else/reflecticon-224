/* Musashi configuration for the DP Pro host (MC68340 = CPU32 core + SIM40).
 * Selected with -DMUSASHI_CNF='"m68kconf_dppro.h"'. The CPU32 is run as a 68020:
 * the instruction sets differ only in CPU32 extras (TBLx, LPSTOP, BGND), which the
 * host traps through the line-F path, and 68020 extras the ROM never uses.
 */
#ifndef M68KCONF_DPPRO_H
#define M68KCONF_DPPRO_H

#define OPT_OFF             0
#define OPT_ON              1
#define OPT_SPECIFY_HANDLER 2

#define M68K_COMPILE_FOR_MAME      OPT_OFF

#define M68K_EMULATE_010            OPT_ON
#define M68K_EMULATE_EC020          OPT_ON
#define M68K_EMULATE_020            OPT_ON
#define M68K_EMULATE_030            OPT_OFF
#define M68K_EMULATE_040            OPT_OFF

#define M68K_SEPARATE_READS         OPT_OFF
#define M68K_SIMULATE_PD_WRITES     OPT_OFF

/* Internal SIM40 modules supply their own vectors (IVR/IR registers); external
 * IRQ pins are autovectored through AVR. The host decides per level. */
#define M68K_EMULATE_INT_ACK        OPT_SPECIFY_HANDLER
#define M68K_INT_ACK_CALLBACK(A)    dppro_int_ack(A)

#define M68K_EMULATE_BKPT_ACK       OPT_OFF
#define M68K_BKPT_ACK_CALLBACK()    0
#define M68K_EMULATE_TRACE          OPT_OFF
#define M68K_EMULATE_RESET          OPT_SPECIFY_HANDLER
#define M68K_RESET_CALLBACK()       dppro_reset_instr()
#define M68K_CMPILD_HAS_CALLBACK    OPT_OFF
#define M68K_CMPILD_CALLBACK(v,r)   0
#define M68K_RTE_HAS_CALLBACK       OPT_OFF
#define M68K_RTE_CALLBACK()         0
#define M68K_TAS_HAS_CALLBACK       OPT_OFF
#define M68K_TAS_CALLBACK()         1
#define M68K_ILLG_HAS_CALLBACK      OPT_SPECIFY_HANDLER
#define M68K_ILLG_CALLBACK(opcode)  dppro_illegal(opcode)

/* Function codes: MOVES with DFC = 7 writes MBAR in CPU space ($3FF00). */
#define M68K_EMULATE_FC             OPT_SPECIFY_HANDLER
#define M68K_SET_FC_CALLBACK(A)     dppro_set_fc(A)

#define M68K_MONITOR_PC             OPT_OFF
#define M68K_SET_PC_CALLBACK(A)     0

#define M68K_INSTRUCTION_HOOK       OPT_SPECIFY_HANDLER
#define M68K_INSTRUCTION_CALLBACK(pc) dppro_instr_hook(pc)

#define M68K_EMULATE_PREFETCH       OPT_OFF
#define M68K_EMULATE_ADDRESS_ERROR  OPT_OFF

#define M68K_LOG_ENABLE             OPT_OFF
#define M68K_LOG_1010_1111          OPT_OFF
#define M68K_LOG_FILEHANDLE         stderr

#define M68K_EMULATE_PMMU           OPT_OFF
#define M68K_USE_64_BIT             OPT_ON
/* The CPU state is per thread (the M68K_TLS change in m68kcpu.h/.c): a Unit or SideCpu installs its
 * own context at the start of every run, so CPUs on different threads run at once, with no lock. */
#if defined(__cplusplus)
#define M68K_TLS thread_local
#elif defined(_MSC_VER)
#define M68K_TLS __declspec(thread)
#else
#define M68K_TLS _Thread_local
#endif

#ifdef __cplusplus
extern "C" {
#endif
int  dppro_int_ack(int level);
void dppro_reset_instr(void);
int  dppro_illegal(int opcode);
void dppro_set_fc(unsigned int fc);
void dppro_instr_hook(unsigned int pc);
#ifdef __cplusplus
}
#endif

#endif
