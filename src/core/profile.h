#pragma once

#if defined(BOF3_ENABLE_TRACY)
#include <tracy/Tracy.hpp>
#define BOF3_ZONE_SCOPED() ZoneScoped
#define BOF3_ZONE_SCOPED_N(name) ZoneScopedN(name)
#define BOF3_FRAME_MARK() FrameMark
#else
#define BOF3_ZONE_SCOPED() ((void)0)
#define BOF3_ZONE_SCOPED_N(name) ((void)0)
#define BOF3_FRAME_MARK() ((void)0)
#endif
