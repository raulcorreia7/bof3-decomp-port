/* Unit test: declarative [[type_override]], [[null_guard]], and [[asan_guard]] rules. */
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned long u32;

typedef struct HostHandle {
    void* native_ctx;
    int fd;
} HostHandle;

typedef struct MixedRecord {
    u8* guest_buf;
    void* host_cookie;
    u32 raw_word;
} MixedRecord;

typedef struct FakeActor {
    u32 pad;
    u16 facing;
    u16 hp;
} FakeActor;

u32 Rule_NullDeref(u32* ptr) {
    return *ptr;
}

u16 Rule_NullOffsetDeref(u8* a2) {
    return *(u16*)(a2 + 0x32);
}

u16 Rule_NullMember(FakeActor* actor) {
    return actor->facing;
}

u16 Rule_ZeroFallback(u16* p) {
    return *p;
}

int Rule_AsanOverread(const u8* buf) {
    u8 small[4] = {1, 2, 3, 4};
    return small[0] + buf[0];
}

int test_rules_host_sizes(void) {
    /* HostHandle is marked host_only => native_ctx stays 8-byte host pointer on 64-bit. */
    if (sizeof(HostHandle) != sizeof(void*) + sizeof(void*)) {
        return 1;
    }
    /* MixedRecord: guest_buf lowered to 4B, host_cookie kept as 8B pointer. */
    if (sizeof(((MixedRecord*)0)->guest_buf) != 4) {
        return 2;
    }
    if (sizeof(((MixedRecord*)0)->host_cookie) != sizeof(void*)) {
        return 3;
    }
    return 0;
}
