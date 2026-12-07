#include "passes.h"

#include <clang/AST/Expr.h>
#include <clang/AST/RecursiveASTVisitor.h>
#include <string>
#include <unordered_set>

namespace bof3 {

namespace {

// Classify a 16-bit or 32-bit integer type for bof3_read_* / bof3_write_* helpers.
struct UnalignedTypeInfo {
    std::string suffix;  // "u16", "s16", "u32", "s32", or "ptr"
    std::string c_type;  // "uint16_t", "int16_t", "uint32_t", "int32_t", or pointer type
    size_t byte_size = 0;
    bool is_ptr = false;
    bool is_fn_ptr = false;
};

std::optional<UnalignedTypeInfo> ClassifyUnalignedPointee(clang::QualType qt,
                                                          const clang::ASTContext& ast) {
    clang::QualType canon = qt.getCanonicalType().getUnqualifiedType();
    if (const auto* bt = llvm::dyn_cast<clang::BuiltinType>(canon.getTypePtr())) {
        switch (bt->getKind()) {
            case clang::BuiltinType::UShort:
                return UnalignedTypeInfo{"u16", "uint16_t", 2, false, false};
            case clang::BuiltinType::Short:
                return UnalignedTypeInfo{"s16", "int16_t", 2, false, false};
            case clang::BuiltinType::UInt:
            case clang::BuiltinType::ULong:
                return UnalignedTypeInfo{"u32", "uint32_t", 4, false, false};
            case clang::BuiltinType::Int:
            case clang::BuiltinType::Long:
                return UnalignedTypeInfo{"s32", "int32_t", 4, false, false};
            default:
                return std::nullopt;
        }
    }
    if (canon->isPointerType()) {
        UnalignedTypeInfo info;
        info.suffix = "ptr";
        info.c_type = FormatLoweredType(qt.getUnqualifiedType(), ast);
        info.byte_size = 4;
        info.is_ptr = true;
        info.is_fn_ptr = canon->isFunctionPointerType();
        return info;
    }
    return std::nullopt;
}

bool Is32BitIntCastTarget(clang::QualType qt, bool& is_signed) {
    // Do NOT treat size_t / uintptr_t / ptrdiff_t as 32-bit guest-address casts.
    if (const auto* tt = llvm::dyn_cast<clang::TypedefType>(qt.getTypePtr())) {
        std::string name = tt->getDecl()->getNameAsString();
        if (name == "size_t" || name == "uintptr_t" || name == "intptr_t" || name == "ptrdiff_t") {
            return false;
        }
    }
    clang::QualType canon = qt.getCanonicalType().getUnqualifiedType();
    const auto* bt = llvm::dyn_cast<clang::BuiltinType>(canon.getTypePtr());
    if (!bt) {
        return false;
    }
    switch (bt->getKind()) {
        case clang::BuiltinType::Int:
        case clang::BuiltinType::Long:
            is_signed = true;
            return true;
        case clang::BuiltinType::UInt:
        case clang::BuiltinType::ULong:
            is_signed = false;
            return true;
        default:
            return false;
    }
}

std::string CompoundOpHelperName(clang::BinaryOperatorKind opc) {
    switch (opc) {
        case clang::BO_AddAssign:
            return "add";
        case clang::BO_SubAssign:
            return "sub";
        case clang::BO_MulAssign:
            return "mul";
        case clang::BO_DivAssign:
            return "div";
        case clang::BO_RemAssign:
            return "mod";
        case clang::BO_AndAssign:
            return "and";
        case clang::BO_OrAssign:
            return "or";
        case clang::BO_XorAssign:
            return "xor";
        case clang::BO_ShlAssign:
            return "shl";
        case clang::BO_ShrAssign:
            return "shr";
        default:
            return {};
    }
}

bool IsShiftAssign(clang::BinaryOperatorKind opc) {
    return opc == clang::BO_ShlAssign || opc == clang::BO_ShrAssign;
}

const clang::Expr* StripParensAndImplicit(const clang::Expr* e) {
    while (e) {
        if (const auto* pe = llvm::dyn_cast<clang::ParenExpr>(e)) {
            e = pe->getSubExpr();
        } else if (const auto* ice = llvm::dyn_cast<clang::ImplicitCastExpr>(e)) {
            e = ice->getSubExpr();
        } else {
            break;
        }
    }
    return e;
}

bool ExprMentionsIdentifier(const clang::Expr* e, const std::string& ident) {
    if (!e || ident.empty()) {
        return false;
    }
    const clang::Expr* cur = StripParensAndImplicit(e);
    if (const auto* dre = llvm::dyn_cast<clang::DeclRefExpr>(cur)) {
        return dre->getNameInfo().getAsString() == ident;
    }
    if (const auto* me = llvm::dyn_cast<clang::MemberExpr>(cur)) {
        if (me->getMemberNameInfo().getAsString() == ident) {
            return true;
        }
        return ExprMentionsIdentifier(me->getBase(), ident);
    }
    if (const auto* bo = llvm::dyn_cast<clang::BinaryOperator>(cur)) {
        if (bo->getOpcode() == clang::BO_Add || bo->getOpcode() == clang::BO_Sub) {
            return ExprMentionsIdentifier(bo->getLHS(), ident);
        }
    }
    if (const auto* cce = llvm::dyn_cast<clang::CStyleCastExpr>(cur)) {
        return ExprMentionsIdentifier(cce->getSubExpr(), ident);
    }
    return false;
}

// Pre-scan visitor to mark expressions that must NOT be rewritten as RValue reads
// (write targets, address-of operands, sizeof operands, compile-time constant expressions,
// unaligned cast operands, and indirect call callees).
class PreScanVisitor : public clang::RecursiveASTVisitor<PreScanVisitor> {
public:
    explicit PreScanVisitor(LoweringContext& ctx) : ctx_(ctx) {}

    bool TraverseConstantExpr(clang::ConstantExpr* ce) {
        ++const_depth_;
        bool ok = clang::RecursiveASTVisitor<PreScanVisitor>::TraverseConstantExpr(ce);
        --const_depth_;
        return ok;
    }

    bool TraverseCaseStmt(clang::CaseStmt* cs) {
        if (cs->getLHS()) {
            ++const_depth_;
            TraverseStmt(cs->getLHS());
            --const_depth_;
        }
        if (cs->getRHS()) {
            ++const_depth_;
            TraverseStmt(cs->getRHS());
            --const_depth_;
        }
        if (cs->getSubStmt()) {
            TraverseStmt(cs->getSubStmt());
        }
        return true;
    }

