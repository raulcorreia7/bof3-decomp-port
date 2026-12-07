/* Unit test: LP64 long / unsigned long / u_long lowering and ASSERT_SIZE preservation. */
typedef unsigned long u_long;
typedef signed long s32;
typedef unsigned long u32;
typedef unsigned long long u64;
typedef signed long long s64;

#define ASSERT_SIZE(type, sz) typedef char sa_##type[(sizeof(type) == (sz)) ? 1 : -1]

typedef struct VecLong {
    long vx, vy, vz, pad;
} VecLong;
ASSERT_SIZE(VecLong, 16);

typedef struct MixedLongs {
    unsigned long flags;
    u_long tag;
    signed long delta;
    long int count;
    unsigned long int mask;
    s32 pad32;
    u64 wide_u;
    s64 wide_s;
} MixedLongs;
ASSERT_SIZE(MixedLongs, 40);

long lp64_compute(unsigned long a, u_long b) {
    long sum = (long)(a + b);
    unsigned long sz = (unsigned long)sizeof(long);
    return sum + (long)sz;
}

int test_lp64_run(void) {
    MixedLongs m;
    m.flags = 0x12345678u;
    m.tag = 0x80010000u;
    m.delta = -42;
    m.count = 7;
    m.mask = 0xFFFFFFFFu;
    m.pad32 = 0;
    m.wide_u = 0x1122334455667788ULL;
    m.wide_s = -100000000000LL;
    if (sizeof(VecLong) != 16) {
        return 1;
    }
    if (sizeof(MixedLongs) != 40) {
        return 2;
    }
    if (sizeof(u_long) != 4) {
        return 3;
    }
    if (sizeof(u64) != 8 || sizeof(s64) != 8) {
        return 4;
    }
    if (lp64_compute(10u, 20u) != 34) {
        return 5;
    }
    if (m.delta != -42 || m.count != 7) {
        return 6;
    }
    return 0;
}
