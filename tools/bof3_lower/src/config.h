#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace bof3 {

struct TypeOverrideRule {
    std::string record;  // Struct/union tag or typedef name (optional if typedef_name/symbol set)
    std::string field;  // Field name inside record (empty => applies to whole record)
    std::string typedef_name;
    std::string symbol;
    std::string action;  // "host_only", "keep_pointer", "psx_ptr", "replace_type"
    std::string type;  // Replacement C type for "replace_type"
    std::string file;  // Optional path suffix filter
    std::string reason;
    int line = 0;
    size_t match_count = 0;
};

struct NullGuardRule {
    std::string function;  // Target function name
    std::string expr;  // Variable/member/expression pattern to guard
    std::string kind;  // "deref", "member", "call_arg", "early_return" (default: "deref")
    std::string fallback;  // Fallback C expression (default: "0")
    std::string action;  // "low_read", "zero_read", "early_return" (default: "low_read")
    std::string file;  // Optional path suffix filter
    std::string reason;
    int line = 0;
    size_t match_count = 0;
};

struct AsanGuardRule {
    std::string function;  // Target function name
    std::string kind;  // "no_sanitize_address" (default) or "pad_stack_var"
    std::string var;  // Stack variable name for "pad_stack_var"
    uint32_t pad_bytes = 4;
    std::string file;  // Optional path suffix filter
    std::string reason;
    int line = 0;
    size_t match_count = 0;
};

struct LowerConfig {
    std::vector<TypeOverrideRule> type_overrides;
    std::vector<NullGuardRule> null_guards;
    std::vector<AsanGuardRule> asan_guards;
    std::unordered_map<std::string, uint32_t> symbol_addresses;
};

// Parse bof3_lower.toml into `out`. Returns false and populates `error` on failure.
bool ParseLowerConfigToml(const std::string& path, LowerConfig& out, std::string& error);

// Parse a simple symbol map (lines of `name = 0x80xxxxxx` or `name 0x80xxxxxx`).
bool ParseSymbolMap(const std::string& path, std::unordered_map<std::string, uint32_t>& out,
                    std::string& error);

// Check whether a rule's optional `file` suffix matches the given input path.
bool RuleAppliesToFile(const std::string& rule_file, const std::string& input_path);

}  // namespace bof3
