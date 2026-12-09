#ifndef BOF3_PORT_H
#define BOF3_PORT_H

#include <stdint.h>

#ifndef OT_TYPE
typedef uint64_t OT_TYPE;
#define OT_TYPE OT_TYPE
#endif
#ifndef O_TAG
typedef uint64_t O_TAG;
#define O_TAG O_TAG
#endif
void* bof3_host_ptr(uint32_t address);
uint32_t bof3_guest_addr(const void* host);
void bof3_unbound_call(uint32_t address, const char* name);
#define PSX_ADDR(address) bof3_host_ptr((uint32_t)(address))
#define PSX_GUEST_ADDR(host) bof3_guest_addr((const void*)(host))

int Port_PlayLogoMovie(void);
void Port_OnFrameBoundary(void);
int Port_ActivateOverlay(uint32_t load_arg, uint32_t first_word, uint32_t bytes_left);
#define DECOMP_PLAY_LOGO_MOVIE() Port_PlayLogoMovie()
#define DECOMP_ON_FRAME_BOUNDARY() Port_OnFrameBoundary()
#define DECOMP_EMI_LOAD_ENTRY(load_arg, first_word, sz)                                            \
    Port_ActivateOverlay((uint32_t)(load_arg), (uint32_t)(first_word), (uint32_t)(sz))

#include <psx/mem.h>
#include <sys/actor.h>

#undef ACTOR_SIZE
#define ACTOR_SIZE sizeof(Actor)

#undef KERNEL_RAM
#define KERNEL_RAM(offset) MEM_PTR(u8, 0x80000100u + (u32)(offset))

void PS1_EnterCriticalSection(void);
void PS1_ExitCriticalSection(void);
#undef EnterCriticalSection
#undef ExitCriticalSection
#define EnterCriticalSection PS1_EnterCriticalSection
#define ExitCriticalSection PS1_ExitCriticalSection

#ifdef _WIN32
int psyz_open(const char* devname, int flag, ...);
int psyz_read(int fd, void* buf, unsigned int n);
int psyz_write(int fd, const void* buf, unsigned int n);
#else
int psyz_open(const char* devname, int flag);
long psyz_read(long fd, void* buf, long n);
int psyz_write(int fd, char* buf, int n);
#endif
int psyz_close(int fd);
unsigned long psyz_lseek(int fd, unsigned int offset, int flag);
#undef open
#undef close
#undef read
#undef write
#undef lseek
#define open psyz_open
#define close psyz_close
#define read psyz_read
#define write psyz_write
#define lseek psyz_lseek

#endif
