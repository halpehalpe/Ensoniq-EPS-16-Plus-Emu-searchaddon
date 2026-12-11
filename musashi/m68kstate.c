/* Snapshots of the 68000's state for the EPS-16 Plus emulator: the part of Musashi's CPU
 * structure that holds registers and flags (everything before the cycle tables and the host
 * callbacks, which are pointers and stay as the running program set them). */
#include <stddef.h>
#include <string.h>
#include "m68kcpu.h"

unsigned int m68k_state_size(void) { return (unsigned int)offsetof(m68ki_cpu_core, cyc_instruction); }
void m68k_state_get(void *dst) { memcpy(dst, &m68ki_cpu, offsetof(m68ki_cpu_core, cyc_instruction)); }
void m68k_state_set(const void *src) { memcpy(&m68ki_cpu, src, offsetof(m68ki_cpu_core, cyc_instruction)); }
