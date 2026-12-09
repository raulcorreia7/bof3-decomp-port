#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace machine
{

struct ImageFunction
{
    std::uint32_t address = 0;
    std::uint32_t size = 0;
    const char* name = nullptr;
    const void* native = nullptr;
    const void* const* native_slot = nullptr;
    const void** import_slot = nullptr;

    [[nodiscard]] const void* ResolvedNative() const
    {
        if (native != nullptr)
        {
            return native;
        }
        return native_slot != nullptr ? *native_slot : nullptr;
    }

    [[nodiscard]] bool HasBody() const { return ResolvedNative() != nullptr; }
};

struct OverlayDataBinding
{
    void* dest = nullptr;
    const void* src = nullptr;
    std::size_t size = 0;
    const void* const* src_slot = nullptr;
    const std::size_t* size_slot = nullptr;

    [[nodiscard]] const void* ResolvedSrc() const noexcept
    {
        return src != nullptr ? src : (src_slot != nullptr ? *src_slot : nullptr);
    }

    [[nodiscard]] std::size_t ResolvedSize() const noexcept
    {
        return size_slot != nullptr ? *size_slot : size;
    }
};

struct StateRegion
{
    void* ptr = nullptr;
    std::size_t size = 0;
    void* const* ptr_slot = nullptr;
    const std::size_t* size_slot = nullptr;

    [[nodiscard]] void* ResolvedPtr() const noexcept
    {
        return ptr != nullptr ? ptr : (ptr_slot != nullptr ? *ptr_slot : nullptr);
    }

    [[nodiscard]] std::size_t ResolvedSize() const noexcept
    {
        return size_slot != nullptr ? *size_slot : size;
    }
};

struct StatePointerSpan
{
    std::uint32_t region_index = 0;
    std::uint32_t base_offset = 0;
    std::uint32_t stride = 0;
    std::uint32_t count = 1;
};

struct ProgramImage
{
    const char* name = nullptr;
    const char* disc_id = nullptr;
    std::span<const ImageFunction> functions{};
    std::span<const OverlayDataBinding> data_bindings{};
    std::span<const StateRegion> mutable_regions{};
    std::uint32_t destination = 0;
    std::uint32_t first_word = 0;
    std::uint32_t code_begin = 0;
    std::uint32_t code_end = 0;
    bool is_resident = false;

    [[nodiscard]] bool HasCodeRange() const { return code_end > code_begin; }

    [[nodiscard]] bool IsActivatable() const { return HasCodeRange() || !data_bindings.empty(); }
};

} // namespace machine
