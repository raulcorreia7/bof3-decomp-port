#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace core
{

[[nodiscard]] bool XorRleEncode(std::span<const std::uint8_t> base,
                                std::span<const std::uint8_t> target,
                                std::vector<std::uint8_t>& out_delta);

[[nodiscard]] bool XorRleDecode(std::span<const std::uint8_t> base,
                                std::span<const std::uint8_t> delta,
                                std::vector<std::uint8_t>& out_target);

[[nodiscard]] bool XorRleApplyInPlace(std::span<std::uint8_t> state,
                                      std::span<const std::uint8_t> delta);

class CLZ4DeltaCodec
{
public:
    CLZ4DeltaCodec();

    void Reserve(std::size_t raw_bytes);

    [[nodiscard]] bool Encode(std::span<const std::uint8_t> base,
                              std::span<const std::uint8_t> target,
                              std::vector<std::uint8_t>& out_delta);

    [[nodiscard]] bool Compress(std::span<const std::uint8_t> raw,
                                std::vector<std::uint8_t>& out_compressed);

    [[nodiscard]] static bool Decompress(std::span<const std::uint8_t> compressed,
                                         std::vector<std::uint8_t>& out_raw);

    [[nodiscard]] bool ApplyInPlace(std::span<std::uint8_t> state,
                                    std::span<const std::uint8_t> delta) const;

    [[nodiscard]] bool Decode(std::span<const std::uint8_t> base,
                              std::span<const std::uint8_t> delta,
                              std::vector<std::uint8_t>& out_target) const;

private:
    std::vector<std::uint64_t> m_lz4_state;
    mutable std::vector<std::uint8_t> m_xor_scratch;
    std::vector<std::uint8_t> m_compress_scratch;
};

} // namespace core
