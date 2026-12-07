#include "sha1.h"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace bof3::disc {
namespace {
constexpr std::size_t kBlockSize = 64;
constexpr std::size_t kLengthSize = 8;
constexpr std::size_t kRounds = 80;
constexpr std::uint8_t kPadByte = 0x80;
constexpr std::array<std::uint32_t, 5> kInitial = {0x67452301U, 0xEFCDAB89U, 0x98BADCFEU,
                                                   0x10325476U, 0xC3D2E1F0U};
constexpr std::array<std::uint32_t, 4> kRoundConstants = {0x5A827999U, 0x6ED9EBA1U, 0x8F1BBCDCU,
                                                          0xCA62C1D6U};

using State = std::array<std::uint32_t, 5>;

std::uint32_t ReadBe32(const std::uint8_t* bytes) {
    return (static_cast<std::uint32_t>(bytes[0]) << 24) |
           (static_cast<std::uint32_t>(bytes[1]) << 16) |
           (static_cast<std::uint32_t>(bytes[2]) << 8) | bytes[3];
}

std::uint32_t Mix(std::size_t t, std::uint32_t b, std::uint32_t c, std::uint32_t d) {
    const std::size_t quarter = t / 20;
    if (quarter == 0) {
        return ((b & c) | (~b & d)) + kRoundConstants[0];
    }
    if (quarter == 2) {
        return ((b & c) | (b & d) | (c & d)) + kRoundConstants[2];
    }
    return (b ^ c ^ d) + kRoundConstants[quarter];
}

void Compress(State& state, const std::uint8_t* block) {
    std::array<std::uint32_t, kRounds> w{};
    for (std::size_t t = 0; t < 16; ++t) {
        w[t] = ReadBe32(block + (4 * t));
    }
    for (std::size_t t = 16; t < kRounds; ++t) {
        w[t] = std::rotl(w[t - 3] ^ w[t - 8] ^ w[t - 14] ^ w[t - 16], 1);
    }

    auto [a, b, c, d, e] = state;
    for (std::size_t t = 0; t < kRounds; ++t) {
        const std::uint32_t next = std::rotl(a, 5) + Mix(t, b, c, d) + e + w[t];
        e = d;
        d = c;
        c = std::rotl(b, 30);
        b = a;
        a = next;
    }

    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
}

std::vector<std::uint8_t> FinalBlocks(std::span<const std::uint8_t> tail, std::uint64_t length) {
    std::vector<std::uint8_t> blocks(tail.begin(), tail.end());
    blocks.push_back(kPadByte);
    while (blocks.size() % kBlockSize != kBlockSize - kLengthSize) {
        blocks.push_back(0);
    }
    const std::uint64_t bits = length * 8;
    for (std::size_t i = 0; i < kLengthSize; ++i) {
        blocks.push_back(static_cast<std::uint8_t>(bits >> (8 * (kLengthSize - 1 - i))));
    }
    return blocks;
}

}

std::array<std::uint8_t, kSha1Size> Sha1(std::span<const std::uint8_t> data) {
    State state = kInitial;
    const std::size_t whole = data.size() / kBlockSize * kBlockSize;
    for (std::size_t offset = 0; offset < whole; offset += kBlockSize) {
        Compress(state, data.data() + offset);
    }
    const auto last = FinalBlocks(data.subspan(whole), data.size());
    for (std::size_t offset = 0; offset < last.size(); offset += kBlockSize) {
        Compress(state, last.data() + offset);
    }

    std::array<std::uint8_t, kSha1Size> digest{};
    for (std::size_t i = 0; i < digest.size(); ++i) {
        digest[i] = static_cast<std::uint8_t>(state[i / 4] >> (24 - (8 * (i % 4))));
    }
    return digest;
}

}
