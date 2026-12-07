#ifndef BOF3_PORT_H
#define BOF3_PORT_H

#ifdef _WIN32
#define _WCHAR_T
#endif

#include <stdint.h>

#if UINTPTR_MAX != 0xFFFFFFFFu
void* bof3_host_ptr(uint32_t address);
uint32_t bof3_guest_addr(const void* host);
const void* bof3_resolve_fn(uint32_t address);
#define PSX_ADDR(address) bof3_host_ptr((uint32_t)(address))
#endif

#include <psx/mem.h>

#undef KERNEL_RAM
#define KERNEL_RAM(offset) MEM_PTR(u8, 0x80000100u + (u32)(offset))

#endif
