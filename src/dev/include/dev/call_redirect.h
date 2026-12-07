// What happens when game code reaches memory the port did not prepare:
//  - a call into a window whose image is not installed yet (the game loaded it since the
//    last Refresh): installs it and resumes, counted as a fallback hit;
//  - a call to a function with no native body, a jump into the middle of a function, a
//    call to code no image holds: one line naming the function, its address and the
//    caller, then exit status 3 (any other memory fault: exit status 4);
//  - a read or write through a low pointer (KUSEG, the null page): served from the KSEG0
//    mirror of RAM, as on the console, with every register as the instruction leaves it.
#pragma once

#include <cstddef>

namespace bof3 {

class OverlayRegistry;

// Installs the fault and trap handler. `on_exit` runs with the exit status and one line saying
// why before an unserved call or a fault ends the process.
bool InstallCallRedirect(OverlayRegistry& registry, void (*on_exit)(int status, const char* what));

// Host instructions that read through a low pointer so far.
std::size_t LowReadSites();

// Calls that reached an image before Refresh had installed it.
std::size_t FallbackHits();

}  // namespace bof3
