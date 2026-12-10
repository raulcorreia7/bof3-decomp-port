#pragma once

#include <cstdint>

namespace psx
{
struct ExecHeader
{
    std::uint32_t key[2];
    std::uint32_t text;
    std::uint32_t data;
    std::uint32_t pc0;
    std::uint32_t gp0;
    std::uint32_t t_addr;
    std::uint32_t t_size;
    std::uint32_t d_addr;
    std::uint32_t d_size;
    std::uint32_t b_addr;
    std::uint32_t b_size;
};

using ProgramRunner = std::int32_t (*)(const ExecHeader& header);

void SetProgramRunner(ProgramRunner runner);

bool StartGame(void (*entry)());

void ShutdownKernel();

bool ResumeGame();

void YieldAtVSync();
void YieldOneVBlank();

[[nodiscard]] bool IsInGameFiber() noexcept;

[[nodiscard]] int ActiveThreadIndex();

}
