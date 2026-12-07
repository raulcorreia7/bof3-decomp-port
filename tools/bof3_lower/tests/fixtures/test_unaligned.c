/* Unit test: UBSan-clean unaligned loads, stores, compound assigns, and inc/dec. */
typedef unsigned char u8;
typedef unsigned short u16;
typedef signed short s16;
typedef unsigned long u32;
typedef signed long s32;

static u8* bump_ptr(u8** p, int* calls) {
    u8* cur = *p;
    *p = cur + 1;
    (*calls)++;
    return cur;
}

int test_unaligned_run(void) {
    u8 buf[32];
    int i;
    for (i = 0; i < 32; ++i) {
        buf[i] = 0;
    }

    /* Unaligned u32 store + load at offset +1 */
    *(u32*)(buf + 1) = 0x11223344u;
    if (*(u32*)(buf + 1) != 0x11223344u) {
        return 1;
    }

    /* Unaligned s16 store + load + compound ops at offset +5 */
    *(s16*)(buf + 5) = -100;
    *(s16*)(buf + 5) += 40;
    if (*(s16*)(buf + 5) != -60) {
        return 2;
    }

    /* Unaligned u16 bitwise compound ops at offset +7 */
    *(u16*)(buf + 7) = 0x00F0u;
    *(u16*)(buf + 7) |= 0x8005u;
    *(u16*)(buf + 7) &= 0x80FFu;
    *(u16*)(buf + 7) ^= 0x000Fu;
    if (*(u16*)(buf + 7) != 0x80FAu) {
        return 3;
    }

    /* Unaligned s32 shift/sub/mul + pre/post inc/dec at offset +9 */
    *(s32*)(buf + 9) = 10;
    *(s32*)(buf + 9) <<= 2;
    *(s32*)(buf + 9) -= 5;
    if (*(s32*)(buf + 9) != 35) {
        return 4;
    }
    if ((*(s32*)(buf + 9))++ != 35 || *(s32*)(buf + 9) != 36) {
        return 5;
    }
    if (++(*(s32*)(buf + 9)) != 37) {
        return 6;
    }

    /* Subscripted unaligned cast ((u32*)(buf + 1))[2] */
    ((u32*)(buf + 1))[2] = 0xAABBCCDDu;
    if (((u32*)(buf + 1))[2] != 0xAABBCCDDu) {
        return 7;
    }

    /* Verify single evaluation of side-effecting address in compound assignment */
    {
        u8* cursor = buf + 17;
        int calls = 0;
        *(u32*)cursor = 100u;
        *(u32*)bump_ptr(&cursor, &calls) += 23u;
        if (calls != 1) {
            return 8;
        }
        if (*(u32*)(buf + 17) != 123u) {
            return 9;
        }
    }

    return 0;
}