    bool TraverseUnaryExprOrTypeTraitExpr(clang::UnaryExprOrTypeTraitExpr* e) {
        if (!e->isArgumentType() && e->getArgumentExpr()) {
            ++uneval_depth_;
            TraverseStmt(e->getArgumentExpr());
            --uneval_depth_;
        }
        return true;
    }

    bool VisitExpr(clang::Expr* e) {
        if (const_depth_ > 0 || uneval_depth_ > 0) {
            no_rewrite.insert(e);
        }
        return true;
    }

    bool VisitBinaryOperator(clang::BinaryOperator* bo) {
        if (bo->isAssignmentOp()) {
            MarkLValueTarget(bo->getLHS());
        }
        return true;
    }

    bool VisitUnaryOperator(clang::UnaryOperator* uo) {
        if (uo->getOpcode() == clang::UO_AddrOf || uo->isIncrementDecrementOp()) {
            MarkLValueTarget(uo->getSubExpr());
        } else if (uo->getOpcode() == clang::UO_Deref) {
            const clang::Expr* sub = uo->getSubExpr()->IgnoreParens();
            if (const auto* cce = llvm::dyn_cast<clang::CStyleCastExpr>(sub)) {
                if (IsUnalignedCastCandidate(cce)) {
                    suppressed_cast.insert(cce);
                }
            }
        }
        return true;
    }

    bool VisitArraySubscriptExpr(clang::ArraySubscriptExpr* ase) {
        const clang::Expr* base = ase->getBase()->IgnoreParens();
        if (const auto* ice = llvm::dyn_cast<clang::ImplicitCastExpr>(base)) {
            base = ice->getSubExpr()->IgnoreParens();
        }
        if (const auto* cce = llvm::dyn_cast<clang::CStyleCastExpr>(base)) {
            if (IsUnalignedCastCandidate(cce)) {
                suppressed_cast.insert(cce);
            }
        }
        return true;
    }

    bool VisitCallExpr(clang::CallExpr* ce) {
        if (ce->getDirectCallee() == nullptr) {
            const clang::Expr* callee = ce->getCallee()->IgnoreParens();
            call_callee.insert(callee);
            if (const auto* ice = llvm::dyn_cast<clang::ImplicitCastExpr>(callee)) {
                call_callee.insert(ice->getSubExpr()->IgnoreParens());
            }
            if (const auto* cce = llvm::dyn_cast<clang::CStyleCastExpr>(callee)) {
                call_callee.insert(cce);
                call_callee.insert(cce->getSubExpr()->IgnoreParens());
            }
        }
        return true;
    }

    bool IsUnalignedCastCandidate(const clang::CStyleCastExpr* cce) const {
        if (!cce->getType()->isPointerType()) {
            return false;
        }
        clang::QualType pointee = cce->getType()->getPointeeType();
        auto info = ClassifyUnalignedPointee(pointee, ctx_.ast);
        if (!info) {
            return false;
        }
        clang::QualType src_ty = cce->getSubExpr()->getType().getCanonicalType();
        if (src_ty->isIntegerType()) {
            return !cce->getSubExpr()->isNullPointerConstant(
                ctx_.ast, clang::Expr::NPC_ValueDependentIsNotNull);
        }
        if (src_ty->isPointerType()) {
            clang::QualType src_pt = src_ty->getPointeeType().getUnqualifiedType();
            clang::QualType dst_pt = pointee.getCanonicalType().getUnqualifiedType();
            if (info->is_ptr) {
                // Only treat *(U**)p as a 32-bit guest pointer-cell read when p was cast from
                // raw bytes / void* (e.g., SP_REF(Entity*, 0x44) or *(u8**)(rec + 0x30)).
                return src_pt->isVoidType() || src_pt->isCharType();
            }
            return src_pt != dst_pt;
        }
        return false;
    }

    std::unordered_set<const clang::Expr*> no_rewrite;
    std::unordered_set<const clang::Expr*> suppressed_lvalue;
    std::unordered_set<const clang::Expr*> suppressed_cast;
    std::unordered_set<const clang::Expr*> call_callee;

private:
    void MarkLValueTarget(const clang::Expr* lhs) {
        const clang::Expr* cur = lhs->IgnoreParens();
        suppressed_lvalue.insert(cur);
        // If LHS is an ArraySubscriptExpr into a lowered pointer-array field (e.g. s->arr[i] = x),
        // also suppress the base MemberExpr? No, MemberExpr for array fields is NOT wrapped by
        // itself because array fields are only wrapped at the ArraySubscriptExpr level.
        if (const auto* uo = llvm::dyn_cast<clang::UnaryOperator>(cur)) {
            if (uo->getOpcode() == clang::UO_Deref) {
                const clang::Expr* sub = uo->getSubExpr()->IgnoreParens();
                if (const auto* cce = llvm::dyn_cast<clang::CStyleCastExpr>(sub)) {
                    if (IsUnalignedCastCandidate(cce)) {
                        suppressed_cast.insert(cce);
                    }
                }
            }
        }
    }

    LoweringContext& ctx_;
    int const_depth_ = 0;
    int uneval_depth_ = 0;
};

struct UnalignedMatch {
    UnalignedTypeInfo type_info;
    const clang::Expr* base_expr = nullptr;
    const clang::Expr* index_expr = nullptr;  // Non-null for ((T*)p)[idx]
    bool base_is_integer = false;
    bool base_is_volatile = false;
};

class ExprLoweringVisitor : public clang::RecursiveASTVisitor<ExprLoweringVisitor> {
public:
    ExprLoweringVisitor(LoweringContext& ctx, const PreScanVisitor& prescan, std::string current_fn)
        : ctx_(ctx), prescan_(prescan), current_fn_(std::move(current_fn)) {}

    bool shouldTraversePostOrder() const { return true; }

    bool shouldVisitImplicitCode() const { return true; }

