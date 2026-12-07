#include "game/interface.h"

#include <stddef.h>

int CheckGameInterfaceFromC(void);

int CheckGameInterfaceFromC(void) {
    const bof3_game_api_t* api = bof3_game_api();
    if (api == NULL) {
        return 0;
    }
    return api->abi_version == BOF3_GAME_API_VERSION && api->version_id != NULL &&
           api->serial != NULL && api->boot_exe != NULL && api->entry != NULL;
}
