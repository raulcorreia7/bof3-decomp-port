#include "passes.h"
#include "preprocessor.h"

#include <cctype>
#include <clang/AST/RecursiveASTVisitor.h>
#include <clang/AST/TypeLoc.h>
#include <clang/Lex/Lexer.h>
#include <set>
#include <sstream>

namespace bof3 {

namespace {

// Replace bare `long` / `signed long` / `unsigned long` tokens in a Clang-printed C type
// without disturbing `long long`, `unsigned long long`, `long double`, or identifiers.
std::string RewriteLongTokensInType(const std::string& s) {
    struct Tok {
        std::string text;
        bool is_word = false;
    };

    std::vector<Tok> toks;
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (std::isalpha(c) || c == '_') {
            size_t j = i;
            while (j < s.size() &&
                   (std::isalnum(static_cast<unsigned char>(s[j])) || s[j] == '_')) {
                ++j;
            }
            toks.push_back({s.substr(i, j - i), true});
            i = j;
        } else {
            size_t j = i + 1;
            while (j < s.size()) {
                unsigned char d = static_cast<unsigned char>(s[j]);
                if (std::isalpha(d) || d == '_') {
                    break;
                }
                ++j;
            }
            toks.push_back({s.substr(i, j - i), false});
            i = j;
        }
    }

    // Collect indices of word tokens to inspect multi-word type specifiers.
    std::vector<size_t> word_idx;
    for (size_t k = 0; k < toks.size(); ++k) {
        if (toks[k].is_word) {
            word_idx.push_back(k);
        }
    }

    auto only_spaces_between = [&](size_t a, size_t b) {
        for (size_t k = a + 1; k < b; ++k) {
            for (char ch : toks[k].text) {
                if (!std::isspace(static_cast<unsigned char>(ch))) {
                    return false;
                }
            }
        }
        return true;
    };

    std::vector<bool> drop(toks.size(), false);
    for (size_t w = 0; w < word_idx.size(); ++w) {
        size_t k0 = word_idx[w];
        const std::string& t0 = toks[k0].text;

        // Check `unsigned long ...` or `signed long ...`
        if ((t0 == "unsigned" || t0 == "signed") && w + 1 < word_idx.size()) {
            size_t k1 = word_idx[w + 1];
            if (toks[k1].text == "long" && only_spaces_between(k0, k1)) {
                // Check if followed by `long` (long long -> leave alone!)
                if (w + 2 < word_idx.size() && toks[word_idx[w + 2]].text == "long" &&
                    only_spaces_between(k1, word_idx[w + 2])) {
                    w += 2;
                    continue;
                }
                toks[k0].text = (t0 == "unsigned") ? "uint32_t" : "int32_t";
                for (size_t d = k0 + 1; d <= k1; ++d) {
                    drop[d] = true;
                }
                ++w;
                // Optional trailing `int` (e.g. `unsigned long int`)
                if (w + 1 < word_idx.size() && toks[word_idx[w + 1]].text == "int" &&
                    only_spaces_between(k1, word_idx[w + 1])) {
                    size_t k2 = word_idx[w + 1];
                    for (size_t d = k1 + 1; d <= k2; ++d) {
                        drop[d] = true;
                    }
                    ++w;
                }
                continue;
            }
        }

        // Check bare `long`
        if (t0 == "long") {
            if (w + 1 < word_idx.size()) {
                size_t k1 = word_idx[w + 1];
                if ((toks[k1].text == "long" || toks[k1].text == "double") &&
                    only_spaces_between(k0, k1)) {
                    ++w;
                    continue;
                }
                if (toks[k1].text == "unsigned" && only_spaces_between(k0, k1)) {
                    toks[k0].text = "uint32_t";
                    for (size_t d = k0 + 1; d <= k1; ++d) {
                        drop[d] = true;
                    }
                    ++w;
                    continue;
                }
                if (toks[k1].text == "int" && only_spaces_between(k0, k1)) {
                    toks[k0].text = "int32_t";
                    for (size_t d = k0 + 1; d <= k1; ++d) {
                        drop[d] = true;
                    }
                    ++w;
                    continue;
                }
            }
            toks[k0].text = "int32_t";
        }
    }

