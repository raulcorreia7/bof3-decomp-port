#pragma once

#include "app/overlay_registry.h"
#include "game/images.h"

#include <cstdint>
#include <memory>
#include <span>

namespace bof3
{
class DiscSource;

struct Pads
{
    std::uint16_t port1 = 0;
};

struct Frame
{
    long number;
    bool running;
};

class Machine
{
public:
    using ExitFn = void (*)(int status, const char* why);

    static std::unique_ptr<Machine> Boot(DiscSource& disc, ExitFn on_exit);

    Machine(const Machine&) = delete;
    Machine& operator=(const Machine&) = delete;
    ~Machine() = default;

    Frame RunFrame(const Pads& pads);

    [[nodiscard]] static bool Read(std::uint32_t address, std::span<std::uint8_t> out);
    static bool Write(std::uint32_t address, std::span<const std::uint8_t> in);

    [[nodiscard]] static std::span<const ProgramImage> Functions();

    [[nodiscard]] const OverlayRegistry& Images() const { return m_overlays; }

private:
    Machine();

    OverlayRegistry m_overlays;
    long m_frame = 0;
    bool m_running = true;
};

}
