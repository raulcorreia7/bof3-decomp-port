#pragma once

#include <cstddef>

namespace bof3 {
class OverlayRegistry;

bool InstallCallRedirect(OverlayRegistry& registry, void (*on_exit)(int status, const char* what));

std::size_t LowReadSites();

}