    std::string out;
    out.reserve(s.size() + 16);
    for (size_t k = 0; k < toks.size(); ++k) {
        if (!drop[k]) {
            out.append(toks[k].text);
        }
    }
    return out;
}

std::string FormatDeclForType(clang::QualType qt, const clang::ASTContext& ast,
                              const std::string& name) {
    clang::PrintingPolicy policy(ast.getLangOpts());
    policy.SuppressTagKeyword = false;
    policy.Bool = false;
    std::string out;
    qt.getAsStringInternal(out, policy);
    // Use Clang's declarator formatting with a placeholder name when needed.
    std::string decl = name;
    qt.getAsStringInternal(decl, policy);
    return RewriteLongTokensInType(decl);
}

bool RecordMatchesName(const LoweringContext& ctx, const clang::RecordDecl* rd,
                       const std::string& target) {
    if (!rd || target.empty()) {
        return false;
    }
    if (rd->getNameAsString() == target) {
        return true;
    }
    if (const auto* td = rd->getTypedefNameForAnonDecl()) {
        if (td->getNameAsString() == target) {
            return true;
        }
    }
    auto it = ctx.record_names.find(rd->getCanonicalDecl());
    if (it != ctx.record_names.end()) {
        for (const auto& alias : it->second) {
            if (alias == target) {
                return true;
            }
        }
    }
    return false;
}

class TypeLoweringVisitor : public clang::RecursiveASTVisitor<TypeLoweringVisitor> {
public:
    explicit TypeLoweringVisitor(LoweringContext& ctx) : ctx_(ctx) {}

    bool shouldVisitImplicitCode() const { return false; }

    bool VisitTypedefDecl(clang::TypedefDecl* td) {
        if (!td || IsInSystemOrRuntime(td->getLocation(), ctx_.sm)) {
            return true;
        }

        // Record typedef aliases for structs/unions so [[type_override]] can match by typedef name.
        clang::QualType underlying = td->getUnderlyingType();
        if (const auto* rt = underlying->getAs<clang::RecordType>()) {
            if (const auto* rd = rt->getDecl()) {
                ctx_.record_names[rd->getCanonicalDecl()].push_back(td->getNameAsString());
            }
        }

        // Strip PsyQ's 32-bit `typedef unsigned int size_t;` and `typedef unsigned long wchar_t;`
        // because bof3_lower_runtime.h provides standard 64-bit <stddef.h>.
        std::string name = td->getNameAsString();
        if (name == "size_t" || name == "wchar_t") {
            auto begin = GetBeginOffset(td->getBeginLoc(), ctx_.sm);
            auto end = GetEndOffset(td->getEndLoc(), ctx_.sm, ctx_.lang_opts);
            if (begin && end) {
                auto semi = FindSemicolonAfter(*end, ctx_.patcher.Source());
                if (semi) {
                    ctx_.patcher.Replace(*begin, *semi + 1, "/* bof3_lower: host " + name + " */",
                                         /*priority=*/50);
                    return true;
                }
            }
        }

        // Check [[type_override]] targeting this typedef.
        for (auto& rule : ctx_.config.type_overrides) {
            if (!RuleAppliesToFile(rule.file, ctx_.opts.input_path)) {
                continue;
            }
            if (!rule.typedef_name.empty() && rule.typedef_name == name) {
                if (rule.action == "replace_type") {
                    auto begin = GetBeginOffset(td->getBeginLoc(), ctx_.sm);
                    auto end = GetEndOffset(td->getEndLoc(), ctx_.sm, ctx_.lang_opts);
                    if (begin && end) {
                        auto semi = FindSemicolonAfter(*end, ctx_.patcher.Source());
                        if (semi) {
                            ctx_.patcher.Replace(*begin, *semi + 1,
                                                 "typedef " + rule.type + " " + name + ";",
                                                 /*priority=*/60);
                            ++rule.match_count;
                            ++ctx_.stats.type_overrides;
                            return true;
                        }
                    }
                }
            }
        }

        return true;
    }

    bool VisitBuiltinTypeLoc(clang::BuiltinTypeLoc tl) {
        if (tl.isNull() || IsInSystemOrRuntime(tl.getBeginLoc(), ctx_.sm)) {
            return true;
        }
        const auto* bt = tl.getTypePtr();
        if (!bt) {
            return true;
        }
        std::string replacement;
        if (bt->getKind() == clang::BuiltinType::Long) {
            replacement = "int32_t";
        } else if (bt->getKind() == clang::BuiltinType::ULong) {
            replacement = "uint32_t";
        } else {
            return true;
        }

        auto range = GetOffsetRange(tl.getLocalSourceRange(), ctx_.sm, ctx_.lang_opts);
        if (!range) {
            return true;
        }
        if (seen_lp64_ranges_.insert(*range).second) {
            ctx_.patcher.Replace(range->first, range->second, replacement, /*priority=*/10);
            ++ctx_.stats.lp64_rewrites;
        }
        return true;
    }

