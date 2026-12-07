#include "passes.h"

#include <cctype>
#include <clang/AST/RecursiveASTVisitor.h>
#include <cstdio>
#include <cstdlib>
#include <unordered_set>

namespace bof3 {

namespace {

bool IsUnderDir(const std::string& file, const std::string& dir) {
    if (dir.empty() || file.empty()) {
        return false;
    }
    if (file.rfind(dir, 0) == 0) {
        return file.size() == dir.size() || file[dir.size()] == '/' || dir.back() == '/';
    }
    return false;
}

bool TryParseRetailSymbolAddr(const std::string& name, uint32_t& out) {
    // Matches decomp retail address names like D_80146486 or D_1F800044.
    if (name.size() != 10 || name[0] != 'D' || name[1] != '_') {
        return false;
    }
    for (size_t i = 2; i < 10; ++i) {
        if (!std::isxdigit(static_cast<unsigned char>(name[i]))) {
            return false;
        }
    }
    char* end = nullptr;
    unsigned long long val = std::strtoull(name.c_str() + 2, &end, 16);
    if (end != name.c_str() + 10) {
        return false;
    }
    out = static_cast<uint32_t>(val);
    return true;
}

std::string FormatHexU32(uint32_t addr) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "0x%08Xu", addr);
    return std::string(buf);
}

class OverlayAndGlobalsPass {
public:
    explicit OverlayAndGlobalsPass(LoweringContext& ctx) : ctx_(ctx) {}

    void Run() {
        clang::TranslationUnitDecl* tu = ctx_.ast.getTranslationUnitDecl();

        // Phase 1: Discover defined functions, overlay-owned symbols, and globals include anchor.
        std::unordered_set<const clang::VarDecl*> globals_to_strip;
        for (clang::Decl* d : tu->decls()) {
            if (!d || d->isImplicit() || IsInSystemOrRuntime(d->getLocation(), ctx_.sm)) {
                continue;
            }
            if (auto* fd = llvm::dyn_cast<clang::FunctionDecl>(d)) {
                if (fd->isThisDeclarationADefinition()) {
                    ctx_.defined_functions.insert(fd->getNameAsString());
                    if (ctx_.globals_include_offset == std::string::npos) {
                        if (auto off = GetBeginOffset(fd->getBeginLoc(), ctx_.sm)) {
                            ctx_.globals_include_offset = *off;
                        }
                    }
                    if (!ctx_.opts.overlay_id.empty() && fd->getNameAsString() != "main") {
                        RegisterOverlayRename(fd->getCanonicalDecl(), fd->getNameAsString());
                    }
                } else if (!ctx_.opts.overlay_id.empty() && fd->getNameAsString() != "main") {
                    std::string file = GetPresumedFilename(fd->getLocation(), ctx_.sm);
                    if (fd->getStorageClass() == clang::SC_Static ||
                        IsUnderDir(file, ctx_.opts.overlay_dir)) {
                        RegisterOverlayRename(fd->getCanonicalDecl(), fd->getNameAsString());
                    }
                }
            } else if (auto* vd = llvm::dyn_cast<clang::VarDecl>(d)) {
                if (!vd->hasGlobalStorage()) {
                    continue;
                }
                std::string name = vd->getNameAsString();
                bool is_def =
                    (vd->isThisDeclarationADefinition() != clang::VarDecl::DeclarationOnly);
                if (!ctx_.opts.overlay_id.empty()) {
                    std::string file = GetPresumedFilename(vd->getLocation(), ctx_.sm);
                    if (is_def || vd->getStorageClass() == clang::SC_Static ||
                        IsUnderDir(file, ctx_.opts.overlay_dir)) {
                        RegisterOverlayRename(vd->getCanonicalDecl(), name);
                    }
                }

                bool is_const = ctx_.ast.getBaseElementType(vd->getType()).isConstQualified() ||
                                vd->getType().isConstQualified();
                if (!ctx_.opts.emit_globals_path.empty() && !is_const) {
                    bool mapped = (ctx_.config.symbol_addresses.count(name) > 0);
                    if (is_def || mapped || name == "g_Self") {
                        globals_to_strip.insert(vd->getCanonicalDecl());
                    }
                }
            }
        }

        // Phase 2: Apply overlay renames to declarations, strip RAM-backed globals, and apply
        // [[asan_guard]] annotations.
        std::unordered_set<const clang::VarDecl*> emitted_globals;
        for (clang::Decl* d : tu->decls()) {
            if (!d || d->isImplicit() || IsInSystemOrRuntime(d->getLocation(), ctx_.sm)) {
                continue;
            }
            if (auto* fd = llvm::dyn_cast<clang::FunctionDecl>(d)) {
                auto rename_it = ctx_.renamed_symbols.find(fd->getCanonicalDecl());
                if (rename_it != ctx_.renamed_symbols.end()) {
                    auto name_range =
                        GetOffsetRange(fd->getNameInfo().getSourceRange(), ctx_.sm, ctx_.lang_opts);
                    if (name_range) {
                        ctx_.patcher.Replace(name_range->first, name_range->second,
                                             rename_it->second, /*priority=*/45);
                        ++ctx_.stats.overlay_prefixes;
                    }
                }
                if (fd->isThisDeclarationADefinition()) {
                    ApplyAsanGuards(fd);
                }
            } else if (auto* vd = llvm::dyn_cast<clang::VarDecl>(d)) {
                if (!vd->hasGlobalStorage()) {
                    continue;
                }
                const clang::VarDecl* canon = vd->getCanonicalDecl();
                if (globals_to_strip.count(canon) > 0) {
                    StripGlobalDecl(vd, emitted_globals.insert(canon).second);
                    continue;
                }

                auto rename_it = ctx_.renamed_symbols.find(canon);
                if (rename_it != ctx_.renamed_symbols.end()) {
                    auto name_range =
                        GetOffsetRange(clang::SourceRange(vd->getLocation(), vd->getLocation()),
                                       ctx_.sm, ctx_.lang_opts);
                    if (name_range) {
                        ctx_.patcher.Replace(name_range->first, name_range->second,
                                             rename_it->second, /*priority=*/45);
                        ++ctx_.stats.overlay_prefixes;
                    }
                }
            }
        }
    }

private:
    void RegisterOverlayRename(const clang::NamedDecl* canon, const std::string& orig_name) {
        if (!canon || orig_name.empty()) {
            return;
        }
        std::string prefixed = "ov_" + ctx_.opts.overlay_id + "__" + orig_name;
        ctx_.renamed_symbols.emplace(canon, std::move(prefixed));
    }

