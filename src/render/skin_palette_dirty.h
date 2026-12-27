#pragma once

// Per-frame-slot record of the skin palette matrix ranges that still need an
// upload. M25-02 first tracked a single union [first, end); when the prototype
// at the front and a duplicate at the tail both animate, that union spans the
// whole storage. This keeps up to kMaxSpans disjoint sorted spans so only the
// ranges that actually moved are copied, collapsing to one bounding span as a
// bounded fallback when a frame scatters more edits than the cap.

#include <algorithm>
#include <array>
#include <cstdint>

namespace mr {

struct SkinPaletteDirty
{
    struct Span
    {
        std::uint32_t first = 0;
        std::uint32_t end = 0;
    };

    static constexpr std::uint32_t kMaxSpans = 16;

    std::array<Span, kMaxSpans> spans{};
    std::uint32_t count = 0;
    bool collapsed = false;
    std::uint32_t collapsedFirst = 0;
    std::uint32_t collapsedEnd = 0;

    bool empty() const { return !collapsed && count == 0; }

    void clear()
    {
        count = 0;
        collapsed = false;
        collapsedFirst = 0;
        collapsedEnd = 0;
    }

    void setAll(std::uint32_t size)
    {
        count = 0;
        collapsed = false;
        collapsedFirst = 0;
        collapsedEnd = 0;
        if (size > 0) {
            spans[0] = { 0, size };
            count = 1;
        }
    }

    // Adds [begin, finish), merging with overlapping or touching spans.
    void include(std::uint32_t begin, std::uint32_t finish)
    {
        if (begin >= finish) {
            return;
        }
        if (collapsed) {
            collapsedFirst = std::min(collapsedFirst, begin);
            collapsedEnd = std::max(collapsedEnd, finish);
            return;
        }
        std::uint32_t pos = 0;
        while (pos < count && spans[pos].end < begin) {
            ++pos;
        }
        std::uint32_t mergedFirst = begin;
        std::uint32_t mergedEnd = finish;
        std::uint32_t removeEnd = pos;
        while (removeEnd < count && spans[removeEnd].first <= mergedEnd) {
            mergedFirst = std::min(mergedFirst, spans[removeEnd].first);
            mergedEnd = std::max(mergedEnd, spans[removeEnd].end);
            ++removeEnd;
        }
        const std::uint32_t removed = removeEnd - pos;
        if (removed == 0) {
            if (count == kMaxSpans) {
                collapsed = true;
                collapsedFirst = std::min(spans[0].first, begin);
                collapsedEnd = std::max(spans[count - 1].end, finish);
                count = 0;
                return;
            }
            for (std::uint32_t i = count; i > pos; --i) {
                spans[i] = spans[i - 1];
            }
            spans[pos] = { begin, finish };
            ++count;
            return;
        }
        spans[pos] = { mergedFirst, mergedEnd };
        const std::uint32_t shift = removed - 1;
        for (std::uint32_t i = pos + 1; i + shift < count; ++i) {
            spans[i] = spans[i + shift];
        }
        count -= shift;
    }

    // Drops anything at or past the current storage size (a shrink between
    // frames may have raced with edits recorded before the resize).
    void clampTo(std::uint32_t size)
    {
        if (collapsed) {
            collapsedEnd = std::min(collapsedEnd, size);
            if (collapsedFirst >= collapsedEnd) {
                clear();
            }
            return;
        }
        std::uint32_t out = 0;
        for (std::uint32_t i = 0; i < count; ++i) {
            Span span = spans[i];
            if (span.first >= size) {
                continue;
            }
            span.end = std::min(span.end, size);
            if (span.first < span.end) {
                spans[out++] = span;
            }
        }
        count = out;
    }

    std::uint32_t totalMatrices() const
    {
        if (collapsed) {
            return collapsedEnd - collapsedFirst;
        }
        std::uint32_t total = 0;
        for (std::uint32_t i = 0; i < count; ++i) {
            total += spans[i].end - spans[i].first;
        }
        return total;
    }

    std::uint32_t spanCount() const { return collapsed ? 1u : count; }

    Span spanAt(std::uint32_t index) const
    {
        if (collapsed) {
            return { collapsedFirst, collapsedEnd };
        }
        return spans[index];
    }
};

} // namespace mr