    bool VisitVarDecl(clang::VarDecl* vd) {
        if (!vd || IsInSystemOrRuntime(vd->getLocation(), ctx_.sm)) {
            return true;
        }
        std::string name = vd->getNameAsString();

        // Check [[type_override]] targeting a variable symbol.
        for (auto& rule : ctx_.config.type_overrides) {
            if (!RuleAppliesToFile(rule.file, ctx_.opts.input_path)) {
                continue;
            }
            if (!rule.symbol.empty() && rule.symbol == name && rule.action == "replace_type") {
                auto begin = GetBeginOffset(vd->getBeginLoc(), ctx_.sm);
                auto end = GetEndOffset(vd->getEndLoc(), ctx_.sm, ctx_.lang_opts);
                if (begin && end) {
                    std::string storage;
                    if (vd->getStorageClass() == clang::SC_Extern) {
                        storage = "extern ";
                    } else if (vd->getStorageClass() == clang::SC_Static) {
                        storage = "static ";
                    }
                    ctx_.patcher.Replace(*begin, *end, storage + rule.type + " " + name,
                                         /*priority=*/55);
                    ++rule.match_count;
                    ++ctx_.stats.type_overrides;
                    return true;
                }
            }
        }

        // Pass 4a: lower `extern struct Self* [volatile] g_Self;` to `bof3_psx_ptr_t`.
        if (name == "g_Self" && vd->getType()->isPointerType()) {
            LoweredFieldInfo info;
            info.original_type = vd->getType();
            info.elem_ptr_type = vd->getType();
            info.is_array = false;
            info.is_fn_ptr = vd->getType()->isFunctionPointerType();
            info.lowered_ptr_type_str = FormatLoweredType(vd->getType(), ctx_.ast);
            ctx_.lowered_ptr_globals[vd->getCanonicalDecl()] = std::move(info);
            auto begin = GetBeginOffset(vd->getBeginLoc(), ctx_.sm);
            auto end = GetEndOffset(vd->getEndLoc(), ctx_.sm, ctx_.lang_opts);
            if (begin && end) {
                std::string repl;
                if (vd->getStorageClass() == clang::SC_Extern) {
                    repl += "extern ";
                } else if (vd->getStorageClass() == clang::SC_Static) {
                    repl += "static ";
                }
                if (vd->getType().isVolatileQualified()) {
                    repl += "volatile ";
                }
                repl += "bof3_psx_ptr_t g_Self";
                ctx_.patcher.Replace(*begin, *end, repl, /*priority=*/40);
                ++ctx_.stats.self_sp_rewrites;
            }
        }

        return true;
    }

