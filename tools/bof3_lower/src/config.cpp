#include "config.h"

#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace bof3 {

namespace {

std::string Trim(std::string_view sv) {
    size_t start = 0;
    while (start < sv.size() && std::isspace(static_cast<unsigned char>(sv[start]))) {
        ++start;
    }
    size_t end = sv.size();
    while (end > start && std::isspace(static_cast<unsigned char>(sv[end - 1]))) {
        --end;
    }
    return std::string(sv.substr(start, end - start));
}

std::string StripComment(const std::string& line) {
    bool in_double = false;
    bool in_single = false;
    for (size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (c == '\\' && in_double && i + 1 < line.size()) {
            ++i;
            continue;
        }
        if (c == '"' && !in_single) {
            in_double = !in_double;
        } else if (c == '\'' && !in_double) {
            in_single = !in_single;
        } else if (c == '#' && !in_double && !in_single) {
            return line.substr(0, i);
        }
    }
    return line;
}

bool ParseStringValue(const std::string& raw, std::string& out, std::string& error) {
    if (raw.size() >= 2 && raw.front() == '"' && raw.back() == '"') {
        std::string result;
        result.reserve(raw.size() - 2);
        for (size_t i = 1; i + 1 < raw.size(); ++i) {
            if (raw[i] == '\\' && i + 2 < raw.size()) {
                ++i;
                switch (raw[i]) {
                    case 'n':
                        result.push_back('\n');
                        break;
                    case 't':
                        result.push_back('\t');
                        break;
                    case 'r':
                        result.push_back('\r');
                        break;
                    case '"':
                        result.push_back('"');
                        break;
                    case '\\':
                        result.push_back('\\');
                        break;
                    default:
                        result.push_back(raw[i]);
                        break;
                }
            } else {
                result.push_back(raw[i]);
            }
        }
        out = std::move(result);
        return true;
    }
    if (raw.size() >= 2 && raw.front() == '\'' && raw.back() == '\'') {
        out = raw.substr(1, raw.size() - 2);
        return true;
    }
    error = "expected quoted string, got: " + raw;
    return false;
}

bool ParseU32Value(const std::string& raw, uint32_t& out, std::string& error) {
    std::string cleaned;
    cleaned.reserve(raw.size());
    for (char c : raw) {
        if (c != '_') {
            cleaned.push_back(c);
        }
    }
    if (cleaned.empty()) {
        error = "empty integer literal";
        return false;
    }
    char* end = nullptr;
    unsigned long long val = std::strtoull(cleaned.c_str(), &end, 0);
    if (end == cleaned.c_str() || *end != '\0' || val > 0xFFFFFFFFULL) {
        error = "invalid uint32 integer: " + raw;
        return false;
    }
    out = static_cast<uint32_t>(val);
    return true;
}

enum class SectionKind {
    None,
    TypeOverride,
    NullGuard,
    AsanGuard,
    Symbols,
};

}  // namespace