    // Overlay symbol reference renaming (Pass 6a) + lowered pointer globals (Pass 4: g_Self).
    bool VisitDeclRefExpr(clang::DeclRefExpr* dre) {
        if (!dre || IsInSystemOrRuntime(dre->getLocation(), ctx_.sm)) {
            return true;
        }
        const clang::NamedDecl* canon =
            llvm::dyn_cast<clang::NamedDecl>(dre->getDecl()->getCanonicalDecl());
        if (canon) {
            auto ren_it = ctx_.renamed_symbols.find(canon);
            if (ren_it != ctx_.renamed_symbols.end()) {
                auto range = GetOffsetRange(dre->getSourceRange(), ctx_.sm, ctx_.lang_opts);
                if (range) {
                    ctx_.patcher.Replace(range->first, range->second, ren_it->second,
                                         /*priority=*/20);
                }
            }
        }

        if (prescan_.no_rewrite.count(dre) > 0 || prescan_.suppressed_lvalue.count(dre) > 0 ||
            prescan_.call_callee.count(dre) > 0) {
            return true;
        }

        if (const auto* vd = llvm::dyn_cast<clang::VarDecl>(dre->getDecl()->getCanonicalDecl())) {
            auto it = ctx_.lowered_ptr_globals.find(vd);
            if (it != ctx_.lowered_ptr_globals.end() && !it->second.is_array) {
                auto range = GetOffsetRange(dre->getSourceRange(), ctx_.sm, ctx_.lang_opts);
                if (range) {
                    std::string rendered = ctx_.patcher.RenderRange(range->first, range->second,
                                                                    /*exclude_exact=*/false);
                    std::string wrapped = WrapGuestRead(it->second, rendered);
                    ctx_.patcher.Replace(range->first, range->second, wrapped, /*priority=*/30);
                    ++ctx_.stats.self_sp_rewrites;
                }
            }
        }
        return true;
    }

    // Pass 3b: RAM-struct pointer field reads (`s->f`) + [[null_guard]] member reads.
    bool VisitMemberExpr(clang::MemberExpr* me) {
        if (!me || prescan_.no_rewrite.count(me) > 0 ||
            IsInSystemOrRuntime(me->getBeginLoc(), ctx_.sm)) {
            return true;
        }

        // Check [[null_guard]] with kind = "member" (e.g., Battle_TurnNextPick `actor->field`).
        if (me->isArrow() && !current_fn_.empty()) {
            for (auto& rule : ctx_.config.null_guards) {
                if (!RuleAppliesToFile(rule.file, ctx_.opts.input_path)) {
                    continue;
                }
                if (rule.function != current_fn_ || rule.kind != "member") {
                    continue;
                }
                if (ExprMentionsIdentifier(me->getBase(), rule.expr)) {
                    auto base_range =
                        GetOffsetRange(me->getBase()->getSourceRange(), ctx_.sm, ctx_.lang_opts);
                    if (base_range) {
                        std::string base_str = ctx_.patcher.RenderRange(
                            base_range->first, base_range->second, /*exclude_exact=*/false);
                        std::string base_ty = FormatLoweredType(me->getBase()->getType(), ctx_.ast);
                        std::string guarded = "((" + base_str + ") != NULL ? (" + base_str +
                                              ") : (" + base_ty + ")bof3_host_ptr(0x80000000u))";
                        ctx_.patcher.Replace(base_range->first, base_range->second, guarded,
                                             /*priority=*/55);
                        ++rule.match_count;
                        ++ctx_.stats.null_guards;
                    }
                    break;
                }
            }
        }

        if (prescan_.suppressed_lvalue.count(me) > 0 || prescan_.call_callee.count(me) > 0) {
            return true;
        }

        const auto* fd = llvm::dyn_cast<clang::FieldDecl>(me->getMemberDecl()->getCanonicalDecl());
        if (!fd) {
            return true;
        }
        auto it = ctx_.lowered_ptr_fields.find(fd);
        if (it == ctx_.lowered_ptr_fields.end() || it->second.is_array) {
            return true;
        }

        auto range = GetOffsetRange(me->getSourceRange(), ctx_.sm, ctx_.lang_opts);
        if (!range) {
            return true;
        }
        std::string rendered =
            ctx_.patcher.RenderRange(range->first, range->second, /*exclude_exact=*/false);
        std::string wrapped = WrapGuestRead(it->second, rendered);
        ctx_.patcher.Replace(range->first, range->second, wrapped, /*priority=*/30);
        ++ctx_.stats.ptr_field_reads;
        return true;
    }

    // Pass 3b (array-of-pointers field reads `s->steps[i]`) + Pass 5 (`((u32*)p)[idx]` loads).
    bool VisitArraySubscriptExpr(clang::ArraySubscriptExpr* ase) {
        if (!ase || prescan_.no_rewrite.count(ase) > 0 ||
            prescan_.suppressed_lvalue.count(ase) > 0 || prescan_.call_callee.count(ase) > 0 ||
            IsInSystemOrRuntime(ase->getBeginLoc(), ctx_.sm)) {
            return true;
        }

        if (const LoweredFieldInfo* slot = MatchLoweredSlot(ase)) {
            auto range = GetOffsetRange(ase->getSourceRange(), ctx_.sm, ctx_.lang_opts);
            if (range) {
                std::string rendered =
                    ctx_.patcher.RenderRange(range->first, range->second, /*exclude_exact=*/false);
                std::string wrapped = WrapGuestRead(*slot, rendered);
                ctx_.patcher.Replace(range->first, range->second, wrapped, /*priority=*/32);
                ++ctx_.stats.ptr_field_reads;
                return true;
            }
        }

        if (auto um = MatchUnalignedAccess(ase)) {
            auto range = GetOffsetRange(ase->getSourceRange(), ctx_.sm, ctx_.lang_opts);
            if (range) {
                std::string addr = RenderUnalignedAddr(*um);
                std::string repl = RenderUnalignedRead(um->type_info, addr);
                ctx_.patcher.Replace(range->first, range->second, repl, /*priority=*/38);
                ++ctx_.stats.unaligned_reads;
            }
        }
        return true;
    }