    bool VisitRecordDecl(clang::RecordDecl* rd) {
        if (!rd || !rd->isCompleteDefinition()) {
            return true;
        }
        if (IsInSystemOrRuntime(rd->getLocation(), ctx_.sm)) {
            ctx_.host_only_records.insert(rd->getCanonicalDecl());
            return true;
        }

        if (!rd->getNameAsString().empty()) {
            ctx_.defined_records.insert(rd->getNameAsString());
        }
        if (const auto* td = rd->getTypedefNameForAnonDecl()) {
            ctx_.defined_records.insert(td->getNameAsString());
        }
        auto alias_it = ctx_.record_names.find(rd->getCanonicalDecl());
        if (alias_it != ctx_.record_names.end()) {
            for (const auto& a : alias_it->second) {
                ctx_.defined_records.insert(a);
            }
        }

        // Check if this record is excluded as host-only via [[type_override]].
        for (auto& rule : ctx_.config.type_overrides) {
            if (!RuleAppliesToFile(rule.file, ctx_.opts.input_path)) {
                continue;
            }
            if (!rule.record.empty() && rule.field.empty() && rule.action == "host_only" &&
                RecordMatchesName(ctx_, rd, rule.record)) {
                ctx_.host_only_records.insert(rd->getCanonicalDecl());
                ++rule.match_count;
                ++ctx_.stats.type_overrides;
                return true;
            }
        }

        // Group consecutive fields that share the same source begin location
        // (e.g. `P_TAG *head, *tail;` or `long a, *b;`).
        std::vector<std::vector<clang::FieldDecl*>> groups;
        for (clang::FieldDecl* fd : rd->fields()) {
            if (fd->isImplicit()) {
                continue;
            }
            auto f_begin = GetBeginOffset(fd->getBeginLoc(), ctx_.sm);
            if (!f_begin) {
                continue;
            }
            if (!groups.empty()) {
                auto prev_begin = GetBeginOffset(groups.back().front()->getBeginLoc(), ctx_.sm);
                if (prev_begin && *prev_begin == *f_begin) {
                    groups.back().push_back(fd);
                    continue;
                }
            }
            groups.push_back({fd});
        }

        for (const auto& group : groups) {
            ProcessFieldGroup(rd, group);
        }

        return true;
    }

private:
    void ProcessFieldGroup(clang::RecordDecl* rd, const std::vector<clang::FieldDecl*>& group) {
        struct FieldPlan {
            const clang::FieldDecl* fd = nullptr;
            bool rewritten = false;
            std::string decl_text;
        };

        std::vector<FieldPlan> plans;
        plans.reserve(group.size());
        bool any_rewritten = false;

        for (clang::FieldDecl* fd : group) {
            FieldPlan plan;
            plan.fd = fd;

            std::string field_name = fd->getNameAsString();
            bool keep_pointer = false;
            bool force_psx_ptr = false;
            std::string custom_type;

            for (auto& rule : ctx_.config.type_overrides) {
                if (!RuleAppliesToFile(rule.file, ctx_.opts.input_path)) {
                    continue;
                }
                if (!rule.record.empty() && !rule.field.empty() && rule.field == field_name &&
                    RecordMatchesName(ctx_, rd, rule.record)) {
                    if (rule.action == "keep_pointer") {
                        keep_pointer = true;
                        ++rule.match_count;
                        ++ctx_.stats.type_overrides;
                    } else if (rule.action == "psx_ptr") {
                        force_psx_ptr = true;
                        ++rule.match_count;
                        ++ctx_.stats.type_overrides;
                    } else if (rule.action == "replace_type") {
                        custom_type = rule.type;
                        ++rule.match_count;
                        ++ctx_.stats.type_overrides;
                    }
                }
            }

            if (!custom_type.empty()) {
                plan.rewritten = true;
                plan.decl_text = custom_type + " " + field_name;
                any_rewritten = true;
                plans.push_back(std::move(plan));
                continue;
            }

            // Peel ConstantArrayType dimensions to handle `Callback steps[8]` / `u8* ptrs[4][2]`.
            clang::QualType elem_ty = fd->getType();
            std::string dims;
            bool is_array = false;
            while (const auto* cat = ctx_.ast.getAsConstantArrayType(elem_ty)) {
                is_array = true;
                dims += "[" + std::to_string(cat->getSize().getZExtValue()) + "]";
                elem_ty = cat->getElementType();
            }

            bool should_lower = (!keep_pointer && elem_ty->isPointerType()) || force_psx_ptr;
            if (should_lower) {
                LoweredFieldInfo info;
                info.original_type = fd->getType();
                info.elem_ptr_type = elem_ty;
                info.is_array = is_array;
                info.is_fn_ptr = elem_ty->isFunctionPointerType();
                info.lowered_ptr_type_str = FormatLoweredType(elem_ty, ctx_.ast);
                ctx_.lowered_ptr_fields[fd->getCanonicalDecl()] = std::move(info);

                std::string qual;
                if (elem_ty.isVolatileQualified()) {
                    qual = "volatile ";
                }
                plan.rewritten = true;
                plan.decl_text = qual + "bof3_psx_ptr_t " + field_name + dims;
                any_rewritten = true;
                ++ctx_.stats.ptr_field_decls;
            } else {
                // Non-lowered member in a mixed multi-declarator group.
                plan.decl_text = FormatDeclForType(fd->getType(), ctx_.ast, field_name);
            }
            plans.push_back(std::move(plan));
        }

        if (!any_rewritten) {
            return;
        }

        auto start = GetBeginOffset(group.front()->getBeginLoc(), ctx_.sm);
        auto end = GetEndOffset(group.back()->getEndLoc(), ctx_.sm, ctx_.lang_opts);
        if (!start || !end) {
            return;
        }
        auto semi = FindSemicolonAfter(*end, ctx_.patcher.Source());
        if (!semi) {
            return;
        }

        std::string combined;
        for (size_t i = 0; i < plans.size(); ++i) {
            if (i > 0) {
                combined += "; ";
            }
            combined += plans[i].decl_text;
        }
        ctx_.patcher.Replace(*start, *semi, combined, /*priority=*/30);
    }

    LoweringContext& ctx_;
    std::set<std::pair<size_t, size_t>> seen_lp64_ranges_;
};

}  // namespace

bool IsInSystemOrRuntime(clang::SourceLocation loc, const clang::SourceManager& sm) {
    if (loc.isInvalid()) {
        return false;
    }
    clang::PresumedLoc ploc = sm.getPresumedLoc(sm.getSpellingLoc(loc));
    if (ploc.isInvalid()) {
        return false;
    }
    return IsSystemOrRuntimeFile(ploc.getFilename());
}

