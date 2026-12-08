#ifndef BOF3_PORT_H
#define BOF3_PORT_H

#include <stdint.h>

#if UINTPTR_MAX != 0xFFFFFFFFu
#define PSYQ_PORTABLE_PTAG 1
void* bof3_host_ptr(uint32_t address);
uint32_t bof3_guest_addr(const void* host);
const void* bof3_resolve_fn(uint32_t address);
#define PSX_ADDR(address) bof3_host_ptr((uint32_t)(address))
#endif

int Port_PlayLogoMovie(void);
void Port_OnFrameBoundary(void);
#define DECOMP_PLAY_LOGO_MOVIE() Port_PlayLogoMovie()
#define DECOMP_ON_FRAME_BOUNDARY() Port_OnFrameBoundary()

#include <psx/mem.h>

#undef KERNEL_RAM
#define KERNEL_RAM(offset) MEM_PTR(u8, 0x80000100u + (u32)(offset))

#endif
