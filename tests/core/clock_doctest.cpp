#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "core/clock.h"

#include <doctest/doctest.h>

TEST_CASE("Regional simulation rates are exact rational values")
{
    const auto ntsc = core::TickRateFor(core::VideoStandard::Ntsc);
    const auto pal = core::TickRateFor(core::VideoStandard::Pal);
    CHECK(ntsc.num == 29913);
    CHECK(ntsc.den == 500);
    CHECK(pal.num == 50);
    CHECK(pal.den == 1);
}

TEST_CASE("Paused clock only steps when requested")
{
    core::FrameClock clock(core::VideoStandard::Pal);
    clock.SetPaused(true);
    const auto paused = clock.Advance(core::FrameClock::kNsPerSecond);
    CHECK_UNARY(paused.vblanks == 0U);
    clock.RequestSingleStep();
    const auto stepped = clock.Advance(0);
    CHECK_UNARY(stepped.vblanks == 1U);
    const auto idle = clock.Advance(0);
    CHECK_UNARY(idle.vblanks == 0U);
}
