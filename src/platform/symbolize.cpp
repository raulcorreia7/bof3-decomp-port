#include "platform/platform.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <ios>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#if CORE_PLATFORM_LINUX
#include <cxxabi.h>
#include <elf.h>
#include <link.h>
#include <unistd.h>
#elif CORE_PLATFORM_MACOS
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#elif CORE_PLATFORM_WINDOWS
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
// clang-format off
#include <windows.h>
#include <psapi.h>
// clang-format on
#endif

namespace core
{
namespace
{

#if CORE_PLATFORM_LINUX
constexpr unsigned kHexShiftBits = 4U;
constexpr unsigned kHexNibbleMask = 0xFU;
constexpr std::size_t kExePathBufSize = 4096U;
constexpr std::size_t kMaxElfNoteBytes = std::size_t{64U} * 1024U;
constexpr std::size_t kNoteAlignBytes = 4U;
constexpr std::size_t kGnuNoteNameBytes = 4U;
constexpr std::uintptr_t kMaxZeroSizeFuncSpan = 0x10000U;
constexpr std::string_view kLowerHexDigits = "0123456789abcdef";

struct ElfFuncSymbol
{
    std::uintptr_t addr = 0U;
    std::uintptr_t size = 0U;
    std::uint32_t name_off = 0U;
};

struct ElfExecRange
{
    std::uintptr_t begin = 0U;
    std::uintptr_t end = 0U;
};

struct ElfImageData
{
    std::string build_id;
    std::uintptr_t min_load_vaddr = 0U;
    bool has_load_vaddr = false;
    bool is_pie = false;
    std::vector<ElfExecRange> exec_ranges;
    std::vector<ElfFuncSymbol> funcs;
    std::string strtab;
};

struct MainModuleSearch
{
    std::uintptr_t module_base = 0U;
    std::uintptr_t module_end = 0U;
    bool found = false;
};

int FindMainModuleCallback(dl_phdr_info* info, [[maybe_unused]] std::size_t size, void* data)
{
    auto* out = static_cast<MainModuleSearch*>(data);
    if (info == nullptr || info->dlpi_phdr == nullptr || out == nullptr)
    {
        return 0;
    }
    std::uintptr_t min_vaddr = std::numeric_limits<std::uintptr_t>::max();
    std::uintptr_t max_vaddr = 0U;
    bool has_load = false;
    for (ElfW(Half) i = 0; i < info->dlpi_phnum; ++i)
    {
        const ElfW(Phdr) & ph = info->dlpi_phdr[i];
        if (ph.p_type != PT_LOAD)
        {
            continue;
        }
        const auto vaddr = static_cast<std::uintptr_t>(ph.p_vaddr);
        min_vaddr = std::min(min_vaddr, vaddr);
        max_vaddr = std::max(max_vaddr, vaddr + static_cast<std::uintptr_t>(ph.p_memsz));
        has_load = true;
    }
    if (has_load)
    {
        const auto bias = static_cast<std::uintptr_t>(info->dlpi_addr);
        out->module_base = bias + min_vaddr;
        out->module_end = bias + max_vaddr;
        out->found = true;
    }
    return 1;
}

std::string ReadProcSelfExePath()
{
    std::array<char, kExePathBufSize> buf{};
    const auto len = readlink("/proc/self/exe", buf.data(), buf.size() - 1U);
    if (len <= 0)
    {
        return {};
    }
    return {buf.data(), static_cast<std::size_t>(len)};
}

constexpr unsigned char ElfSymbolType(unsigned char info) noexcept
{
#if CORE_PTR32
    return ELF32_ST_TYPE(info);
#else
    return ELF64_ST_TYPE(info);
#endif
}

constexpr std::size_t AlignUp4(std::size_t n) noexcept
{
    return (n + (kNoteAlignBytes - 1U)) & ~(kNoteAlignBytes - 1U);
}

bool ReadFileSlice(std::ifstream& in, std::uint64_t file_size, std::uint64_t offset,
                   std::span<char> dst)
{
    if (offset > file_size || dst.size() > (file_size - offset))
    {
        return false;
    }
    in.clear();
    in.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!in.good())
    {
        return false;
    }
    in.read(dst.data(), static_cast<std::streamsize>(dst.size()));
    return in.gcount() == static_cast<std::streamsize>(dst.size());
}

std::string FormatHexLower(std::span<const char> bytes)
{
    std::string out;
    out.reserve(bytes.size() * 2U);
    for (const char ch : bytes)
    {
        const auto byte = static_cast<unsigned>(static_cast<unsigned char>(ch));
        out.push_back(kLowerHexDigits[(byte >> kHexShiftBits) & kHexNibbleMask]);
        out.push_back(kLowerHexDigits[byte & kHexNibbleMask]);
    }
    return out;
}

std::string ParseBuildIdNote(std::span<const char> bytes)
{
    std::size_t pos = 0U;
    while (pos + sizeof(ElfW(Nhdr)) <= bytes.size())
    {
        ElfW(Nhdr) nhdr{};
        std::memcpy(&nhdr, bytes.data() + pos, sizeof(nhdr));
        pos += sizeof(nhdr);
        const std::size_t name_padded = AlignUp4(static_cast<std::size_t>(nhdr.n_namesz));
        const std::size_t desc_padded = AlignUp4(static_cast<std::size_t>(nhdr.n_descsz));
        if (name_padded > bytes.size() - pos || desc_padded > bytes.size() - pos - name_padded)
        {
            break;
        }
        const bool is_gnu_build_id =
            nhdr.n_type == NT_GNU_BUILD_ID && nhdr.n_namesz == kGnuNoteNameBytes &&
            std::memcmp(bytes.data() + pos, "GNU\0", kGnuNoteNameBytes) == 0;
        if (is_gnu_build_id && nhdr.n_descsz > 0U)
        {
            return FormatHexLower(
                bytes.subspan(pos + name_padded, static_cast<std::size_t>(nhdr.n_descsz)));
        }
        pos += name_padded + desc_padded;
    }
    return {};
}

bool ValidateElfHeader(const ElfW(Ehdr) & ehdr) noexcept
{
    if (std::memcmp(ehdr.e_ident, ELFMAG, SELFMAG) != 0)
    {
        return false;
    }
    const unsigned char expected_class = CORE_PTR32 ? ELFCLASS32 : ELFCLASS64;
    if (ehdr.e_ident[EI_CLASS] != expected_class)
    {
        return false;
    }
    return ehdr.e_phentsize == sizeof(ElfW(Phdr)) && ehdr.e_shentsize == sizeof(ElfW(Shdr));
}

bool ReadElfSegments(std::ifstream& in, std::uint64_t file_size, const ElfW(Ehdr) & ehdr,
                     ElfImageData& out)
{
    out.is_pie = (ehdr.e_type == ET_DYN);
    if (ehdr.e_phnum == 0U || ehdr.e_phoff == 0U)
    {
        return true;
    }
    std::vector<ElfW(Phdr)> phdrs(ehdr.e_phnum);
    const std::span<char> raw(reinterpret_cast<char*>(phdrs.data()),
                              phdrs.size() * sizeof(ElfW(Phdr)));
    if (!ReadFileSlice(in, file_size, ehdr.e_phoff, raw))
    {
        return false;
    }
    for (const ElfW(Phdr) & ph : phdrs)
    {
        if (ph.p_type != PT_LOAD)
        {
            continue;
        }
        const auto vaddr = static_cast<std::uintptr_t>(ph.p_vaddr);
        if (!out.has_load_vaddr || vaddr < out.min_load_vaddr)
        {
            out.min_load_vaddr = vaddr;
            out.has_load_vaddr = true;
        }
        if ((ph.p_flags & PF_X) != 0U && ph.p_memsz > 0U)
        {
            out.exec_ranges.push_back(ElfExecRange{
                .begin = vaddr,
                .end = vaddr + static_cast<std::uintptr_t>(ph.p_memsz),
            });
        }
    }
    return true;
}

bool ReadElfSectionHeaders(std::ifstream& in, std::uint64_t file_size, const ElfW(Ehdr) & ehdr,
                           std::vector<ElfW(Shdr)>& shdrs)
{
    if (ehdr.e_shnum == 0U || ehdr.e_shoff == 0U)
    {
        shdrs.clear();
        return true;
    }
    shdrs.resize(ehdr.e_shnum);
    const std::span<char> raw(reinterpret_cast<char*>(shdrs.data()),
                              shdrs.size() * sizeof(ElfW(Shdr)));
    return ReadFileSlice(in, file_size, ehdr.e_shoff, raw);
}

std::string ReadElfBuildIdFromSections(std::ifstream& in, std::uint64_t file_size,
                                       std::span<const ElfW(Shdr)> shdrs)
{
    for (const ElfW(Shdr) & sh : shdrs)
    {
        if (sh.sh_type != SHT_NOTE || sh.sh_size == 0U || sh.sh_size > kMaxElfNoteBytes)
        {
            continue;
        }
        std::vector<char> note_buf(static_cast<std::size_t>(sh.sh_size));
        if (!ReadFileSlice(in, file_size, sh.sh_offset, note_buf))
        {
            continue;
        }
        std::string id = ParseBuildIdNote(note_buf);
        if (!id.empty())
        {
            return id;
        }
    }
    return {};
}

const ElfW(Shdr) * FindBestSymbolSection(std::span<const ElfW(Shdr)> shdrs) noexcept
{
    const ElfW(Shdr)* dynsym = nullptr;
    for (const ElfW(Shdr) & sh : shdrs)
    {
        if (sh.sh_type == SHT_SYMTAB)
        {
            return &sh;
        }
        if (sh.sh_type == SHT_DYNSYM && dynsym == nullptr)
        {
            dynsym = &sh;
        }
    }
    return dynsym;
}

bool ReadElfFuncSymbols(std::ifstream& in, std::uint64_t file_size,
                        std::span<const ElfW(Shdr)> shdrs, ElfImageData& out)
{
    const ElfW(Shdr)* sym_sec = FindBestSymbolSection(shdrs);
    if (sym_sec == nullptr || sym_sec->sh_entsize != sizeof(ElfW(Sym)) || sym_sec->sh_size == 0U ||
        sym_sec->sh_link >= shdrs.size())
    {
        return false;
    }
    const ElfW(Shdr) & str_sec = shdrs[sym_sec->sh_link];
    if (str_sec.sh_type != SHT_STRTAB || str_sec.sh_size == 0U)
    {
        return false;
    }
    out.strtab.resize(static_cast<std::size_t>(str_sec.sh_size));
    if (!ReadFileSlice(in, file_size, str_sec.sh_offset, out.strtab))
    {
        return false;
    }
    const std::size_t sym_count = static_cast<std::size_t>(sym_sec->sh_size) / sizeof(ElfW(Sym));
    std::vector<ElfW(Sym)> syms(sym_count);
    const std::span<char> sym_raw(reinterpret_cast<char*>(syms.data()),
                                  syms.size() * sizeof(ElfW(Sym)));
    if (!ReadFileSlice(in, file_size, sym_sec->sh_offset, sym_raw))
    {
        return false;
    }
    out.funcs.reserve(sym_count / 2U);
    for (const ElfW(Sym) & sym : syms)
    {
        if (ElfSymbolType(sym.st_info) != STT_FUNC || sym.st_shndx == SHN_UNDEF ||
            sym.st_value == 0U || sym.st_name >= out.strtab.size())
        {
            continue;
        }
        out.funcs.push_back(ElfFuncSymbol{
            .addr = static_cast<std::uintptr_t>(sym.st_value),
            .size = static_cast<std::uintptr_t>(sym.st_size),
            .name_off = static_cast<std::uint32_t>(sym.st_name),
        });
    }
    std::ranges::sort(out.funcs,
                      [](const ElfFuncSymbol& a, const ElfFuncSymbol& b)
                      {
                          if (a.addr != b.addr)
                          {
                              return a.addr < b.addr;
                          }
                          return a.size < b.size;
                      });
    return !out.funcs.empty();
}

bool LoadElfImage(const std::filesystem::path& binary_path, bool load_symbols, ElfImageData& out,
                  std::string& error_out)
{
    std::error_code ec;
    const std::uint64_t file_size = std::filesystem::file_size(binary_path, ec);
    if (ec || file_size < sizeof(ElfW(Ehdr)))
    {
        error_out = "cannot read binary \"" + binary_path.string() + "\"";
        return false;
    }
    std::ifstream in(binary_path, std::ios::binary);
    if (!in.is_open())
    {
        error_out = "cannot open binary \"" + binary_path.string() + "\"";
        return false;
    }
    ElfW(Ehdr) ehdr{};
    if (!ReadFileSlice(in, file_size, 0U,
                       std::span<char>(reinterpret_cast<char*>(&ehdr), sizeof(ehdr))) ||
        !ValidateElfHeader(ehdr))
    {
        error_out = "invalid ELF header in \"" + binary_path.string() + "\"";
        return false;
    }
    std::vector<ElfW(Shdr)> shdrs;
    if (!ReadElfSegments(in, file_size, ehdr, out) ||
        !ReadElfSectionHeaders(in, file_size, ehdr, shdrs))
    {
        error_out = "truncated ELF tables in \"" + binary_path.string() + "\"";
        return false;
    }
    out.build_id = ReadElfBuildIdFromSections(in, file_size, shdrs);
    if (load_symbols && !ReadElfFuncSymbols(in, file_size, shdrs, out))
    {
        error_out = "no function symbol table in \"" + binary_path.string() + "\"";
        return false;
    }
    return true;
}

std::string DemangleCppSymbol(const char* raw_name)
{
    if (raw_name == nullptr || raw_name[0] == '\0')
    {
        return {};
    }
    if (!std::string_view(raw_name).starts_with("_Z"))
    {
        return {raw_name};
    }
    int status = 0;
    char* demangled = abi::__cxa_demangle(raw_name, nullptr, nullptr, &status);
    if (status == 0 && demangled != nullptr)
    {
        std::string out(demangled);
        std::free(demangled);
        return out;
    }
    std::free(demangled);
    return {raw_name};
}

bool AddressInExecRanges(std::span<const ElfExecRange> ranges, std::uintptr_t addr) noexcept
{
    if (ranges.empty())
    {
        return true;
    }
    return std::ranges::any_of(ranges, [addr](const ElfExecRange& r)
                               { return addr >= r.begin && addr < r.end; });
}

SymbolizedFrame LookupElfFrame(const ElfImageData& elf, std::uintptr_t runtime_addr,
                               std::uintptr_t load_bias)
{
    SymbolizedFrame frame{};
    frame.address = runtime_addr;
    if (runtime_addr < load_bias)
    {
        return frame;
    }
    const std::uintptr_t elf_addr = runtime_addr - load_bias;
    if (!AddressInExecRanges(elf.exec_ranges, elf_addr))
    {
        return frame;
    }
    const auto it = std::ranges::upper_bound(elf.funcs, elf_addr, {}, &ElfFuncSymbol::addr);
    if (it == elf.funcs.begin())
    {
        return frame;
    }
    const ElfFuncSymbol& sym = *(it - 1);
    const std::uintptr_t diff = elf_addr - sym.addr;
    const bool in_bounds = (sym.size > 0U) ? (diff < sym.size) : (diff < kMaxZeroSizeFuncSpan);
    if (!in_bounds)
    {
        return frame;
    }
    frame.symbol = DemangleCppSymbol(elf.strtab.c_str() + sym.name_off);
    frame.offset = diff;
    frame.resolved = !frame.symbol.empty();
    return frame;
}

std::uintptr_t ComputeLoadBias(const ElfImageData& elf, std::uintptr_t module_base) noexcept
{
    if (module_base == 0U || !elf.has_load_vaddr || module_base < elf.min_load_vaddr)
    {
        return 0U;
    }
    return module_base - elf.min_load_vaddr;
}
#endif

ProcessImageRange ComputeMainExecutableImageRange() noexcept
{
#if CORE_PLATFORM_LINUX
    MainModuleSearch search{};
    dl_iterate_phdr(&FindMainModuleCallback, &search);
    if (search.found && search.module_base < search.module_end)
    {
        return {.begin = search.module_base, .end = search.module_end};
    }
#elif CORE_PLATFORM_WINDOWS
    MODULEINFO mod{};
    if (const HMODULE exe = GetModuleHandleW(nullptr);
        exe != nullptr && GetModuleInformation(GetCurrentProcess(), exe, &mod, sizeof(mod)) != 0)
    {
        const auto base = reinterpret_cast<std::uintptr_t>(mod.lpBaseOfDll);
        return {.begin = base, .end = base + static_cast<std::uintptr_t>(mod.SizeOfImage)};
    }
#elif CORE_PLATFORM_MACOS
    const auto* header = reinterpret_cast<const mach_header_64*>(_dyld_get_image_header(0U));
    if (header != nullptr && header->magic == MH_MAGIC_64)
    {
        const auto slide = static_cast<std::uintptr_t>(_dyld_get_image_vmaddr_slide(0U));
        const auto* cmd = reinterpret_cast<const load_command*>(header + 1);
        std::uintptr_t min_addr = std::numeric_limits<std::uintptr_t>::max();
        std::uintptr_t max_addr = 0U;
        for (std::uint32_t i = 0U; i < header->ncmds; ++i)
        {
            if (cmd->cmd == LC_SEGMENT_64)
            {
                const auto* seg = reinterpret_cast<const segment_command_64*>(cmd);
                if (seg->vmsize > 0U && std::string_view(seg->segname) != "__PAGEZERO")
                {
                    const auto seg_begin = slide + static_cast<std::uintptr_t>(seg->vmaddr);
                    const auto seg_end = seg_begin + static_cast<std::uintptr_t>(seg->vmsize);
                    min_addr = std::min(min_addr, seg_begin);
                    max_addr = std::max(max_addr, seg_end);
                }
            }
            cmd = reinterpret_cast<const load_command*>(reinterpret_cast<const std::uint8_t*>(cmd) +
                                                        cmd->cmdsize);
        }
        if (min_addr < max_addr)
        {
            return {.begin = min_addr, .end = max_addr};
        }
    }
#endif
    return {};
}

}

