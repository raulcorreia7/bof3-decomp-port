/* SPDX-License-Identifier: MIT */
#include "psx/psyq_libc.h"

#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string_view>

namespace
{
constexpr std::size_t kMaxFormattedLength = 128;
constexpr std::size_t kFallbackBufferSize = 256;
constexpr unsigned kDecBase = 10;
constexpr unsigned kHexBase = 16;
constexpr std::size_t kMaxDigits = 64;

struct Writer
{
    char* dst;
    std::size_t len = 0;

    void Put(char ch)
    {
        if (len < kMaxFormattedLength)
        {
            dst[len] = ch;
            ++len;
        }
    }

    void PutStr(std::string_view text)
    {
        for (const char ch : text)
        {
            Put(ch);
        }
    }

    void Pad(char ch, int count)
    {
        for (int i = 0; i < count; ++i)
        {
            Put(ch);
        }
    }

    void Finish() const
    {
        dst[len] = '\0';
    }
};

struct Spec
{
    bool left = false;
    bool zero = false;
    bool plus = false;
    bool space = false;
    int width = 0;
    char conv = '\0';
    bool valid = false;
};

bool IsDigit(char ch)
{
    return ch >= '0' && ch <= '9';
}

bool IsLengthModifier(char ch)
{
    return ch == 'h' || ch == 'l' || ch == 'j' || ch == 'z' || ch == 't' || ch == 'L';
}

bool IsSupportedConv(char ch)
{
    return ch == 'd' || ch == 'i' || ch == 'u' || ch == 'x' || ch == 'X' || ch == 'c' || ch == 's';
}

Spec ParseSpec(const char*& p)
{
    Spec spec{};
    while (*p == '-' || *p == '+' || *p == ' ' || *p == '0')
    {
        spec.left = spec.left || *p == '-';
        spec.plus = spec.plus || *p == '+';
        spec.space = spec.space || *p == ' ';
        spec.zero = spec.zero || *p == '0';
        ++p;
    }
    if (*p == '*')
    {
        return spec;
    }
    while (IsDigit(*p))
    {
        spec.width = (spec.width * static_cast<int>(kDecBase)) + (*p - '0');
        ++p;
    }
    if (IsLengthModifier(*p))
    {
        return spec;
    }
    spec.conv = *p;
    if (*p != '\0')
    {
        ++p;
    }
    spec.valid = IsSupportedConv(spec.conv);
    return spec;
}

char SignChar(const Spec& spec, bool neg)
{
    if (neg)
    {
        return '-';
    }
    if (spec.plus)
    {
        return '+';
    }
    return spec.space ? ' ' : '\0';
}

std::size_t FillRevDigits(std::array<char, kMaxDigits>& rev, unsigned long long mag, unsigned base,
                          bool upper)
{
    constexpr std::string_view kLowerDigits = "0123456789abcdef";
    constexpr std::string_view kUpperDigits = "0123456789ABCDEF";
    const std::string_view digits = upper ? kUpperDigits : kLowerDigits;
    std::size_t count = 0;
    do
    {
        const auto digit = static_cast<unsigned>(mag % base);
        rev[count] = digits[digit];
        ++count;
        mag /= base;
    } while (mag != 0);
    return count;
}

void EmitSignAndPad(Writer& w, const Spec& spec, char sign, int pad)
{
    if (!spec.left && spec.zero)
    {
        if (sign != '\0')
        {
            w.Put(sign);
        }
        w.Pad('0', pad);
        return;
    }
    if (!spec.left)
    {
        w.Pad(' ', pad);
    }
    if (sign != '\0')
    {
        w.Put(sign);
    }
}

void WriteUnsigned(Writer& w, unsigned long long mag, unsigned base, bool upper, const Spec& spec,
                   bool neg)
{
    std::array<char, kMaxDigits> rev{};
    const std::size_t count = FillRevDigits(rev, mag, base, upper);
    const char sign = SignChar(spec, neg);
    const int core = static_cast<int>(count) + (sign != '\0' ? 1 : 0);
    const int pad = spec.width > core ? spec.width - core : 0;
    EmitSignAndPad(w, spec, sign, pad);
    for (std::size_t i = count; i > 0; --i)
    {
        w.Put(rev[i - 1]);
    }
    if (spec.left)
    {
        w.Pad(' ', pad);
    }
}

void WriteCharPadded(Writer& w, char ch, const Spec& spec)
{
    const int pad = spec.width > 1 ? spec.width - 1 : 0;
    if (!spec.left)
    {
        w.Pad(' ', pad);
    }
    w.Put(ch);
    if (spec.left)
    {
        w.Pad(' ', pad);
    }
}

void WriteStringPadded(Writer& w, const char* text, const Spec& spec)
{
    const std::string_view view(text != nullptr ? text : "");
    const std::size_t width = spec.width > 0 ? static_cast<std::size_t>(spec.width) : 0;
    const int pad =
        width > view.size() ? static_cast<int>(width - view.size()) : 0;
    if (!spec.left)
    {
        w.Pad(' ', pad);
    }
    w.PutStr(view);
    if (spec.left)
    {
        w.Pad(' ', pad);
    }
}

bool WriteConversion(Writer& w, const Spec& spec, va_list& ap)
{
    switch (spec.conv)
    {
        case 'd':
        case 'i': {
            const int value = va_arg(ap, int);
            const bool neg = value < 0;
            const auto mag = neg ? static_cast<unsigned long long>(-static_cast<long long>(value))
                                 : static_cast<unsigned long long>(value);
            WriteUnsigned(w, mag, kDecBase, false, spec, neg);
            return true;
        }
        case 'u':
            WriteUnsigned(w, va_arg(ap, unsigned int), kDecBase, false, spec, false);
            return true;
        case 'x':
            WriteUnsigned(w, va_arg(ap, unsigned int), kHexBase, false, spec, false);
            return true;
        case 'X':
            WriteUnsigned(w, va_arg(ap, unsigned int), kHexBase, true, spec, false);
            return true;
        case 'c':
            WriteCharPadded(w, static_cast<char>(va_arg(ap, int)), spec);
            return true;
        case 's':
            WriteStringPadded(w, va_arg(ap, const char*), spec);
            return true;
        default:
            return false;
    }
}

int FormatFallback(char* dst, const char* fmt, va_list ap)
{
    std::array<char, kFallbackBufferSize> tmp{};
    const int n = std::vsnprintf(tmp.data(), tmp.size(), fmt, ap);
    if (n < 0)
    {
        dst[0] = '\0';
        return -1;
    }
    const std::size_t out =
        std::min({static_cast<std::size_t>(n), kMaxFormattedLength, tmp.size() - 1});
    std::memcpy(dst, tmp.data(), out);
    dst[out] = '\0';
    return static_cast<int>(out);
}
} // namespace

