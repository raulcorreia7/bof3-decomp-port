#ifndef BOF3_PORT_H
#define BOF3_PORT_H

#include <psx/mem.h>

#undef KERNEL_RAM
#define KERNEL_RAM(offset) MEM_PTR(u8, 0x80000100u + (u32)(offset))

#endif