bool ParseLowerConfigToml(const std::string& path, LowerConfig& out, std::string& error) {
    std::ifstream in(path);
    if (!in) {
        error = "failed to open config file: " + path;
        return false;
    }

    SectionKind section = SectionKind::None;
    std::string raw_line;
    int line_no = 0;
    while (std::getline(in, raw_line)) {
        ++line_no;
        std::string line = Trim(StripComment(raw_line));
        if (line.empty()) {
            continue;
        }

        if (line.size() >= 4 && line.substr(0, 2) == "[[" && line.substr(line.size() - 2) == "]]") {
            std::string name = Trim(line.substr(2, line.size() - 4));
            if (name == "type_override") {
                section = SectionKind::TypeOverride;
                TypeOverrideRule rule;
                rule.line = line_no;
                out.type_overrides.push_back(std::move(rule));
            } else if (name == "null_guard") {
                section = SectionKind::NullGuard;
                NullGuardRule rule;
                rule.kind = "deref";
                rule.action = "low_read";
                rule.fallback = "0";
                rule.line = line_no;
                out.null_guards.push_back(std::move(rule));
            } else if (name == "asan_guard") {
                section = SectionKind::AsanGuard;
                AsanGuardRule rule;
                rule.kind = "no_sanitize_address";
                rule.line = line_no;
                out.asan_guards.push_back(std::move(rule));
            } else {
                error =
                    path + ":" + std::to_string(line_no) + ": unknown array table [[" + name + "]]";
                return false;
            }
            continue;
        }

        if (line.size() >= 2 && line.front() == '[' && line.back() == ']') {
            std::string name = Trim(line.substr(1, line.size() - 2));
            if (name == "symbols") {
                section = SectionKind::Symbols;
            } else {
                error = path + ":" + std::to_string(line_no) + ": unknown table [" + name + "]";
                return false;
            }
            continue;
        }

        size_t eq = line.find('=');
        if (eq == std::string::npos) {
            error = path + ":" + std::to_string(line_no) + ": expected key = value";
            return false;
        }
        std::string key = Trim(line.substr(0, eq));
        std::string val = Trim(line.substr(eq + 1));

        std::string parse_err;
        if (section == SectionKind::TypeOverride) {
            auto& r = out.type_overrides.back();
            std::string s;
            if (!ParseStringValue(val, s, parse_err)) {
                error = path + ":" + std::to_string(line_no) + ": " + parse_err;
                return false;
            }
            if (key == "record" || key == "struct") {
                r.record = s;
            } else if (key == "field") {
                r.field = s;
            } else if (key == "typedef") {
                r.typedef_name = s;
            } else if (key == "symbol") {
                r.symbol = s;
            } else if (key == "action") {
                r.action = s;
            } else if (key == "type") {
                r.type = s;
            } else if (key == "file") {
                r.file = s;
            } else if (key == "reason") {
                r.reason = s;
            } else {
                error = path + ":" + std::to_string(line_no) +
                        ": unknown [[type_override]] key: " + key;
                return false;
            }
        } else if (section == SectionKind::NullGuard) {
            auto& r = out.null_guards.back();
            std::string s;
            if (!ParseStringValue(val, s, parse_err)) {
                error = path + ":" + std::to_string(line_no) + ": " + parse_err;
                return false;
            }
            if (key == "function") {
                r.function = s;
            } else if (key == "expr") {
                r.expr = s;
            } else if (key == "kind") {
                r.kind = s;
            } else if (key == "fallback") {
                r.fallback = s;
            } else if (key == "action") {
                r.action = s;
            } else if (key == "file") {
                r.file = s;
            } else if (key == "reason") {
                r.reason = s;
            } else {
                error =
                    path + ":" + std::to_string(line_no) + ": unknown [[null_guard]] key: " + key;
                return false;
            }
        } else if (section == SectionKind::AsanGuard) {
            auto& r = out.asan_guards.back();
            if (key == "pad_bytes") {
                if (!ParseU32Value(val, r.pad_bytes, parse_err)) {
                    error = path + ":" + std::to_string(line_no) + ": " + parse_err;
                    return false;
                }
            } else {
                std::string s;
                if (!ParseStringValue(val, s, parse_err)) {
                    error = path + ":" + std::to_string(line_no) + ": " + parse_err;
                    return false;
                }
                if (key == "function") {
                    r.function = s;
                } else if (key == "kind") {
                    r.kind = s;
                } else if (key == "var") {
                    r.var = s;
                } else if (key == "file") {
                    r.file = s;
                } else if (key == "reason") {
                    r.reason = s;
                } else {
                    error = path + ":" + std::to_string(line_no) +
                            ": unknown [[asan_guard]] key: " + key;
                    return false;
                }
            }
        } else if (section == SectionKind::Symbols) {
            uint32_t addr = 0;
            if (!ParseU32Value(val, addr, parse_err)) {
                error = path + ":" + std::to_string(line_no) + ": " + parse_err;
                return false;
            }
            out.symbol_addresses[key] = addr;
        } else {
            error = path + ":" + std::to_string(line_no) + ": key outside section: " + key;
            return false;
        }
    }

    // Validate required fields for each parsed rule.
    for (const auto& r : out.type_overrides) {
        if (r.record.empty() && r.typedef_name.empty() && r.symbol.empty()) {
            error = path + ":" + std::to_string(r.line) +
                    ": [[type_override]] requires record, typedef, or symbol";
            return false;
        }
        if (r.action.empty()) {
            error = path + ":" + std::to_string(r.line) + ": [[type_override]] requires action";
            return false;
        }
        if (r.action == "replace_type" && r.type.empty()) {
            error = path + ":" + std::to_string(r.line) +
                    ": [[type_override]] with action = \"replace_type\" requires type";
            return false;
        }
    }
    for (const auto& r : out.null_guards) {
        if (r.function.empty() || r.expr.empty()) {
            error =
                path + ":" + std::to_string(r.line) + ": [[null_guard]] requires function and expr";
            return false;
        }
    }
    for (const auto& r : out.asan_guards) {
        if (r.function.empty()) {
            error = path + ":" + std::to_string(r.line) + ": [[asan_guard]] requires function";
            return false;
        }
    }

    return true;
}

bool ParseSymbolMap(const std::string& path, std::unordered_map<std::string, uint32_t>& out,
                    std::string& error) {
    std::ifstream in(path);
    if (!in) {
        error = "failed to open symbol map: " + path;
        return false;
    }

    std::string raw_line;
    int line_no = 0;
    while (std::getline(in, raw_line)) {
        ++line_no;
        std::string line = Trim(StripComment(raw_line));
        if (line.empty() || line.front() == '[') {
            continue;
        }
        std::string name;
        std::string addr_str;
        size_t eq = line.find('=');
        if (eq != std::string::npos) {
            name = Trim(line.substr(0, eq));
            addr_str = Trim(line.substr(eq + 1));
        } else {
            std::istringstream iss(line);
            iss >> name >> addr_str;
        }
        if (name.empty() || addr_str.empty()) {
            error = path + ":" + std::to_string(line_no) + ": malformed symbol entry";
            return false;
        }
        uint32_t addr = 0;
        std::string parse_err;
        if (!ParseU32Value(addr_str, addr, parse_err)) {
            error = path + ":" + std::to_string(line_no) + ": " + parse_err;
            return false;
        }
        out[name] = addr;
    }
    return true;
}

bool RuleAppliesToFile(const std::string& rule_file, const std::string& input_path) {
    if (rule_file.empty()) {
        return true;
    }
    if (input_path.size() < rule_file.size()) {
        return false;
    }
    size_t pos = input_path.size() - rule_file.size();
    if (input_path.compare(pos, rule_file.size(), rule_file) != 0) {
        return false;
    }
    return pos == 0 || input_path[pos - 1] == '/' || input_path[pos - 1] == '\\';
}

}  // namespace bof3
