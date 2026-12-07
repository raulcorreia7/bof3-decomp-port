/* Unit test: g_Self / SELF() / SELF_SET() / SELF_BYTES / SP_REF() lowering. */
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned long u32;
typedef signed long s32;

#define SCRATCH_PAD             0x1F800000u
#define PSX_ADDR(addr)          (addr)
#define MEM_PTR(type, addr)     ((type*)PSX_ADDR(addr))
#define MEM(type, addr)         (*MEM_PTR(type, addr))
#define SP(off)                 (SCRATCH_PAD + (u32)(off))
#define SP_PTR(type, off)       MEM_PTR(type, SP(off))
#define SP_REF(type, off)       MEM(type, SP(off))

struct Self;
extern struct Self* g_Self;

#define SELF(type)       ((type*)g_Self)
#define SELF_BYTES       ((u8*)g_Self)
#define SELF_SET(record) (g_Self = (void*)(record))

typedef struct ActorRec {
    u16 hp;
    u16 mp;
    u32 tag;
} ActorRec;

extern unsigned char* mock_psx_ram(unsigned int offset);

int test_self_sp_run(void) {
    ActorRec* a = (ActorRec*)mock_psx_ram(0x1000u);
    a->hp = 120;
    a->mp = 45;
    a->tag = 0xCAFEBABEu;

    SELF_SET(a);
    if (SELF(ActorRec)->hp != 120 || SELF(ActorRec)->mp != 45) {
        return 1;
    }
    SELF(ActorRec)->hp += 30;
    if (a->hp != 150) {
        return 2;
    }
    if (SELF_BYTES[0] != 150) {
        return 3;
    }

    /* Scalar scratchpad cell */
    SP_REF(u32, 0x20u) = 0xDEADBEEFu;
    if (SP_REF(u32, 0x20u) != 0xDEADBEEFu) {
        return 4;
    }
    SP_REF(u32, 0x20u) += 1u;
    if (SP_REF(u32, 0x20u) != 0xDEADBEF0u) {
        return 5;
    }

    /* Pointer scratchpad cell (0x1F800044) */
    SP_REF(ActorRec*, 0x44u) = a;
    if (SP_REF(ActorRec*, 0x44u)->tag != 0xCAFEBABEu) {
        return 6;
    }
    return 0;
}
