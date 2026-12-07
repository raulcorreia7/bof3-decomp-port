/* Port-side shim for the start-menu units (src/overlays/menu/start/08): each function declares
 * the party cursor D_80148656 at block scope as s8 or as u8 (start_08.h EXTERN_PARTY_CURSOR_*),
 * which a modern compiler rejects within one unit. Each block's declaration becomes a typedef,
 * and the name a view of the one byte through the block's type. */
#include "overlays/menu/start/08/start_08.h"

typedef u8 bof3_party_cursor_t;
extern u8 bof3_party_cursor __asm__("D_80148656");

#undef EXTERN_PARTY_CURSOR_S8
#undef EXTERN_PARTY_CURSOR_U8
#define EXTERN_PARTY_CURSOR_S8 typedef s8 bof3_party_cursor_t
#define EXTERN_PARTY_CURSOR_U8 typedef u8 bof3_party_cursor_t
#define D_80148656 (*(bof3_party_cursor_t*)&bof3_party_cursor)