    // Pass 5 (unaligned `*(u32*)p` loads, `*(T**)p` pointer-cell loads, `++`/`--` on lowered slots
    // or unaligned targets) + [[null_guard]] derefs.
    bool VisitUnaryOperator(clang::UnaryOperator* uo) {
        if (!uo || prescan_.no_rewrite.count(uo) > 0 ||
            IsInSystemOrRuntime(uo->getBeginLoc(), ctx_.sm)) {
            return true;
        }

        if (uo->isIncrementDecrementOp()) {
            const clang::Expr* sub = uo->getSubExpr()->IgnoreParens();
            bool is_inc = uo->isIncrementOp();
            bool is_pre = uo->isPrefix();

            if (const LoweredFieldInfo* slot = MatchLoweredSlot(sub)) {
                auto range = GetOffsetRange(uo->getSourceRange(), ctx_.sm, ctx_.lang_opts);
                auto sub_range = GetOffsetRange(sub->getSourceRange(), ctx_.sm, ctx_.lang_opts);
                if (range && sub_range) {
                    std::string s = ctx_.patcher.RenderRange(sub_range->first, sub_range->second,
                                                             /*exclude_exact=*/false);
                    uint64_t step = GetPointeeStrideBytes(slot->elem_ptr_type);
                    std::string op = is_inc ? "+=" : "-=";
                    std::string inv = is_inc ? "-" : "+";
                    std::string inner =
                        is_pre ? ("(" + s + " " + op + " " + std::to_string(step) + "u)")
                               : ("((" + s + " " + op + " " + std::to_string(step) + "u) " + inv +
                                  " " + std::to_string(step) + "u)");
                    ctx_.patcher.Replace(range->first, range->second, WrapGuestRead(*slot, inner),
                                         /*priority=*/40);
                    ++ctx_.stats.ptr_field_writes;
                    return true;
                }
            }

            if (auto um = MatchUnalignedAccess(sub); um && !um->type_info.is_ptr) {
                auto range = GetOffsetRange(uo->getSourceRange(), ctx_.sm, ctx_.lang_opts);
                if (range) {
                    std::string addr = RenderUnalignedAddr(*um);
                    std::string fn = std::string("bof3_") + (is_pre ? "pre" : "post") +
                                     (is_inc ? "inc_" : "dec_") + um->type_info.suffix;
                    ctx_.patcher.Replace(range->first, range->second,
                                         fn + "((void*)(" + addr + "))", /*priority=*/40);
                    ++ctx_.stats.unaligned_writes;
                    return true;
                }
            }
            return true;
        }

        if (uo->getOpcode() != clang::UO_Deref || prescan_.suppressed_lvalue.count(uo) > 0) {
            return true;
        }

        // Check [[null_guard]] targeting a dereference inside current_fn_.
        if (!current_fn_.empty()) {
            for (auto& rule : ctx_.config.null_guards) {
                if (!RuleAppliesToFile(rule.file, ctx_.opts.input_path)) {
                    continue;
                }
                if (rule.function != current_fn_ || (!rule.kind.empty() && rule.kind != "deref")) {
                    continue;
                }
                if (TryApplyNullGuardDeref(uo, rule)) {
                    return true;
                }
            }
        }

        if (auto um = MatchUnalignedAccess(uo)) {
            auto range = GetOffsetRange(uo->getSourceRange(), ctx_.sm, ctx_.lang_opts);
            if (range) {
                std::string addr = RenderUnalignedAddr(*um);
                std::string repl = RenderUnalignedRead(um->type_info, addr);
                ctx_.patcher.Replace(range->first, range->second, repl, /*priority=*/38);
                ++ctx_.stats.unaligned_reads;
            }
        }
        return true;
    }

    // Pass 3b/4b/5: Assignments & compound assignments to lowered pointer slots and unaligned
    // targets.
    bool VisitBinaryOperator(clang::BinaryOperator* bo) {
        if (!bo || !bo->isAssignmentOp() || prescan_.no_rewrite.count(bo) > 0 ||
            IsInSystemOrRuntime(bo->getBeginLoc(), ctx_.sm)) {
            return true;
        }

        const clang::Expr* lhs = bo->getLHS()->IgnoreParens();
        const clang::Expr* rhs = bo->getRHS();
        auto full_range = GetOffsetRange(bo->getSourceRange(), ctx_.sm, ctx_.lang_opts);
        auto lhs_range = GetOffsetRange(lhs->getSourceRange(), ctx_.sm, ctx_.lang_opts);
        auto rhs_range = GetOffsetRange(rhs->getSourceRange(), ctx_.sm, ctx_.lang_opts);
        if (!full_range || !lhs_range || !rhs_range) {
            return true;
        }

        // 1. Lowered RAM pointer field or lowered pointer global (incl. g_Self).
        if (const LoweredFieldInfo* slot = MatchLoweredSlot(lhs)) {
            std::string lhs_str = ctx_.patcher.RenderRange(lhs_range->first, lhs_range->second,
                                                           /*exclude_exact=*/false);
            std::string rhs_str = ctx_.patcher.RenderRange(rhs_range->first, rhs_range->second,
                                                           /*exclude_exact=*/false);
            if (bo->getOpcode() == clang::BO_Assign) {
                std::string guest_expr = WrapGuestWrite(*slot, rhs_str, rhs);
                ctx_.patcher.Replace(full_range->first, full_range->second,
                                     lhs_str + " = " + guest_expr, /*priority=*/42);
                ++ctx_.stats.ptr_field_writes;
                return true;
            }
            if (bo->getOpcode() == clang::BO_AddAssign || bo->getOpcode() == clang::BO_SubAssign) {
                uint64_t step = GetPointeeStrideBytes(slot->elem_ptr_type);
                std::string op = (bo->getOpcode() == clang::BO_AddAssign) ? "+=" : "-=";
                std::string scaled =
                    step == 1 ? ("(uint32_t)(" + rhs_str + ")")
                              : ("(uint32_t)((" + rhs_str + ") * " + std::to_string(step) + "u)");
                ctx_.patcher.Replace(full_range->first, full_range->second,
                                     lhs_str + " " + op + " " + scaled, /*priority=*/42);
                ++ctx_.stats.ptr_field_writes;
                return true;
            }
        }

        // 2. Unaligned typed store or compound-assignment (`*(u32*)p = v`, `*(u16*)p |= v`,
        // `((u32*)p)[i] = v`).
        if (auto um = MatchUnalignedAccess(lhs)) {
            std::string addr = RenderUnalignedAddr(*um);
            std::string rhs_str = ctx_.patcher.RenderRange(rhs_range->first, rhs_range->second,
                                                           /*exclude_exact=*/false);
            if (bo->getOpcode() == clang::BO_Assign) {
                std::string repl;
                if (um->type_info.is_ptr) {
                    std::string guest =
                        um->type_info.is_fn_ptr
                            ? ("bof3_guest_addr((const void*)(uintptr_t)(" + rhs_str + "))")
                            : ("bof3_guest_addr((const void*)(" + rhs_str + "))");
                    repl = "bof3_write_u32((void*)(" + addr + "), " + guest + ")";
                } else {
                    repl = "bof3_write_" + um->type_info.suffix + "((void*)(" + addr + "), (" +
                           um->type_info.c_type + ")(" + rhs_str + "))";
                }
                ctx_.patcher.Replace(full_range->first, full_range->second, repl, /*priority=*/42);
                ++ctx_.stats.unaligned_writes;
                return true;
            }
            if (!um->type_info.is_ptr) {
                std::string helper = CompoundOpHelperName(bo->getOpcode());
                if (!helper.empty()) {
                    std::string arg_cast = IsShiftAssign(bo->getOpcode())
                                               ? "(unsigned int)"
                                               : ("(" + um->type_info.c_type + ")");
                    std::string repl = "bof3_" + helper + "_" + um->type_info.suffix + "((void*)(" +
                                       addr + "), " + arg_cast + "(" + rhs_str + "))";
                    ctx_.patcher.Replace(full_range->first, full_range->second, repl,
                                         /*priority=*/42);
                    ++ctx_.stats.unaligned_writes;
                    return true;
                }
            }
        }

        return true;
    }

