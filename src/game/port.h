#ifndef BOF3_PORT_H
#define BOF3_PORT_H

#include <_backend.h>
#include <stdint.h>

void* bof3_host_ptr(uint32_t address);
uint32_t bof3_guest_addr(const void* host);
uint64_t bof3_ot_encode_addr(uintptr_t addr);
void* bof3_ot_decode_addr(uint64_t addr);
void bof3_unbound_call(uint32_t address, const char* name);
#define PSX_ADDR(address) bof3_host_ptr((uint32_t)(address))
#define PSX_GUEST_ADDR(host) bof3_guest_addr((const void*)(host))
#define PSYQ_OT_ENCODE_ADDR(addr) bof3_ot_encode_addr((uintptr_t)(addr))
#define PSYQ_OT_DECODE_ADDR(addr) bof3_ot_decode_addr((uint64_t)(addr))

int Port_PlayLogoMovie(void);
void Port_OnFrameBoundary(void);
int Port_ActivateOverlay(uint32_t load_arg, uint32_t first_word, uint32_t bytes_left);
int Port_WidescreenExtraCols(void);
int Port_WidescreenRingInset(int inset);
int Port_WidescreenCellCullX(int sx);
#define DECOMP_PLAY_LOGO_MOVIE() Port_PlayLogoMovie()
#define DECOMP_ON_FRAME_BOUNDARY() Port_OnFrameBoundary()
#define DECOMP_EMI_LOAD_ENTRY(load_arg, first_word, sz)                                            \
    Port_ActivateOverlay((uint32_t)(load_arg), (uint32_t)(first_word), (uint32_t)(sz))
#define DECOMP_WS_RING_INSET(inset) Port_WidescreenRingInset((int)(inset))
#define DECOMP_WS_CELL_CULL_X(sx) Port_WidescreenCellCullX((int)(sx))
#define DECOMP_WS_SPRITE_CULL(actor, sx, sy)                                                       \
    do                                                                                             \
    {                                                                                              \
        int _ws_sx = (int)(sx);                                                                    \
        int _ws_sy = (int)(sy);                                                                    \
        int _ws_e = Port_WidescreenExtraCols();                                                    \
        if ((uint16_t)(_ws_sx + 0x40) > 0x1C0U || (uint16_t)(_ws_sy + 0x40) > 0x170U)              \
        {                                                                                          \
            (actor)->header.flags |= ACTOR_FLAG_OFFSCREEN;                                         \
        }                                                                                          \
        else                                                                                       \
        {                                                                                          \
            (actor)->header.flags &= ~ACTOR_FLAG_OFFSCREEN;                                        \
        }                                                                                          \
        if ((uint16_t)(_ws_sx + 0x40 + _ws_e) > (uint32_t)(0x1C0U + (2U * (uint32_t)_ws_e)) ||     \
            (uint16_t)(_ws_sy + 0x40) > 0x170U)                                                    \
        {                                                                                          \
            return;                                                                                \
        }                                                                                          \
    } while (0)
#define DECOMP_WS_ACTOR_CULL(actor, x, sy, pad_r, pad_l, pad_b, pad_t)                             \
    do                                                                                             \
    {                                                                                              \
        int32_t _ws_x = (int32_t)(x);                                                              \
        int16_t _ws_sy = (int16_t)(sy);                                                            \
        int32_t _ws_pr = (int32_t)(pad_r);                                                         \
        int32_t _ws_pl = (int32_t)(pad_l);                                                         \
        int32_t _ws_pb = (int32_t)(pad_b);                                                         \
        int32_t _ws_pt = (int32_t)(pad_t);                                                         \
        int32_t _ws_e = (int32_t)Port_WidescreenExtraCols();                                       \
        if (((_ws_pr + SCREEN_WIDTH) < _ws_x) || (_ws_x < -_ws_pl) ||                              \
            ((_ws_pb + SCREEN_HEIGHT) < _ws_sy) || (_ws_sy < -_ws_pt))                             \
        {                                                                                          \
            (actor)->header.flags |= ACTOR_FLAG_OFFSCREEN;                                         \
        }                                                                                          \
        else                                                                                       \
        {                                                                                          \
            (actor)->header.flags &= ~ACTOR_FLAG_OFFSCREEN;                                        \
        }                                                                                          \
        if (((_ws_pr + SCREEN_WIDTH + _ws_e) < _ws_x) || (_ws_x < -(_ws_pl + _ws_e)) ||            \
            ((_ws_pb + SCREEN_HEIGHT) < _ws_sy) || (_ws_sy < -_ws_pt))                             \
        {                                                                                          \
            return;                                                                                \
        }                                                                                          \
    } while (0)
#define DECOMP_WS_FULLSCREEN_X() (-Port_WidescreenExtraCols())
#define DECOMP_WS_FULLSCREEN_W() (SCREEN_WIDTH + (2 * Port_WidescreenExtraCols()))
#define DECOMP_WS_FULLSCREEN_RIGHT() (SCREEN_WIDTH + Port_WidescreenExtraCols())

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
