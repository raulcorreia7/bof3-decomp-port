#pragma once

#include <cstdint>

namespace psx
{

class IEventSink
{
public:
    virtual ~IEventSink() = default;
    virtual void Raise(std::uint32_t desc, std::uint32_t spec) = 0;
};

} // namespace psx
