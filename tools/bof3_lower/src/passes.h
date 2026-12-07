#pragma once

#include "config.h"
#include "patcher.h"

#include <clang/AST/ASTContext.h>
#include <clang/Basic/LangOptions.h>
#include <clang/Basic/SourceManager.h>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace bof3 {

struct LowerOptions {
    std::string input_path;
    std::string output_path;
    std::string config_path;
    std::string overlay_id;
    std::string overlay_dir;
    std::string emit_globals_path;
    std::string symbols_path;
    std::string resource_dir;
    bool require_all_rules = false;
    bool verbose = false;
};

struct LoweredFieldInfo {
    clang::QualType original_type;
    clang::QualType elem_ptr_type;
    bool is_array = false;
    bool is_fn_ptr = false;
    std::string lowered_ptr_type_str;
};

struct StrippedGlobal {
    std::string sym_name;
    std::string orig_name;
    std::string macro_def;
    uint32_t address = 0;
    bool has_explicit_addr = false;
};

struct LowerStats {
    size_t lp64_rewrites = 0;
    size_t ptr_field_decls = 0;
    size_t ptr_field_reads = 0;
    size_t ptr_field_writes = 0;
    size_t self_sp_rewrites = 0;
    size_t int_ptr_casts = 0;
    size_t unaligned_reads = 0;
    size_t unaligned_writes = 0;
    size_t indirect_calls = 0;
    size_t overlay_prefixes = 0;
    size_t stripped_globals = 0;
    size_t type_overrides = 0;
    size_t null_guards = 0;
    size_t asan_guards = 0;
};

struct LoweringContext {
    clang::ASTContext& ast;
    const clang::SourceManager& sm;
    const clang::LangOptions& lang_opts;
    SpanPatcher& patcher;
    LowerConfig& config;
    const LowerOptions& opts;

    // Populated by Pass 2 & Pass 3 (pass_types.cpp).
    std::unordered_set<const clang::TagDecl*> host_only_records;
    std::unordered_map<const clang::FieldDecl*, LoweredFieldInfo> lowered_ptr_fields;
    std::unordered_map<const clang::VarDecl*, LoweredFieldInfo> lowered_ptr_globals;
    std::unordered_set<std::string> defined_functions;
    std::unordered_set<std::string> defined_records;
    std::unordered_map<const clang::TagDecl*, std::vector<std::string>> record_names;

    // Populated by Pass 6 (pass_overlay.cpp).
    std::unordered_map<const clang::NamedDecl*, std::string> renamed_symbols;
    std::vector<StrippedGlobal> stripped_globals;
    size_t globals_include_offset = std::string::npos;

    LowerStats stats;
};

// Source-location and type-formatting helpers shared across passes.
bool IsInSystemOrRuntime(clang::SourceLocation loc, const clang::SourceManager& sm);
std::string GetPresumedFilename(clang::SourceLocation loc, const clang::SourceManager& sm);
std::optional<std::pair<size_t, size_t>> GetOffsetRange(clang::SourceRange range,
                                                        const clang::SourceManager& sm,
                                                        const clang::LangOptions& lang_opts);
std::optional<size_t> GetBeginOffset(clang::SourceLocation loc, const clang::SourceManager& sm);
std::optional<size_t> GetEndOffset(clang::SourceLocation loc, const clang::SourceManager& sm,
                                   const clang::LangOptions& lang_opts);
std::optional<size_t> FindSemicolonAfter(size_t offset, const std::string& source);

// Format a QualType as 64-bit safe C99 (replacing bare long/unsigned long with int32_t/uint32_t).
std::string FormatLoweredType(clang::QualType qt, const clang::ASTContext& ast);
// Format an array or scalar type for a psx_globals.h macro view:
//   scalar T -> (*(T*)bof3_host_ptr(addr))
//   array T[M][N] -> (*(T (*)[M][N])bof3_host_ptr(addr))
std::string FormatGlobalMacroView(clang::QualType qt, const clang::ASTContext& ast,
                                  const std::string& addr_expr);

// Pass 2 & Pass 3a & Pass 4a: LP64 long/u_long lowering, RAM-struct pointer fields,
// g_Self declaration lowering, and [[type_override]] rules.
void RunTypeLoweringPass(LoweringContext& ctx);

// Pass 6a/6b & [[asan_guard]]: overlay prefixing (collect renames + rewrite decls),
// RAM-backed non-const global/static stripping & psx_globals.h data collection,
// and BOF3_NO_ASAN function annotations.
void RunOverlayAndGlobalsPass(LoweringContext& ctx);

// Pass 3b, 4b, 5, 6c & [[null_guard]]: expression lowering (pointer field reads/writes,
// g_Self / SP_REF, int<->ptr casts, unaligned loads/stores/compound assigns,
// indirect function calls, overlay symbol reference renames, null guards).
void RunExprLoweringPass(LoweringContext& ctx);

}  // namespace bof3
