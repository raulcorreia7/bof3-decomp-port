#pragma once

// Provider headers for the PsyQ backend. With psx/psyq/_backend.h this is the only
// port file that names the provider.
// IWYU pragma: begin_exports
#include "psx/psyq/_backend.h"

#include <psyz/audio.h>
#include <psyz/input.h>
#include <psyz/overlay.h>
#include <psyz/overlay_sdl3.h>
#include <psyz/overlay_sdl3_gpu.h>
#include <psyz/spu.h>
#include <psyz/system.h>
#include <psyz/video.h>
// IWYU pragma: end_exports
