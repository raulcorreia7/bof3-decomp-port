#include "patcher.h"

#include <algorithm>

namespace bof3 {

void SpanPatcher::Replace(size_t start, size_t end, std::string replacement, int priority) {
    if (start > end || end > source_.size()) {
        return;
    }
    SpanEdit e;
    e.start = start;
    e.end = end;
    e.replacement = std::move(replacement);
    e.priority = priority;
    e.before_outer = false;
    e.seq = next_seq_++;
    edits_.push_back(std::move(e));
}

void SpanPatcher::InsertBefore(size_t offset, std::string text, int priority) {
    if (offset > source_.size()) {
        return;
    }
    SpanEdit e;
    e.start = offset;
    e.end = offset;
    e.replacement = std::move(text);
    e.priority = priority;
    e.before_outer = true;
    e.seq = next_seq_++;
    edits_.push_back(std::move(e));
}

void SpanPatcher::InsertAfter(size_t offset, std::string text, int priority) {
    if (offset > source_.size()) {
        return;
    }
    SpanEdit e;
    e.start = offset;
    e.end = offset;
    e.replacement = std::move(text);
    e.priority = priority;
    e.before_outer = false;
    e.seq = next_seq_++;
    edits_.push_back(std::move(e));
}

std::string SpanPatcher::RenderRange(size_t start, size_t end, bool exclude_exact) const {
    if (start > end || end > source_.size()) {
        return {};
    }

    std::vector<const SpanEdit*> local;
    local.reserve(edits_.size());
    for (const auto& e : edits_) {
        if (e.start < start || e.end > end) {
            continue;
        }
        if (exclude_exact && e.start == start && e.end == end) {
            continue;
        }
        local.push_back(&e);
    }

    std::sort(local.begin(), local.end(), [](const SpanEdit* a, const SpanEdit* b) {
        if (a->start != b->start) {
            return a->start < b->start;
        }
        bool a_before_ins = (a->start == a->end) && a->before_outer;
        bool b_before_ins = (b->start == b->end) && b->before_outer;
        if (a_before_ins != b_before_ins) {
            return a_before_ins > b_before_ins;
        }
        bool a_after_ins = (a->start == a->end) && !a->before_outer;
        bool b_after_ins = (b->start == b->end) && !b->before_outer;
        if (a_after_ins != b_after_ins) {
            return a_after_ins < b_after_ins;
        }
        if (a->end != b->end) {
            return a->end > b->end;
        }
        if (a->priority != b->priority) {
            return a->priority > b->priority;
        }
        return a->seq > b->seq;
    });

    std::string out;
    out.reserve(end - start + 64);
    size_t cursor = start;
    for (const SpanEdit* e : local) {
        if (e->start < cursor) {
            // Covered by an outer replacement edit that already incorporated this child.
            continue;
        }
        if (e->start == e->end && e->start == cursor) {
            out.append(e->replacement);
            continue;
        }
        out.append(source_, cursor, e->start - cursor);
        out.append(e->replacement);
        cursor = e->end;
    }
    if (cursor < end) {
        out.append(source_, cursor, end - cursor);
    }
    return out;
}

std::string SpanPatcher::ApplyAll() const {
    return RenderRange(0, source_.size(), /*exclude_exact=*/false);
}

}  // namespace bof3
