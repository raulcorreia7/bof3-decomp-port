#include "overlays/menu/start/08/start_08.h"

typedef u8 bof3_party_cursor_t;
extern u8 bof3_party_cursor __asm__("D_80148656");

#undef EXTERN_PARTY_CURSOR_S8
#undef EXTERN_PARTY_CURSOR_U8
#define EXTERN_PARTY_CURSOR_S8 typedef s8 bof3_party_cursor_t
#define EXTERN_PARTY_CURSOR_U8 typedef u8 bof3_party_cursor_t
#define D_80148656 (*(bof3_party_cursor_t*)&bof3_party_cursor)
