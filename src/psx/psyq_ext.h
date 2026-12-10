#pragma once

#include <cstdint>
#include <span>

namespace psx
{
struct StubHit
{
    const char* name;
    std::uint64_t calls;
};

void Stub(const char* name);
void ReportStubs();
void ResetStubs() noexcept;
void SetPalVideoMode(bool pal);

std::span<const StubHit> StubHits();

}
