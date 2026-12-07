#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace bof3 {

struct SpanEdit {
    size_t start = 0;
    size_t end = 0;
    std::string replacement;
    int priority = 0;
    bool before_outer = false;
    size_t seq = 0;
};

// Hierarchical composable span patcher.
//
// Edits are recorded against byte offsets of the immutable original source buffer.
// Outer AST nodes can render already-rewritten child subtrees via RenderRange()
// and then register a single encompassing edit that supersedes its children,
// eliminating overlapping-edit hazards in clang::Rewriter.
class SpanPatcher {
public:
    explicit SpanPatcher(const std::string& source) : source_(source) {}

    void Replace(size_t start, size_t end, std::string replacement, int priority = 0);
    void InsertBefore(size_t offset, std::string text, int priority = 0);
    void InsertAfter(size_t offset, std::string text, int priority = 0);

    // Render source_[start..end) with all recorded edits strictly inside [start, end]
    // applied. If `exclude_exact` is true, an edit covering the exact span [start, end)
    // is excluded (so an outer rewrite can render its own original slice with only
    // child edits applied).
    std::string RenderRange(size_t start, size_t end, bool exclude_exact = true) const;

    // Apply all recorded edits across the full source buffer.
    std::string ApplyAll() const;

    const std::string& Source() const { return source_; }

    size_t EditCount() const { return edits_.size(); }

private:
    const std::string& source_;
    std::vector<SpanEdit> edits_;
    size_t next_seq_ = 0;
};

}  // namespace bof3