    // Pass 4b: Explicit integer <-> pointer casts (`(u8*)addr`, `(u32)ptr`).
    bool VisitCStyleCastExpr(clang::CStyleCastExpr* cce) {
        if (!cce || prescan_.no_rewrite.count(cce) > 0 || prescan_.suppressed_cast.count(cce) > 0 ||
            prescan_.call_callee.count(cce) > 0 ||
            IsInSystemOrRuntime(cce->getBeginLoc(), ctx_.sm)) {
            return true;
        }

        const clang::Expr* sub = cce->getSubExpr();
        clang::QualType dst_ty = cce->getType();
        clang::QualType src_ty = sub->getType();

        // Integer -> Pointer (excluding null pointer constants like `(void*)0`).
        if (dst_ty->isPointerType() && src_ty->isIntegerType()) {
            if (sub->isNullPointerConstant(ctx_.ast, clang::Expr::NPC_ValueDependentIsNotNull)) {
                return true;
            }
            auto full_range = GetOffsetRange(cce->getSourceRange(), ctx_.sm, ctx_.lang_opts);
            auto sub_range = GetOffsetRange(sub->getSourceRange(), ctx_.sm, ctx_.lang_opts);
            if (!full_range || !sub_range) {
                return true;
            }
            std::string sub_str = ctx_.patcher.RenderRange(sub_range->first, sub_range->second,
                                                           /*exclude_exact=*/false);
            std::string dst_str = FormatLoweredType(dst_ty, ctx_.ast);
            std::string repl =
                dst_ty->isFunctionPointerType()
                    ? ("((" + dst_str + ")bof3_resolve_fn((uint32_t)(" + sub_str + ")))")
                    : ("((" + dst_str + ")bof3_host_ptr((uint32_t)(" + sub_str + ")))");
            ctx_.patcher.Replace(full_range->first, full_range->second, repl, /*priority=*/34);
            ++ctx_.stats.int_ptr_casts;
            return true;
        }

        // Pointer -> 32-bit Integer (guest address extraction like `(u32)packet`).
        bool is_signed = false;
        if (src_ty->isPointerType() && Is32BitIntCastTarget(dst_ty, is_signed)) {
            // Skip if subexpr is an explicit null pointer literal.
            if (sub->isNullPointerConstant(ctx_.ast, clang::Expr::NPC_ValueDependentIsNotNull)) {
                return true;
            }
            auto full_range = GetOffsetRange(cce->getSourceRange(), ctx_.sm, ctx_.lang_opts);
            auto sub_range = GetOffsetRange(sub->getSourceRange(), ctx_.sm, ctx_.lang_opts);
            if (!full_range || !sub_range) {
                return true;
            }
            std::string sub_str = ctx_.patcher.RenderRange(sub_range->first, sub_range->second,
                                                           /*exclude_exact=*/false);
            std::string guest = src_ty->isFunctionPointerType()
                                    ? ("bof3_guest_addr((const void*)(uintptr_t)(" + sub_str + "))")
                                    : ("bof3_guest_addr((const void*)(" + sub_str + "))");
            std::string repl = is_signed ? ("((int32_t)" + guest + ")") : guest;
            ctx_.patcher.Replace(full_range->first, full_range->second, repl, /*priority=*/34);
            ++ctx_.stats.int_ptr_casts;
            return true;
        }

        return true;
    }

    // Handle implicit int-to-ptr conversions (gnu89 idiom like `*ordering = (idx << 5) +
    // (u32)pkt;`).
    bool VisitImplicitCastExpr(clang::ImplicitCastExpr* ice) {
        if (!ice || ice->getCastKind() != clang::CK_IntegralToPointer ||
            prescan_.no_rewrite.count(ice) > 0 ||
            IsInSystemOrRuntime(ice->getBeginLoc(), ctx_.sm)) {
            return true;
        }
        const clang::Expr* sub = ice->getSubExpr();
        if (sub->isNullPointerConstant(ctx_.ast, clang::Expr::NPC_ValueDependentIsNotNull)) {
            return true;
        }
        auto range = GetOffsetRange(sub->getSourceRange(), ctx_.sm, ctx_.lang_opts);
        if (!range) {
            return true;
        }
        std::string sub_str =
            ctx_.patcher.RenderRange(range->first, range->second, /*exclude_exact=*/false);
        std::string dst_str = FormatLoweredType(ice->getType(), ctx_.ast);
        std::string repl = ice->getType()->isFunctionPointerType()
                               ? ("((" + dst_str + ")bof3_resolve_fn((uint32_t)(" + sub_str + ")))")
                               : ("((" + dst_str + ")bof3_host_ptr((uint32_t)(" + sub_str + ")))");
        ctx_.patcher.Replace(range->first, range->second, repl, /*priority=*/33);
        ++ctx_.stats.int_ptr_casts;
        return true;
    }