ProcessImageRange MainExecutableImageRange() noexcept
{
    static const ProcessImageRange s_range = ComputeMainExecutableImageRange();
    return s_range;
}

ProcessBinaryInfo ReadProcessBinaryInfo()
{
#if CORE_PLATFORM_LINUX
    ProcessBinaryInfo info{};
    info.supported = true;
    info.executable_path = ReadProcSelfExePath();
    MainModuleSearch search{};
    dl_iterate_phdr(&FindMainModuleCallback, &search);
    if (search.found)
    {
        info.module_base = search.module_base;
    }
    if (!info.executable_path.empty())
    {
        ElfImageData elf{};
        std::string err;
        if (LoadElfImage(info.executable_path, false, elf, err))
        {
            info.build_id = std::move(elf.build_id);
        }
    }
    info.status = "ok";
    return info;
#else
    ProcessBinaryInfo info;
    info.status = "not supported yet";
    return info;
#endif
}

SymbolizeResult SymbolizeAddressesPlatform(const std::filesystem::path& binary_path,
                                           std::string_view expected_build_id,
                                           std::uintptr_t module_base,
                                           std::span<const std::uintptr_t> addresses)
{
#if CORE_PLATFORM_LINUX
    SymbolizeResult result{};
    result.supported = true;
    ElfImageData elf{};
    std::string err;
    if (!LoadElfImage(binary_path, true, elf, err))
    {
        result.status = std::move(err);
        return result;
    }
    if (!expected_build_id.empty() && !elf.build_id.empty() && elf.build_id != expected_build_id)
    {
        result.status = "build-id mismatch: bundle has " + std::string(expected_build_id) +
                        " but binary has " + elf.build_id;
        return result;
    }
    if (!expected_build_id.empty() && elf.build_id.empty())
    {
        result.status =
            "binary has no GNU build-id to verify against " + std::string(expected_build_id);
        return result;
    }
    const std::uintptr_t load_bias = ComputeLoadBias(elf, module_base);
    result.frames.reserve(addresses.size());
    for (const std::uintptr_t addr : addresses)
    {
        result.frames.push_back(LookupElfFrame(elf, addr, load_bias));
    }
    result.ok = true;
    result.status = "ok";
    return result;
#else
    (void)binary_path;
    (void)expected_build_id;
    (void)module_base;
    (void)addresses;
    SymbolizeResult result;
    result.status = "not supported yet";
    return result;
#endif
}

}
