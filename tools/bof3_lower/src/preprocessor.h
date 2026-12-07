#pragma once

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace bof3 {

struct PreprocessedUnit {
    std::string code;
    // Byte ranges in `code` belonging to host system headers (/usr/...) or the runtime header,
    // plus preprocessor line-marker lines when stripped at emission time.
    std::vector<std::pair<size_t, size_t>> system_ranges;
};

// Preprocess `input_path` in-process using Clang with `-target i686-pc-linux-gnu`
// so all PS1 ASSERT_SIZE / ASSERT_OFFSET constraints hold during AST analysis.
bool PreprocessForI686(const std::string& input_path,
                       const std::vector<std::string>& extra_clang_args,
                       const std::string& resource_dir, PreprocessedUnit& out, std::string& error);

// Check whether a presumed filename belongs to a host system or runtime header
// (not game or PsyQ code).
bool IsSystemOrRuntimeFile(const std::string& filename);

}  // namespace bof3