    // Pass 6c: Indirect function-pointer call routing via `bof3_resolve_fn(...)`
    // + [[null_guard]] call_arg rules.
    bool VisitCallExpr(clang::CallExpr* ce) {
        if (!ce || prescan_.no_rewrite.count(ce) > 0 ||
            IsInSystemOrRuntime(ce->getBeginLoc(), ctx_.sm)) {
            return true;
        }

        // Check [[null_guard]] with kind = "call_arg" (e.g., EMI_VABLoadBody `vab_header`).
        if (!current_fn_.empty()) {
            for (auto& rule : ctx_.config.null_guards) {
                if (!RuleAppliesToFile(rule.file, ctx_.opts.input_path)) {
                    continue;
                }
                if (rule.function != current_fn_ || rule.kind != "call_arg") {
                    continue;
                }
                for (clang::Expr* arg : ce->arguments()) {
                    if (ExprMentionsIdentifier(arg, rule.expr)) {
                        auto arg_range =
                            GetOffsetRange(arg->getSourceRange(), ctx_.sm, ctx_.lang_opts);
                        if (arg_range) {
                            std::string arg_str = ctx_.patcher.RenderRange(
                                arg_range->first, arg_range->second, /*exclude_exact=*/false);
                            std::string arg_ty = FormatLoweredType(arg->getType(), ctx_.ast);
                            std::string guarded;
                            if (arg->getType()->isPointerType()) {
                                guarded = "((" + arg_ty + ")bof3_low_ptr((const void*)(" + arg_str +
                                          "), 0u))";
                            } else {
                                guarded = "((" + arg_str + ") ? (" + arg_str + ") : (" +
                                          rule.fallback + "))";
                            }
                            ctx_.patcher.Replace(arg_range->first, arg_range->second, guarded,
                                                 /*priority=*/55);
                            ++rule.match_count;
                            ++ctx_.stats.null_guards;
                        }
                    }
                }
            }
        }

        if (ce->getDirectCallee() != nullptr) {
            return true;
        }

        const clang::Expr* callee = ce->getCallee()->IgnoreParens();
        // Skip direct `CALL_AS(fn_ptr_ty, KnownFunc)()` where target is a known FunctionDecl.
        if (const auto* dre =
                llvm::dyn_cast_or_null<clang::DeclRefExpr>(StripParensAndImplicit(callee))) {
            if (llvm::isa<clang::FunctionDecl>(dre->getDecl())) {
                return true;
            }
        }
        if (const auto* cce = llvm::dyn_cast<clang::CStyleCastExpr>(callee)) {
            if (const auto* dre = llvm::dyn_cast_or_null<clang::DeclRefExpr>(
                    StripParensAndImplicit(cce->getSubExpr()))) {
                if (llvm::isa<clang::FunctionDecl>(dre->getDecl())) {
                    return true;
                }
            }
        }

        auto callee_range = GetOffsetRange(callee->getSourceRange(), ctx_.sm, ctx_.lang_opts);
        if (!callee_range) {
            return true;
        }

        clang::QualType fn_ptr_ty = callee->getType();
        std::string fn_ptr_str = FormatLoweredType(fn_ptr_ty, ctx_.ast);

        // Case 1: Callee (or cast around callee) is a lowered RAM struct/global pointer slot.
        const clang::Expr* raw_callee = callee;
        if (const auto* cce = llvm::dyn_cast<clang::CStyleCastExpr>(callee)) {
            raw_callee = cce->getSubExpr()->IgnoreParens();
        }
        if (const auto* ice = llvm::dyn_cast<clang::ImplicitCastExpr>(raw_callee)) {
            raw_callee = ice->getSubExpr()->IgnoreParens();
        }

        if (MatchLoweredSlot(raw_callee) != nullptr) {
            auto raw_range = GetOffsetRange(raw_callee->getSourceRange(), ctx_.sm, ctx_.lang_opts);
            if (raw_range) {
                std::string raw_str = ctx_.patcher.RenderRange(raw_range->first, raw_range->second,
                                                               /*exclude_exact=*/false);
                std::string repl = "((" + fn_ptr_str + ")bof3_resolve_fn(" + raw_str + "))";
                ctx_.patcher.Replace(callee_range->first, callee_range->second, repl,
                                     /*priority=*/45);
                ++ctx_.stats.indirect_calls;
                return true;
            }
        }

        // Case 2: Callee casts an integer guest address to a function pointer.
        if (const auto* cce = llvm::dyn_cast<clang::CStyleCastExpr>(callee)) {
            if (cce->getSubExpr()->getType()->isIntegerType()) {
                auto sub_range =
                    GetOffsetRange(cce->getSubExpr()->getSourceRange(), ctx_.sm, ctx_.lang_opts);
                if (sub_range) {
                    std::string sub_str = ctx_.patcher.RenderRange(
                        sub_range->first, sub_range->second, /*exclude_exact=*/false);
                    std::string repl =
                        "((" + fn_ptr_str + ")bof3_resolve_fn((uint32_t)(" + sub_str + ")))";
                    ctx_.patcher.Replace(callee_range->first, callee_range->second, repl,
                                         /*priority=*/45);
                    ++ctx_.stats.indirect_calls;
                    return true;
                }
            }
        }

        // Case 3: General indirect function-pointer expression (variable, table element, etc.).
        std::string callee_str = ctx_.patcher.RenderRange(callee_range->first, callee_range->second,
                                                          /*exclude_exact=*/false);
        std::string repl = "((" + fn_ptr_str +
                           ")bof3_resolve_fn(bof3_guest_addr((const void*)(uintptr_t)(" +
                           callee_str + "))))";
        ctx_.patcher.Replace(callee_range->first, callee_range->second, repl, /*priority=*/45);
        ++ctx_.stats.indirect_calls;
        return true;
    }