    void StripGlobalDecl(clang::VarDecl* vd, bool emit_macro) {
        const clang::VarDecl* canon = vd->getCanonicalDecl();
        std::string orig_name = vd->getNameAsString();
        std::string sym_name = orig_name;
        auto rename_it = ctx_.renamed_symbols.find(canon);
        if (rename_it != ctx_.renamed_symbols.end()) {
            sym_name = rename_it->second;
        }

        auto begin = GetBeginOffset(vd->getBeginLoc(), ctx_.sm);
        auto end = GetEndOffset(vd->getEndLoc(), ctx_.sm, ctx_.lang_opts);
        if (begin && end) {
            auto semi = FindSemicolonAfter(*end, ctx_.patcher.Source());
            if (semi) {
                ctx_.patcher.Replace(
                    *begin, *semi + 1,
                    "/* bof3_lower: RAM global " + sym_name + " -> psx_globals.h */",
                    /*priority=*/65);
            }
        }

        if (!emit_macro) {
            return;
        }

        // If this stripped RAM global is a pointer (or constant array of pointers), register it
        // in lowered_ptr_globals so reads/writes go through bof3_host_ptr / bof3_guest_addr.
        clang::QualType elem_ty = vd->getType();
        bool is_array = false;
        while (const auto* cat = ctx_.ast.getAsConstantArrayType(elem_ty)) {
            is_array = true;
            elem_ty = cat->getElementType();
        }
        if (elem_ty->isPointerType() && ctx_.lowered_ptr_globals.count(canon) == 0) {
            LoweredFieldInfo info;
            info.original_type = vd->getType();
            info.elem_ptr_type = elem_ty;
            info.is_array = is_array;
            info.is_fn_ptr = elem_ty->isFunctionPointerType();
            info.lowered_ptr_type_str = FormatLoweredType(elem_ty, ctx_.ast);
            ctx_.lowered_ptr_globals[canon] = std::move(info);
        }

        StrippedGlobal sg;
        sg.sym_name = sym_name;
        sg.orig_name = orig_name;

        uint32_t addr = 0;
        auto it = ctx_.config.symbol_addresses.find(sym_name);
        if (it == ctx_.config.symbol_addresses.end()) {
            it = ctx_.config.symbol_addresses.find(orig_name);
        }
        if (it != ctx_.config.symbol_addresses.end()) {
            sg.address = it->second;
            sg.has_explicit_addr = true;
        } else if (orig_name == "g_Self") {
            sg.address = 0x1F800044u;
            sg.has_explicit_addr = true;
        } else if (TryParseRetailSymbolAddr(orig_name, addr)) {
            sg.address = addr;
            sg.has_explicit_addr = true;
        }

        std::string addr_expr =
            sg.has_explicit_addr ? FormatHexU32(sg.address) : ("BOF3_PSX_ADDR_" + sym_name);
        sg.macro_def = FormatGlobalMacroView(vd->getType(), ctx_.ast, addr_expr);
        ctx_.stripped_globals.push_back(std::move(sg));
        ++ctx_.stats.stripped_globals;
    }