extern "C" int PsxLibc_Abs(int x)
{
    const auto ux = static_cast<unsigned>(x);
    return static_cast<int>(x < 0 ? 0U - ux : ux);
}

extern "C" void* PsxLibc_Memcpy(void* dst, const void* src, size_t n)
{
    if (dst == nullptr || src == nullptr || n == 0)
    {
        return dst;
    }
    return std::memmove(dst, src, n);
}

extern "C" void* PsxLibc_Memmove(void* dst, const void* src, size_t n)
{
    if (dst == nullptr || src == nullptr || n == 0)
    {
        return dst;
    }
    return std::memmove(dst, src, n);
}

extern "C" void* PsxLibc_Memset(void* dst, int c, size_t n)
{
    if (dst == nullptr || n == 0)
    {
        return dst;
    }
    return std::memset(dst, c, n);
}

extern "C" size_t PsxLibc_StrLen(const char* s)
{
    return s != nullptr ? std::strlen(s) : 0;
}

extern "C" char* PsxLibc_StrCpy(char* dst, const char* src)
{
    if (dst == nullptr || src == nullptr)
    {
        return dst;
    }
    char* out = dst;
    while ((*out = *src) != '\0')
    {
        ++out;
        ++src;
    }
    return dst;
}

extern "C" char* PsxLibc_StrNCpy(char* dst, const char* src, size_t n)
{
    if (dst == nullptr || src == nullptr || n == 0)
    {
        return dst;
    }
    return std::strncpy(dst, src, n);
}

extern "C" char* PsxLibc_StrCat(char* dst, const char* src)
{
    if (dst == nullptr || src == nullptr)
    {
        return dst;
    }
    char* out = dst;
    while (*out != '\0')
    {
        ++out;
    }
    while ((*out = *src) != '\0')
    {
        ++out;
        ++src;
    }
    return dst;
}

extern "C" int PsxLibc_StrCmp(const char* a, const char* b)
{
    return std::strcmp(a != nullptr ? a : "", b != nullptr ? b : "");
}

extern "C" int PsxLibc_StrNCmp(const char* a, const char* b, size_t n)
{
    if (n == 0)
    {
        return 0;
    }
    return std::strncmp(a != nullptr ? a : "", b != nullptr ? b : "", n);
}

extern "C" int PsxLibc_Sprintf(char* dst, const char* fmt, ...)
{
    if (dst == nullptr || fmt == nullptr)
    {
        if (dst != nullptr)
        {
            dst[0] = '\0';
        }
        return -1;
    }
    va_list ap;
    va_start(ap, fmt);
    va_list fallback;
    va_copy(fallback, ap);
    Writer w{dst};
    const char* p = fmt;
    bool failed = false;
    while (*p != '\0' && !failed)
    {
        if (*p != '%')
        {
            w.Put(*p);
            ++p;
            continue;
        }
        ++p;
        if (*p == '%')
        {
            w.Put('%');
            ++p;
            continue;
        }
        const Spec spec = ParseSpec(p);
        failed = !spec.valid || !WriteConversion(w, spec, ap);
    }
    va_end(ap);
    if (failed)
    {
        const int result = FormatFallback(dst, fmt, fallback);
        va_end(fallback);
        return result;
    }
    va_end(fallback);
    w.Finish();
    return static_cast<int>(w.len);
}