    // Rewrite local struct initializer lists that assign pointers into lowered pointer fields.
    bool VisitInitListExpr(clang::InitListExpr* ile) {
        if (!ile || !ile->isSemanticForm() || current_fn_.empty() ||
            prescan_.no_rewrite.count(ile) > 0 ||
            IsInSystemOrRuntime(ile->getBeginLoc(), ctx_.sm)) {
            return true;
        }
        const auto* rt = ile->getType()->getAs<clang::RecordType>();
        if (!rt) {
            return true;
        }
        const clang::RecordDecl* rd = rt->getDecl()->getDefinition();
        if (!rd || ctx_.host_only_records.count(rd->getCanonicalDecl()) > 0) {
            return true;
        }

        size_t idx = 0;
        for (const clang::FieldDecl* fd : rd->fields()) {
            if (idx >= ile->getNumInits()) {
                break;
            }
            const clang::Expr* init = ile->getInit(idx);
            ++idx;
            if (!init || llvm::isa<clang::ImplicitValueInitExpr>(init)) {
                continue;
            }
            auto it = ctx_.lowered_ptr_fields.find(fd->getCanonicalDecl());
            if (it == ctx_.lowered_ptr_fields.end() || it->second.is_array) {
                continue;
            }
            if (init->isNullPointerConstant(ctx_.ast, clang::Expr::NPC_ValueDependentIsNotNull)) {
                continue;
            }
            auto range = GetOffsetRange(init->getSourceRange(), ctx_.sm, ctx_.lang_opts);
            if (!range) {
                continue;
            }
            std::string init_str =
                ctx_.patcher.RenderRange(range->first, range->second, /*exclude_exact=*/false);
            ctx_.patcher.Replace(range->first, range->second,
                                 WrapGuestWrite(it->second, init_str, init), /*priority=*/36);
            ++ctx_.stats.ptr_field_writes;
        }
        return true;
    }

private:
    const LoweredFieldInfo* MatchLoweredSlot(const clang::Expr* e) const {
        if (!e) {
            return nullptr;
        }
        const clang::Expr* cur = e->IgnoreParens();
        if (const auto* me = llvm::dyn_cast<clang::MemberExpr>(cur)) {
            if (const auto* fd =
                    llvm::dyn_cast<clang::FieldDecl>(me->getMemberDecl()->getCanonicalDecl())) {
                auto it = ctx_.lowered_ptr_fields.find(fd);
                if (it != ctx_.lowered_ptr_fields.end() && !it->second.is_array) {
                    return &it->second;
                }
            }
            return nullptr;
        }
        if (const auto* dre = llvm::dyn_cast<clang::DeclRefExpr>(cur)) {
            if (const auto* vd =
                    llvm::dyn_cast<clang::VarDecl>(dre->getDecl()->getCanonicalDecl())) {
                auto it = ctx_.lowered_ptr_globals.find(vd);
                if (it != ctx_.lowered_ptr_globals.end() && !it->second.is_array) {
                    return &it->second;
                }
            }
            return nullptr;
        }
        if (const auto* ase = llvm::dyn_cast<clang::ArraySubscriptExpr>(cur)) {
            // Peel nested subscripts for multidimensional pointer arrays `s->ptrs[i][j]`.
            const clang::Expr* base = ase->getBase();
            while (base) {
                base = StripParensAndImplicit(base);
                if (const auto* nested = llvm::dyn_cast<clang::ArraySubscriptExpr>(base)) {
                    base = nested->getBase();
                } else {
                    break;
                }
            }
            if (const auto* me = llvm::dyn_cast_or_null<clang::MemberExpr>(base)) {
                if (const auto* fd =
                        llvm::dyn_cast<clang::FieldDecl>(me->getMemberDecl()->getCanonicalDecl())) {
                    auto it = ctx_.lowered_ptr_fields.find(fd);
                    if (it != ctx_.lowered_ptr_fields.end() && it->second.is_array) {
                        // Only match once we have indexed down to the scalar pointer element.
                        if (ase->getType()->isPointerType()) {
                            return &it->second;
                        }
                    }
                }
            }
            if (const auto* dre = llvm::dyn_cast_or_null<clang::DeclRefExpr>(base)) {
                if (const auto* vd =
                        llvm::dyn_cast<clang::VarDecl>(dre->getDecl()->getCanonicalDecl())) {
                    auto it = ctx_.lowered_ptr_globals.find(vd);
                    if (it != ctx_.lowered_ptr_globals.end() && it->second.is_array &&
                        ase->getType()->isPointerType()) {
                        return &it->second;
                    }
                }
            }
        }
        return nullptr;
    }

    std::optional<UnalignedMatch> MatchUnalignedAccess(const clang::Expr* e) const {
        if (!e) {
            return std::nullopt;
        }
        const clang::Expr* cur = e->IgnoreParens();
        if (const auto* uo = llvm::dyn_cast<clang::UnaryOperator>(cur)) {
            if (uo->getOpcode() != clang::UO_Deref) {
                return std::nullopt;
            }
            const clang::Expr* sub = uo->getSubExpr()->IgnoreParens();
            const auto* cce = llvm::dyn_cast<clang::CStyleCastExpr>(sub);
            if (!cce || !prescan_.IsUnalignedCastCandidate(cce)) {
                return std::nullopt;
            }
            auto info = ClassifyUnalignedPointee(cce->getType()->getPointeeType(), ctx_.ast);
            if (!info) {
                return std::nullopt;
            }
            UnalignedMatch m;
            m.type_info = *info;
            m.base_expr = cce->getSubExpr();
            m.base_is_integer = m.base_expr->getType()->isIntegerType();
            m.base_is_volatile = m.base_expr->getType()->isPointerType() &&
                                 m.base_expr->getType()->getPointeeType().isVolatileQualified();
            return m;
        }
        if (const auto* ase = llvm::dyn_cast<clang::ArraySubscriptExpr>(cur)) {
            const clang::Expr* base = ase->getBase()->IgnoreParens();
            if (const auto* ice = llvm::dyn_cast<clang::ImplicitCastExpr>(base)) {
                base = ice->getSubExpr()->IgnoreParens();
            }
            const auto* cce = llvm::dyn_cast<clang::CStyleCastExpr>(base);
            if (!cce || !prescan_.IsUnalignedCastCandidate(cce)) {
                return std::nullopt;
            }
            auto info = ClassifyUnalignedPointee(cce->getType()->getPointeeType(), ctx_.ast);
            if (!info || info->is_ptr) {
                return std::nullopt;
            }
            UnalignedMatch m;
            m.type_info = *info;
            m.base_expr = cce->getSubExpr();
            m.index_expr = ase->getIdx();
            m.base_is_integer = m.base_expr->getType()->isIntegerType();
            m.base_is_volatile = m.base_expr->getType()->isPointerType() &&
                                 m.base_expr->getType()->getPointeeType().isVolatileQualified();
            return m;
        }
        return std::nullopt;
    }

    std::string RenderUnalignedAddr(const UnalignedMatch& m) const {
        auto base_range = GetOffsetRange(m.base_expr->getSourceRange(), ctx_.sm, ctx_.lang_opts);
        std::string base_str = base_range
                                   ? ctx_.patcher.RenderRange(base_range->first, base_range->second,
                                                              /*exclude_exact=*/false)
                                   : "0";
        std::string ptr_expr;
        if (m.base_is_integer) {
            ptr_expr = "bof3_host_ptr((uint32_t)(" + base_str + "))";
        } else if (m.base_is_volatile) {
            ptr_expr = "(void*)(uintptr_t)(" + base_str + ")";
        } else {
            ptr_expr = base_str;
        }
        if (!m.index_expr) {
            return ptr_expr;
        }
        auto idx_range = GetOffsetRange(m.index_expr->getSourceRange(), ctx_.sm, ctx_.lang_opts);
        std::string idx_str = idx_range
                                  ? ctx_.patcher.RenderRange(idx_range->first, idx_range->second,
                                                             /*exclude_exact=*/false)
                                  : "0";
        return "((uint8_t*)(" + ptr_expr + ") + ((ptrdiff_t)(" + idx_str + ") * (ptrdiff_t)" +
               std::to_string(m.type_info.byte_size) + "))";
    }

    std::string RenderUnalignedRead(const UnalignedTypeInfo& info, const std::string& addr) const {
        if (info.is_ptr) {
            std::string raw = "bof3_read_u32((const void*)(" + addr + "))";
            if (info.is_fn_ptr) {
                return "((" + info.c_type + ")bof3_resolve_fn(" + raw + "))";
            }
            return "((" + info.c_type + ")bof3_host_ptr(" + raw + "))";
        }
        return "bof3_read_" + info.suffix + "((const void*)(" + addr + "))";
    }