std::string GetPresumedFilename(clang::SourceLocation loc, const clang::SourceManager& sm) {
    if (loc.isInvalid()) {
        return {};
    }
    clang::PresumedLoc ploc = sm.getPresumedLoc(sm.getSpellingLoc(loc));
    if (ploc.isInvalid()) {
        return {};
    }
    return ploc.getFilename();
}

std::optional<size_t> GetBeginOffset(clang::SourceLocation loc, const clang::SourceManager& sm) {
    if (loc.isInvalid()) {
        return std::nullopt;
    }
    clang::SourceLocation sloc = sm.getFileLoc(loc);
    auto decomposed = sm.getDecomposedLoc(sloc);
    if (decomposed.first != sm.getMainFileID()) {
        return std::nullopt;
    }
    return decomposed.second;
}

std::optional<size_t> GetEndOffset(clang::SourceLocation loc, const clang::SourceManager& sm,
                                   const clang::LangOptions& lang_opts) {
    if (loc.isInvalid()) {
        return std::nullopt;
    }
    clang::SourceLocation sloc = sm.getFileLoc(loc);
    clang::SourceLocation end_loc = clang::Lexer::getLocForEndOfToken(sloc, 0, sm, lang_opts);
    if (end_loc.isInvalid()) {
        return std::nullopt;
    }
    auto decomposed = sm.getDecomposedLoc(end_loc);
    if (decomposed.first != sm.getMainFileID()) {
        return std::nullopt;
    }
    return decomposed.second;
}

std::optional<std::pair<size_t, size_t>> GetOffsetRange(clang::SourceRange range,
                                                        const clang::SourceManager& sm,
                                                        const clang::LangOptions& lang_opts) {
    auto b = GetBeginOffset(range.getBegin(), sm);
    auto e = GetEndOffset(range.getEnd(), sm, lang_opts);
    if (!b || !e || *b > *e) {
        return std::nullopt;
    }
    return std::make_pair(*b, *e);
}

std::optional<size_t> FindSemicolonAfter(size_t offset, const std::string& source) {
    for (size_t i = offset; i < source.size(); ++i) {
        if (source[i] == ';') {
            return i;
        }
        if (source[i] == '{' || source[i] == '}') {
            return std::nullopt;
        }
    }
    return std::nullopt;
}

std::string FormatLoweredType(clang::QualType qt, const clang::ASTContext& ast) {
    clang::PrintingPolicy policy(ast.getLangOpts());
    policy.SuppressTagKeyword = false;
    policy.Bool = false;
    return RewriteLongTokensInType(qt.getAsString(policy));
}

std::string FormatGlobalMacroView(clang::QualType qt, const clang::ASTContext& ast,
                                  const std::string& addr_expr) {
    // Handle arrays: `T[N]` / `T[M][N]` -> `(*(T (*)[M][N])bof3_host_ptr(addr))`
    if (qt->isConstantArrayType()) {
        clang::QualType elem = qt;
        std::string dims;
        while (const auto* cat = ast.getAsConstantArrayType(elem)) {
            dims += "[" + std::to_string(cat->getSize().getZExtValue()) + "]";
            elem = cat->getElementType();
        }
        std::string elem_str =
            elem->isPointerType() ? std::string("bof3_psx_ptr_t") : FormatLoweredType(elem, ast);
        return "(*(" + elem_str + " (*)" + dims + ")bof3_host_ptr(" + addr_expr + "))";
    }
    if (qt->isIncompleteArrayType()) {
        const auto* iat = ast.getAsIncompleteArrayType(qt);
        clang::QualType elem = iat->getElementType();
        std::string elem_str =
            elem->isPointerType() ? std::string("bof3_psx_ptr_t") : FormatLoweredType(elem, ast);
        return "((" + elem_str + "*)bof3_host_ptr(" + addr_expr + "))";
    }
    if (qt->isPointerType()) {
        return "(*(bof3_psx_ptr_t*)bof3_host_ptr(" + addr_expr + "))";
    }
    std::string type_str = FormatLoweredType(qt, ast);
    return "(*(" + type_str + "*)bof3_host_ptr(" + addr_expr + "))";
}

void RunTypeLoweringPass(LoweringContext& ctx) {
    TypeLoweringVisitor visitor(ctx);
    visitor.TraverseDecl(ctx.ast.getTranslationUnitDecl());
}

}  // namespace bof3
