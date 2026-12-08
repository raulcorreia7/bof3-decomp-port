#ifndef BOF3_PORT_H
#define BOF3_PORT_H

#include <stdint.h>

#define PSYQ_PORTABLE_PTAG 1
void* bof3_host_ptr(uint32_t address);
uint32_t bof3_guest_addr(const void* host);
const void* bof3_resolve_fn(uint32_t address);
#define PSX_ADDR(address) bof3_host_ptr((uint32_t)(address))

int Port_PlayLogoMovie(void);
void Port_OnFrameBoundary(void);
int Port_ActivateOverlay(uint32_t load_arg, uint32_t first_word, uint32_t bytes_left);
#define DECOMP_PLAY_LOGO_MOVIE() Port_PlayLogoMovie()
#define DECOMP_ON_FRAME_BOUNDARY() Port_OnFrameBoundary()
#define DECOMP_EMI_LOAD_ENTRY(load_arg, first_word, sz)                                            \
    Port_ActivateOverlay((uint32_t)(load_arg), (uint32_t)(first_word), (uint32_t)(sz))

#include <psx/mem.h>

#undef KERNEL_RAM
#define KERNEL_RAM(offset) MEM_PTR(u8, 0x80000100u + (u32)(offset))

void PS1_EnterCriticalSection(void);
void PS1_ExitCriticalSection(void);
#undef EnterCriticalSection
#undef ExitCriticalSection
#define EnterCriticalSection PS1_EnterCriticalSection
#define ExitCriticalSection PS1_ExitCriticalSection

#endif