    std::string WrapGuestRead(const LoweredFieldInfo& info, const std::string& raw) const {
        if (info.is_fn_ptr) {
            return "((" + info.lowered_ptr_type_str + ")bof3_resolve_fn(" + raw + "))";
        }
        return "((" + info.lowered_ptr_type_str + ")bof3_host_ptr(" + raw + "))";
    }

    std::string WrapGuestWrite(const LoweredFieldInfo& info, const std::string& rhs_str,
                               const clang::Expr* rhs) const {
        if (rhs && rhs->isNullPointerConstant(ctx_.ast, clang::Expr::NPC_ValueDependentIsNotNull)) {
            return "0u";
        }
        if (info.is_fn_ptr) {
            return "bof3_guest_addr((const void*)(uintptr_t)(" + rhs_str + "))";
        }
        return "bof3_guest_addr((const void*)(" + rhs_str + "))";
    }

    uint64_t GetPointeeStrideBytes(clang::QualType ptr_ty) const {
        if (!ptr_ty->isPointerType()) {
            return 1;
        }
        clang::QualType pt = ptr_ty->getPointeeType();
        if (pt->isVoidType() || pt->isFunctionType() || pt->isIncompleteType()) {
            return 1;
        }
        return ctx_.ast.getTypeSizeInChars(pt).getQuantity();
    }

    bool TryApplyNullGuardDeref(clang::UnaryOperator* uo, NullGuardRule& rule) {
        const clang::Expr* sub = uo->getSubExpr()->IgnoreParens();
        // Match either `*(T*)(base + off)` or `*ptr` where base/ptr matches `rule.expr`.
        const clang::Expr* ptr_expr = sub;
        const clang::CStyleCastExpr* cast = llvm::dyn_cast<clang::CStyleCastExpr>(sub);
        if (cast) {
            ptr_expr = cast->getSubExpr()->IgnoreParens();
        }
        if (!ExprMentionsIdentifier(ptr_expr, rule.expr)) {
            return false;
        }

        auto full_range = GetOffsetRange(uo->getSourceRange(), ctx_.sm, ctx_.lang_opts);
        if (!full_range) {
            return false;
        }

        // Split `base + offset` if present so NULL + 0x32 maps to bof3_low_ptr(base, 0x32).
        const clang::Expr* base_e = ptr_expr;
        const clang::Expr* off_e = nullptr;
        if (const auto* bo =
                llvm::dyn_cast_or_null<clang::BinaryOperator>(StripParensAndImplicit(ptr_expr))) {
            if (bo->getOpcode() == clang::BO_Add &&
                ExprMentionsIdentifier(bo->getLHS(), rule.expr)) {
                base_e = bo->getLHS();
                off_e = bo->getRHS();
            }
        }

        auto base_range = GetOffsetRange(base_e->getSourceRange(), ctx_.sm, ctx_.lang_opts);
        if (!base_range) {
            return false;
        }
        std::string base_str = ctx_.patcher.RenderRange(base_range->first, base_range->second,
                                                        /*exclude_exact=*/false);
        std::string off_str = "0u";
        if (off_e) {
            if (auto off_range = GetOffsetRange(off_e->getSourceRange(), ctx_.sm, ctx_.lang_opts)) {
                off_str = "(uint32_t)(" +
                          ctx_.patcher.RenderRange(off_range->first, off_range->second,
                                                   /*exclude_exact=*/false) +
                          ")";
            }
        }

        auto info = ClassifyUnalignedPointee(uo->getType(), ctx_.ast);
        std::string repl;
        if (rule.action == "zero_read") {
            std::string inner_read;
            if (info && !info->is_ptr) {
                std::string addr =
                    off_e ? ("((const uint8_t*)(" + base_str + ") + " + off_str + ")") : base_str;
                inner_read = "bof3_read_" + info->suffix + "((const void*)(" + addr + "))";
            } else {
                inner_read = ctx_.patcher.RenderRange(full_range->first, full_range->second,
                                                      /*exclude_exact=*/true);
            }
            repl = "((" + base_str + ") != NULL ? " + inner_read + " : (" + rule.fallback + "))";
        } else {
            // Default: `low_read` via bof3_low_ptr(base, offset) preserving PS1 kernel-RAM reads.
            std::string safe_addr =
                "bof3_low_ptr((const void*)(" + base_str + "), " + off_str + ")";
            if (info && !info->is_ptr) {
                repl = "bof3_read_" + info->suffix + "(" + safe_addr + ")";
            } else {
                std::string val_ty =
                    FormatLoweredType(uo->getType().getUnqualifiedType(), ctx_.ast);
                repl = "(*(const " + val_ty + "*)" + safe_addr + ")";
            }
        }

        ctx_.patcher.Replace(full_range->first, full_range->second, repl, /*priority=*/58);
        ++rule.match_count;
        ++ctx_.stats.null_guards;
        return true;
    }

    LoweringContext& ctx_;
    const PreScanVisitor& prescan_;
    std::string current_fn_;
};

}  // namespace

void RunExprLoweringPass(LoweringContext& ctx) {
    clang::TranslationUnitDecl* tu = ctx.ast.getTranslationUnitDecl();

    // Process each non-system FunctionDecl body individually so current_fn_ is exact
    // for [[null_guard]] rules.
    for (clang::Decl* d : tu->decls()) {
        if (!d || d->isImplicit() || IsInSystemOrRuntime(d->getLocation(), ctx.sm)) {
            continue;
        }
        if (auto* fd = llvm::dyn_cast<clang::FunctionDecl>(d)) {
            if (!fd->isThisDeclarationADefinition() || !fd->hasBody()) {
                continue;
            }
            PreScanVisitor prescan(ctx);
            prescan.TraverseStmt(fd->getBody());

            ExprLoweringVisitor visitor(ctx, prescan, fd->getNameAsString());
            visitor.TraverseStmt(fd->getBody());
        } else if (auto* vd = llvm::dyn_cast<clang::VarDecl>(d)) {
            if (vd->hasInit() && !vd->getType().isConstQualified()) {
                // Only rewrite non-stripped global initializers (if any remain).
                PreScanVisitor prescan(ctx);
                prescan.TraverseStmt(vd->getInit());

                ExprLoweringVisitor visitor(ctx, prescan, "");
                visitor.TraverseStmt(vd->getInit());
            }
        }
    }
}

}  // namespace bof3
