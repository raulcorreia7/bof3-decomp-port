#include "game/native_runtime.h"

#include "machine/images.h"
#include "machine/overlay_registry.h"
#include "native_slots.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// NOLINTBEGIN(readability-identifier-naming)
extern "C" std::uint32_t* Bof3NativeEmiStepPtr(void);

// NOLINTEND(readability-identifier-naming)

namespace bof3
{
namespace
{

struct RegionIndexEntry
{
    std::uintptr_t begin = 0U;
    std::uintptr_t end = 0U;
    std::uint32_t region_index = 0U;
};

struct NativeTables
{
    std::vector<machine::ProgramImage> images;
    std::vector<machine::StateRegion> regions;
    std::vector<machine::StatePointerSpan> pointers;
};

void AppendImageRegions(const NativeImage& img, std::vector<machine::StateRegion>& regions,
                        std::vector<RegionIndexEntry>& index)
{
    for (int c = 0; c < img.state_chunk_count; ++c)
    {
        const NativeStateChunk& chunk = img.state_chunks[c];
        for (int r = 0; r < chunk.count; ++r)
        {
            const NativeStateRegion& reg = chunk.regions[r];
            if (reg.ptr == nullptr || reg.size == 0UL)
            {
                continue;
            }
            const auto reg_idx = static_cast<std::uint32_t>(regions.size());
            const auto size = static_cast<std::size_t>(reg.size);
            regions.push_back(machine::StateRegion{.ptr = reg.ptr, .size = size});
            const auto begin = reinterpret_cast<std::uintptr_t>(reg.ptr);
            index.push_back({.begin = begin, .end = begin + size, .region_index = reg_idx});
        }
    }
}

void AppendPointerSpan(const NativePointerSpan& span, std::span<const RegionIndexEntry> index,
                       std::vector<machine::StatePointerSpan>& out)
{
    if (span.base == nullptr || span.count == 0UL)
    {
        return;
    }
    const auto base_addr = reinterpret_cast<std::uintptr_t>(span.base);
    const auto it = std::ranges::upper_bound(index, base_addr, {}, &RegionIndexEntry::begin);
    if (it == index.begin())
    {
        return;
    }
    const RegionIndexEntry& entry = *(it - 1);
    if (base_addr < entry.begin || base_addr >= entry.end)
    {
        return;
    }
    const auto base_offset = static_cast<std::size_t>(base_addr - entry.begin) +
                             static_cast<std::size_t>(span.field_offset);
    out.push_back(machine::StatePointerSpan{
        .region_index = entry.region_index,
        .base_offset = static_cast<std::uint32_t>(base_offset),
        .stride = static_cast<std::uint32_t>(span.stride),
        .count = static_cast<std::uint32_t>(span.count),
    });
}

void AppendImagePointers(const NativeImage& img, std::span<const RegionIndexEntry> index,
                         std::vector<machine::StatePointerSpan>& out)
{
    for (int c = 0; c < img.pointer_chunk_count; ++c)
    {
        const NativePointerChunk& chunk = img.pointer_chunks[c];
        for (int s = 0; s < chunk.count; ++s)
        {
            AppendPointerSpan(chunk.spans[s], index, out);
        }
    }
}

NativeTables BuildNativeTables()
{
    native_state_capture_init();

    NativeTables tables;
    tables.images.reserve(static_cast<std::size_t>(native_image_count));
    std::vector<RegionIndexEntry> index;
    for (int i = 0; i < native_image_count; ++i)
    {
        const NativeImage& img = native_images[i];
        tables.images.push_back(machine::ProgramImage{
            .name = img.id,
            .disc_id = img.disc_id,
            .destination = static_cast<std::uint32_t>(img.lo),
            .first_word = static_cast<std::uint32_t>(img.module_id),
            .code_begin = static_cast<std::uint32_t>(img.lo),
            .code_end = static_cast<std::uint32_t>(img.hi),
            .is_resident = img.is_resident != 0,
        });
        AppendImageRegions(img, tables.regions, index);
    }

    std::ranges::sort(index, {}, &RegionIndexEntry::begin);
    for (int i = 0; i < native_image_count; ++i)
    {
        AppendImagePointers(native_images[i], index, tables.pointers);
    }
    return tables;
}

const NativeTables& Tables()
{
    static const NativeTables s_tables = BuildNativeTables();
    return s_tables;
}

void OnSlotActivate(std::uint32_t index, bool reset_mutable)
{
    const int image = static_cast<int>(index);
    if (image < 0 || image >= native_image_count)
    {
        return;
    }
    if (reset_mutable && native_images[image].is_resident == 0)
    {
        native_image_reset(image);
    }
    native_slot_load(image);
}

void OnSlotForget(std::uint32_t index)
{
    native_slot_unload(static_cast<int>(index));
}

void OnSlotForgetAll()
{
    native_slot_reset();
}

} // namespace

std::span<const machine::ProgramImage> NativeProgramImages()
{
    return Tables().images;
}

std::span<const machine::StateRegion> NativeStateRegions()
{
    return Tables().regions;
}

std::span<const machine::StatePointerSpan> NativePointerSpans()
{
    return Tables().pointers;
}

machine::OverlayRegistry::SlotHooks NativeSlotHooks()
{
    return {
        .on_activate = &OnSlotActivate,
        .on_forget = &OnSlotForget,
        .on_forget_all = &OnSlotForgetAll,
    };
}

std::uint32_t* NativeEmiStepPtr()
{
    return Bof3NativeEmiStepPtr();
}

void NativeResetAll()
{
    native_state_reset_all();
}

} // namespace bof3
