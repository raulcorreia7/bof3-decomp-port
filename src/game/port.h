#ifndef BOF3_PORT_H
#define BOF3_PORT_H

#include <_backend.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#define BOF3_OT_ALIGN4 __attribute__((__aligned__(4)))
#else
#define BOF3_OT_ALIGN4
#endif

#ifndef OT_TYPE
typedef uint64_t OT_TYPE;
#define OT_TYPE OT_TYPE
#endif
#ifndef O_TAG
typedef uint64_t BOF3_OT_ALIGN4 O_TAG;
#define O_TAG O_TAG
#endif

void* bof3_host_ptr(uint32_t address);
uint32_t bof3_guest_addr(const void* host);
uint64_t bof3_ot_encode_addr(uintptr_t addr);
void* bof3_ot_decode_addr(uint64_t addr);
#define PSX_ADDR(address) bof3_host_ptr((uint32_t)(address))
#define PSX_GUEST_ADDR(host) bof3_guest_addr((const void*)(host))
#define PSYQ_OT_ENCODE_ADDR(addr) bof3_ot_encode_addr((uintptr_t)(addr))
#define PSYQ_OT_DECODE_ADDR(addr) bof3_ot_decode_addr((uint64_t)(addr))

int Port_PlayLogoMovie(void);
void Port_OnFrameBoundary(void);
int Port_ActivateOverlay(uint32_t load_arg, uint32_t first_word, uint32_t bytes_left);
int Port_WidescreenExtraCols(void);
#define DECOMP_PLAY_LOGO_MOVIE() Port_PlayLogoMovie()
#define DECOMP_ON_FRAME_BOUNDARY() Port_OnFrameBoundary()
#define DECOMP_EMI_LOAD_ENTRY(load_arg, first_word, sz)                                            \
    Port_ActivateOverlay((uint32_t)(load_arg), (uint32_t)(first_word), (uint32_t)(sz))
#define DECOMP_WIDESCREEN_EXTRA_COLS() Port_WidescreenExtraCols()

#include <psx/mem.h>

#undef KERNEL_RAM
#define KERNEL_RAM(offset) MEM_PTR(u8, 0x80000100u + (u32)(offset))

void PS1_EnterCriticalSection(void);
void PS1_ExitCriticalSection(void);
#undef EnterCriticalSection
#undef ExitCriticalSection
#define EnterCriticalSection PS1_EnterCriticalSection
#define ExitCriticalSection PS1_ExitCriticalSection

#ifdef _WIN32
int PsxBackend_Open(const char* devname, int flag, ...);
int PsxBackend_Read(int fd, void* buf, unsigned int n);
int PsxBackend_Write(int fd, const void* buf, unsigned int n);
#else
int PsxBackend_Open(const char* devname, int flag);
long PsxBackend_Read(long fd, void* buf, long n);
int PsxBackend_Write(int fd, char* buf, int n);
#endif
int PsxBackend_Close(int fd);
unsigned long PsxBackend_Lseek(int fd, unsigned int offset, int flag);
#undef open
#undef close
#undef read
#undef write
#undef lseek
#define open PsxBackend_Open
#define close PsxBackend_Close
#define read PsxBackend_Read
#define write PsxBackend_Write
#define lseek PsxBackend_Lseek

#endif
