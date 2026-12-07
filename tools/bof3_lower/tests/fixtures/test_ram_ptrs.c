/* Unit test: RAM-struct pointer lowering (data ptrs, fn ptrs, ptr arrays, unions, 0 <-> NULL). */
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned long u32;
typedef signed long s32;
typedef void (*Callback)(void);

#define ASSERT_SIZE(type, sz) typedef char sa_##type[(sizeof(type) == (sz)) ? 1 : -1]
#define ASSERT_OFFSET(type, m, off) \
    typedef char sa_##type##_##m[(((unsigned int)(unsigned long)&((type*)0)->m) == (off)) ? 1 : -1]

typedef struct Node {
    struct Node* next;
    u8* payload;
    u32 value;
} Node;
ASSERT_SIZE(Node, 12);

typedef struct HandlerTable {
    Callback steps[4];
    u8 *a, *b;
} HandlerTable;
ASSERT_SIZE(HandlerTable, 24);

typedef union PtrUnion {
    u8* bytes;
    u32* words;
} PtrUnion;
ASSERT_SIZE(PtrUnion, 4);

static int g_CbHits = 0;

void sample_cb_1(void) {
    g_CbHits += 10;
}

void sample_cb_2(void) {
    g_CbHits += 20;
}

extern unsigned char* mock_psx_ram(unsigned int offset);
extern void mock_psx_register_fn(unsigned int guest_addr, const void* host_fn);

int test_ram_ptrs_run(void) {
    Node* n1 = (Node*)mock_psx_ram(0x100u);
    Node* n2 = (Node*)mock_psx_ram(0x200u);
    u8* buf = mock_psx_ram(0x300u);
    HandlerTable* ht = (HandlerTable*)mock_psx_ram(0x400u);
    PtrUnion* pu = (PtrUnion*)mock_psx_ram(0x500u);

    buf[0] = 0x11;
    buf[1] = 0x22;
    buf[2] = 0x33;

    n1->next = n2;
    n1->payload = buf;
    n1->value = 7u;

    n2->next = 0;
    n2->payload = buf + 2;
    n2->value = 99u;

    if (n1->next->value != 99u) {
        return 1;
    }
    if (n1->payload[0] != 0x11 || n1->next->payload[0] != 0x33) {
        return 2;
    }
    /* Pointer field increment and compound add */
    n1->payload += 1;
    if (*n1->payload != 0x22) {
        return 3;
    }
    if (*n1->payload++ != 0x22 || *n1->payload != 0x33) {
        return 4;
    }
    /* NULL <-> 0 preservation */
    if (n2->next != (Node*)0) {
        return 5;
    }

    /* Union pointer fields */
    pu->bytes = buf;
    if (pu->bytes[1] != 0x22) {
        return 6;
    }

    /* Function pointer array field + multi-declarator pointer fields */
    mock_psx_register_fn(0x80100100u, (const void*)sample_cb_1);
    mock_psx_register_fn(0x80100200u, (const void*)sample_cb_2);
    ht->steps[0] = sample_cb_1;
    ht->steps[1] = sample_cb_2;
    ht->a = buf;
    ht->b = buf + 2;
    g_CbHits = 0;
    ht->steps[0]();
    ht->steps[1]();
    if (g_CbHits != 30) {
        return 7;
    }
    if (ht->a[0] != 0x11 || ht->b[0] != 0x33) {
        return 8;
    }
    return 0;
}
