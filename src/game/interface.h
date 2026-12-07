#ifndef BOF3_GAME_INTERFACE_H
#define BOF3_GAME_INTERFACE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
#endif

#define BOF3_GAME_API_VERSION 1u

    typedef struct bof3_game_api_s
    {
        uint32_t abi_version;
        const char* version_id;
        const char* serial;
        const char* region;
        const char* boot_exe;
        const char* exe_image_name;
        const char* logo_image_name;
        const char* logo_movie_path;
        uint32_t logo_movie_sectors;
        int is_pal;
        const uint32_t* emi_slot_lbas;
        size_t emi_slot_count;
        uint32_t* bss_begin;
        uint32_t* bss_end;
        void (*entry)(void);
        volatile uint32_t* emi_bytes_left;
        volatile uint32_t* emi_load_arg;
        volatile uint32_t* emi_first_word;
        uint32_t* emi_step;
        uint32_t* emi_entry_types;
        void (*emi_load_to_ram)(void);
        void (*emi_load_compressed)(void);
    } bof3_game_api_t;

    const bof3_game_api_t* bof3_game_api(void);

#ifdef __cplusplus
}

// NOLINTEND(readability-identifier-naming)

namespace bof3
{
using GameInterface = bof3_game_api_t;
}
#endif

#endif
