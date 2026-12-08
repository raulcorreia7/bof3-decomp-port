#pragma once

#include <cstdint>
#include <span>

namespace bof3
{
struct StubHit
{
    const char* name;
    std::uint64_t calls;
};

void Stub(const char* name);
void ReportStubs();

std::span<const StubHit> StubHits();

}
