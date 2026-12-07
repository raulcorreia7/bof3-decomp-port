#pragma once

namespace bof3 {
bool StartGame(void (*entry)());

bool ResumeGame();

void YieldAtVSync();

}