    void ApplyAsanGuards(clang::FunctionDecl* fd) {
        std::string fn_name = fd->getNameAsString();
        for (auto& rule : ctx_.config.asan_guards) {
            if (!RuleAppliesToFile(rule.file, ctx_.opts.input_path)) {
                continue;
            }
            if (rule.function != fn_name) {
                continue;
            }

            if (rule.kind.empty() || rule.kind == "no_sanitize_address") {
                if (auto begin = GetBeginOffset(fd->getBeginLoc(), ctx_.sm)) {
                    ctx_.patcher.InsertBefore(*begin, "BOF3_NO_ASAN ", /*priority=*/70);
                    ++rule.match_count;
                    ++ctx_.stats.asan_guards;
                }
            } else if (rule.kind == "pad_stack_var" && !rule.var.empty() && fd->hasBody()) {
                PadLocalVarVisitor pad_visitor(ctx_, rule);
                pad_visitor.TraverseStmt(fd->getBody());
            }
        }
    }

    class PadLocalVarVisitor : public clang::RecursiveASTVisitor<PadLocalVarVisitor> {
    public:
        PadLocalVarVisitor(LoweringContext& ctx, AsanGuardRule& rule) : ctx_(ctx), rule_(rule) {}

        bool VisitVarDecl(clang::VarDecl* vd) {
            if (!vd || vd->getNameAsString() != rule_.var) {
                return true;
            }
            auto end = GetEndOffset(vd->getEndLoc(), ctx_.sm, ctx_.lang_opts);
            if (!end) {
                return true;
            }
            auto semi = FindSemicolonAfter(*end, ctx_.patcher.Source());
            if (!semi) {
                return true;
            }
            std::string pad = " unsigned char _bof3_asan_pad_" + rule_.var + "[" +
                              std::to_string(rule_.pad_bytes) + "] = {0}; (void)_bof3_asan_pad_" +
                              rule_.var + ";";
            ctx_.patcher.InsertAfter(*semi + 1, pad, /*priority=*/70);
            ++rule_.match_count;
            ++ctx_.stats.asan_guards;
            return true;
        }

    private:
        LoweringContext& ctx_;
        AsanGuardRule& rule_;
    };

    LoweringContext& ctx_;
};

}  // namespace

void RunOverlayAndGlobalsPass(LoweringContext& ctx) {
    OverlayAndGlobalsPass pass(ctx);
    pass.Run();
}

}  // namespace bof3
