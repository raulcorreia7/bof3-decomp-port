#ifndef BOF3_LOWER_RUNTIME_H
#define BOF3_LOWER_RUNTIME_H

#include <stddef.h>
#include <stdint.h>

#if defined(__cplusplus)
extern "C" {
#endif

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 199901L
#define BOF3_INLINE static inline
#elif defined(__GNUC__) || defined(__clang__)
#define BOF3_INLINE static __inline__
#elif defined(_MSC_VER)
#define BOF3_INLINE static __inline
#else
#define BOF3_INLINE static
#endif

#if defined(__clang__) || defined(__GNUC__)
#define BOF3_NO_ASAN __attribute__((no_sanitize("address")))
#else
#define BOF3_NO_ASAN
#endif

#if defined(__has_builtin)
#if __has_builtin(__builtin_memcpy)
#define BOF3_MEMCPY(dst, src, n) __builtin_memcpy((dst), (src), (n))
#endif
#endif

#ifndef BOF3_MEMCPY
#include <string.h>
#define BOF3_MEMCPY(dst, src, n) memcpy((dst), (src), (n))
#endif

/* 32-bit PS1 guest address stored inside RAM-layout structs and unions. */
typedef uint32_t bof3_psx_ptr_t;

/* Core guest <-> host address translation (0 <-> NULL; includes scratchpad 0x1F800000..0x3FF). */
void* bof3_host_ptr(uint32_t address);
uint32_t bof3_guest_addr(const void* host);
const void* bof3_resolve_fn(uint32_t address);

/* Safe pointer adjustment for retail null-pointer / low-RAM reads without fault handlers.
 * On PS1, physical 0x00000000 + offset mirrors KSEG0 0x80000000 + offset, while
 * bof3_host_ptr(0u) strictly preserves 0 <-> NULL. */
BOF3_INLINE const void* bof3_low_ptr(const void* base, uint32_t offset) {
    if (base == NULL) {
        return bof3_host_ptr(0x80000000u + offset);
    }
    return (const void*)((const uint8_t*)base + offset);
}

/* UBSan-clean unaligned load helpers. */
BOF3_INLINE uint16_t bof3_read_u16(const void* ptr) {
    uint16_t value = 0;
    BOF3_MEMCPY(&value, ptr, sizeof(value));
    return value;
}

BOF3_INLINE int16_t bof3_read_s16(const void* ptr) {
    int16_t value = 0;
    BOF3_MEMCPY(&value, ptr, sizeof(value));
    return value;
}

BOF3_INLINE uint32_t bof3_read_u32(const void* ptr) {
    uint32_t value = 0;
    BOF3_MEMCPY(&value, ptr, sizeof(value));
    return value;
}

BOF3_INLINE int32_t bof3_read_s32(const void* ptr) {
    int32_t value = 0;
    BOF3_MEMCPY(&value, ptr, sizeof(value));
    return value;
}

/* UBSan-clean unaligned store helpers (return the written value for chained assignments). */
BOF3_INLINE uint16_t bof3_write_u16(void* ptr, uint16_t value) {
    BOF3_MEMCPY(ptr, &value, sizeof(value));
    return value;
}

BOF3_INLINE int16_t bof3_write_s16(void* ptr, int16_t value) {
    BOF3_MEMCPY(ptr, &value, sizeof(value));
    return value;
}

BOF3_INLINE uint32_t bof3_write_u32(void* ptr, uint32_t value) {
    BOF3_MEMCPY(ptr, &value, sizeof(value));
    return value;
}

BOF3_INLINE int32_t bof3_write_s32(void* ptr, int32_t value) {
    BOF3_MEMCPY(ptr, &value, sizeof(value));
    return value;
}

/* UBSan-clean compound-assignment & inc/dec helpers (single evaluation of ptr and rhs). */
#define BOF3_DEFINE_COMPOUND_HELPERS(suffix, type, arith_type)                      \
    BOF3_INLINE type bof3_add_##suffix(void* ptr, type rhs) {                       \
        type cur = bof3_read_##suffix(ptr);                                         \
        return bof3_write_##suffix(ptr, (type)((arith_type)cur + (arith_type)rhs)); \
    }                                                                               \
    BOF3_INLINE type bof3_sub_##suffix(void* ptr, type rhs) {                       \
        type cur = bof3_read_##suffix(ptr);                                         \
        return bof3_write_##suffix(ptr, (type)((arith_type)cur - (arith_type)rhs)); \
    }                                                                               \
    BOF3_INLINE type bof3_mul_##suffix(void* ptr, type rhs) {                       \
        type cur = bof3_read_##suffix(ptr);                                         \
        return bof3_write_##suffix(ptr, (type)((arith_type)cur * (arith_type)rhs)); \
    }                                                                               \
    BOF3_INLINE type bof3_div_##suffix(void* ptr, type rhs) {                       \
        type cur = bof3_read_##suffix(ptr);                                         \
        return bof3_write_##suffix(ptr, (type)(cur / rhs));                         \
    }                                                                               \
    BOF3_INLINE type bof3_mod_##suffix(void* ptr, type rhs) {                       \
        type cur = bof3_read_##suffix(ptr);                                         \
        return bof3_write_##suffix(ptr, (type)(cur % rhs));                         \
    }                                                                               \
    BOF3_INLINE type bof3_and_##suffix(void* ptr, type rhs) {                       \
        type cur = bof3_read_##suffix(ptr);                                         \
        return bof3_write_##suffix(ptr, (type)((arith_type)cur & (arith_type)rhs)); \
    }                                                                               \
    BOF3_INLINE type bof3_or_##suffix(void* ptr, type rhs) {                        \
        type cur = bof3_read_##suffix(ptr);                                         \
        return bof3_write_##suffix(ptr, (type)((arith_type)cur | (arith_type)rhs)); \
    }                                                                               \
    BOF3_INLINE type bof3_xor_##suffix(void* ptr, type rhs) {                       \
        type cur = bof3_read_##suffix(ptr);                                         \
        return bof3_write_##suffix(ptr, (type)((arith_type)cur ^ (arith_type)rhs)); \
    }                                                                               \
    BOF3_INLINE type bof3_shl_##suffix(void* ptr, unsigned int rhs) {               \
        type cur = bof3_read_##suffix(ptr);                                         \
        return bof3_write_##suffix(ptr, (type)((arith_type)cur << rhs));            \
    }                                                                               \
    BOF3_INLINE type bof3_shr_##suffix(void* ptr, unsigned int rhs) {               \
        type cur = bof3_read_##suffix(ptr);                                         \
        return bof3_write_##suffix(ptr, (type)(cur >> rhs));                        \
    }                                                                               \
    BOF3_INLINE type bof3_preinc_##suffix(void* ptr) {                              \
        type cur = bof3_read_##suffix(ptr);                                         \
        return bof3_write_##suffix(ptr, (type)((arith_type)cur + 1u));              \
    }                                                                               \
    BOF3_INLINE type bof3_postinc_##suffix(void* ptr) {                             \
        type cur = bof3_read_##suffix(ptr);                                         \
        bof3_write_##suffix(ptr, (type)((arith_type)cur + 1u));                     \
        return cur;                                                                 \
    }                                                                               \
    BOF3_INLINE type bof3_predec_##suffix(void* ptr) {                              \
        type cur = bof3_read_##suffix(ptr);                                         \
        return bof3_write_##suffix(ptr, (type)((arith_type)cur - 1u));              \
    }                                                                               \
    BOF3_INLINE type bof3_postdec_##suffix(void* ptr) {                             \
        type cur = bof3_read_##suffix(ptr);                                         \
        bof3_write_##suffix(ptr, (type)((arith_type)cur - 1u));                     \
        return cur;                                                                 \
    }

BOF3_DEFINE_COMPOUND_HELPERS(u16, uint16_t, uint32_t)
BOF3_DEFINE_COMPOUND_HELPERS(s16, int16_t, uint32_t)
BOF3_DEFINE_COMPOUND_HELPERS(u32, uint32_t, uint32_t)
BOF3_DEFINE_COMPOUND_HELPERS(s32, int32_t, uint32_t)

#undef BOF3_DEFINE_COMPOUND_HELPERS

#if defined(__cplusplus)
}
#endif

#endif /* BOF3_LOWER_RUNTIME_H */
