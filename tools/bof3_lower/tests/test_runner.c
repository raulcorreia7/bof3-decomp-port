/* Executes all lowered 64-bit C99 unit tests under ASan/UBSan against mock_runtime.c. */
#include "bof3_lower_runtime.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

extern void mock_psx_reset(void);
extern uint8_t* mock_psx_ram(uint32_t offset);
extern uint8_t* mock_psx_low_ram(uint32_t offset);
extern void mock_psx_register_fn(uint32_t guest_addr, const void* host_fn);

/* Defined by lowered test_lp64.c */
extern int test_lp64_run(void);
/* Defined by lowered test_ram_ptrs.c */
extern int test_ram_ptrs_run(void);
/* Defined by lowered test_self_sp.c (uses g_Self) */
bof3_psx_ptr_t g_Self = 0u;
extern int test_self_sp_run(void);
/* Defined by lowered test_unaligned.c */
extern int test_unaligned_run(void);
/* Defined by lowered test_overlay.c */
extern void ov_test_ov__Ov_RunEntry(void (*external_cb)(void));
/* Defined by lowered test_rules.c */
extern uint32_t Rule_NullDeref(uint32_t* ptr);
extern uint16_t Rule_NullOffsetDeref(uint8_t* a2);
extern uint16_t Rule_NullMember(void* actor);
extern uint16_t Rule_ZeroFallback(uint16_t* p);
extern int test_rules_host_sizes(void);

static int g_ExternalCbCalls = 0;

int Resident_Helper(int x) {
    return x * 10;
}

static void External_OverlayCallback(void) {
    g_ExternalCbCalls++;
}

static int run_overlay_checks(void) {
    mock_psx_reset();
    g_ExternalCbCalls = 0;
    mock_psx_register_fn(0x80180000u, (const void*)(uintptr_t)External_OverlayCallback);

    /* Counter at 0x80140100, Table at 0x80140200 in mock PS1 RAM. */
    bof3_write_u32(bof3_host_ptr(0x80140100u), 100u);
    ov_test_ov__Ov_RunEntry(External_OverlayCallback);

    /* Expected: 100 + 3 (StepA) + 5 (StepB) + 20 (Resident_Helper(2)) = 128. */
    uint32_t counter = bof3_read_u32(bof3_host_ptr(0x80140100u));
    uint32_t tbl_sz = bof3_read_u32(bof3_host_ptr(0x80140200u));
    if (counter != 128u) {
        fprintf(stderr, "overlay counter mismatch: got %u, expected 128\n", counter);
        return 1;
    }
    /* sizeof(s_OvTable) == 4 * 4 == 16 preserved via (*(u32 (*)[4])bof3_host_ptr(...))! */
    if (tbl_sz != 16u) {
        fprintf(stderr, "overlay sizeof(s_OvTable) mismatch: got %u, expected 16\n", tbl_sz);
        return 2;
    }
    if (g_ExternalCbCalls != 1) {
        fprintf(stderr, "overlay indirect callback calls mismatch: %d\n", g_ExternalCbCalls);
        return 3;
    }
    return 0;
}

static int run_rules_checks(void) {
    mock_psx_reset();
    if (test_rules_host_sizes() != 0) {
        return 1;
    }
    /* Seed PS1 low RAM at 0x0, 0x4 (FakeActor.facing), and 0x32. */
    bof3_write_u32(mock_psx_low_ram(0x00u), 0x13572468u);
    bof3_write_u16(mock_psx_low_ram(0x04u), 0x0007u);
    bof3_write_u16(mock_psx_low_ram(0x32u), 0xBEEFu);

    if (Rule_NullDeref(NULL) != 0x13572468u) {
        return 2;
    }
    if (Rule_NullOffsetDeref(NULL) != 0xBEEFu) {
        return 3;
    }
    if (Rule_NullMember(NULL) != 0x0007u) {
        return 4;
    }
    if (Rule_ZeroFallback(NULL) != 42u) {
        return 5;
    }
    return 0;
}

int main(void) {
    int rc = 0;

    mock_psx_reset();
    if ((rc = test_lp64_run()) != 0) {
        fprintf(stderr, "FAIL test_lp64: %d\n", rc);
        return 1;
    }
    printf("PASS test_lp64\n");

    mock_psx_reset();
    if ((rc = test_ram_ptrs_run()) != 0) {
        fprintf(stderr, "FAIL test_ram_ptrs: %d\n", rc);
        return 1;
    }
    printf("PASS test_ram_ptrs\n");

    mock_psx_reset();
    if ((rc = test_self_sp_run()) != 0) {
        fprintf(stderr, "FAIL test_self_sp: %d\n", rc);
        return 1;
    }
    printf("PASS test_self_sp\n");

    mock_psx_reset();
    if ((rc = test_unaligned_run()) != 0) {
        fprintf(stderr, "FAIL test_unaligned: %d\n", rc);
        return 1;
    }
    printf("PASS test_unaligned\n");

    if ((rc = run_overlay_checks()) != 0) {
        fprintf(stderr, "FAIL test_overlay: %d\n", rc);
        return 1;
    }
    printf("PASS test_overlay\n");

    if ((rc = run_rules_checks()) != 0) {
        fprintf(stderr, "FAIL test_rules: %d\n", rc);
        return 1;
    }
    printf("PASS test_rules\n");

    return 0;
}
