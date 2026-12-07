#pragma once

#include <span>

namespace bof3 {
struct StubHit {
    const char* name;
    unsigned long calls;
};

void Stub(const char* name);
void ReportStubs();

std::span<const StubHit> StubHits();

}
