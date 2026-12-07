#pragma once

#include "passes.h"

#include <string>
#include <vector>

namespace bof3 {

struct LowerResult {
    std::string lowered_c;
    std::string globals_h;
    LowerStats stats;
};

// Run the full i686-parse -> AST-lower -> 64-bit-C99-emit pipeline on `opts.input_path`.
bool LowerTranslationUnit(const LowerOptions& opts,
                          const std::vector<std::string>& extra_clang_args, LowerConfig& config,
                          LowerResult& result, std::string& error);

}  // namespace bof3
