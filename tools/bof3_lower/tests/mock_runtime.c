/* Mock 64-bit PS1 RAM runtime for executing lowered C99 unit tests under ASan/UBSan. */
#include "bof3_lower_runtime.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PSX_RAM_BASE 0x80000000u
#define PSX_RAM_SIZE (2u * 1024u * 1024u)
#define PSX_SP_BASE  0x1F800000u
#define PSX_SP_SIZE  0x400u

static uint8_t g_MockRam[PSX_RAM_SIZE];
static uint8_t g_MockScratchpad[PSX_SP_SIZE];

typedef struct FnSlot {
    uint32_t addr;
    const void* fn;
} FnSlot;

static FnSlot g_FnTable[64];
static size_t g_FnCount = 0;

void mock_psx_reset(void) {
    memset(g_MockRam, 0, sizeof(g_MockRam));
    memset(g_MockScratchpad, 0, sizeof(g_MockScratchpad));
    g_FnCount = 0;
}

uint8_t* mock_psx_ram(uint32_t offset) {
    return &g_MockRam[offset];
}

uint8_t* mock_psx_low_ram(uint32_t offset) {
    /* PS1 physical 0x00000000 + offset mirrors KSEG0 0x80000000 + offset. */
    return &g_MockRam[offset];
}

void mock_psx_register_fn(uint32_t guest_addr, const void* host_fn) {
    g_FnTable[g_FnCount].addr = guest_addr;
    g_FnTable[g_FnCount].fn = host_fn;
    ++g_FnCount;
}

void* bof3_host_ptr(uint32_t address) {
    if (address == 0u) {
        return NULL;
    }
    if (address >= PSX_SP_BASE && address < PSX_SP_BASE + PSX_SP_SIZE) {
        return &g_MockScratchpad[address - PSX_SP_BASE];
    }
    if (address >= PSX_RAM_BASE && address < PSX_RAM_BASE + PSX_RAM_SIZE) {
        return &g_MockRam[address - PSX_RAM_BASE];
    }
    fprintf(stderr, "mock_runtime: invalid guest addr 0x%08X\n", address);
    abort();
}

uint32_t bof3_guest_addr(const void* host) {
    if (host == NULL) {
        return 0u;
    }
    const uint8_t* p = (const uint8_t*)host;
    if (p >= g_MockRam && p < g_MockRam + PSX_RAM_SIZE) {
        return PSX_RAM_BASE + (uint32_t)(p - g_MockRam);
    }
    if (p >= g_MockScratchpad && p < g_MockScratchpad + PSX_SP_SIZE) {
        return PSX_SP_BASE + (uint32_t)(p - g_MockScratchpad);
    }
    for (size_t i = 0; i < g_FnCount; ++i) {
        if (g_FnTable[i].fn == host) {
            return g_FnTable[i].addr;
        }
    }
    fprintf(stderr, "mock_runtime: unknown host ptr %p\n", host);
    abort();
}

const void* bof3_resolve_fn(uint32_t address) {
    for (size_t i = 0; i < g_FnCount; ++i) {
        if (g_FnTable[i].addr == address) {
            return g_FnTable[i].fn;
        }
    }
    fprintf(stderr, "mock_runtime: unresolved fn addr 0x%08X\n", address);
    abort();
}
