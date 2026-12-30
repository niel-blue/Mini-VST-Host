#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>
namespace solo::plugin {
enum class Vst2ModuleStatus { kSupported, kWrongArchitecture, kNotPlugin, kInvalid };
inline auto IsVst2Path(const std::filesystem::path& path) -> bool {
  auto extension = path.extension().wstring();
  std::transform(extension.begin(), extension.end(), extension.begin(),
      [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
  return extension == L".dll";
}
// Inspect the PE export table without executing any DLL initialization code.
inline auto InspectVst2Module(const std::filesystem::path& path) -> Vst2ModuleStatus {
  std::ifstream stream(path, std::ios::binary | std::ios::ate);
  if (!stream) return Vst2ModuleStatus::kInvalid;
  const auto end = stream.tellg();
  if (end < 64) return Vst2ModuleStatus::kInvalid;
  const auto size = static_cast<std::uint64_t>(end);
  const auto read = [&](std::uint64_t offset, void* data, std::size_t bytes) {
    if (offset > size || bytes > size - offset) return false;
    stream.clear(); stream.seekg(static_cast<std::streamoff>(offset));
    return static_cast<bool>(stream.read(static_cast<char*>(data), bytes));
  };
  std::uint16_t mz = 0, machine = 0, sections = 0, optionalBytes = 0, flags = 0;
  std::uint32_t pe = 0, signature = 0;
  if (!read(0, &mz, 2) || mz != 0x5a4d || !read(60, &pe, 4) ||
      !read(pe, &signature, 4) || signature != 0x00004550 ||
      !read(pe + 4ULL, &machine, 2)) return Vst2ModuleStatus::kInvalid;
  if (machine != 0x8664) return Vst2ModuleStatus::kWrongArchitecture;
  if (!read(pe + 6ULL, &sections, 2) || sections < 1 || sections > 96 ||
      !read(pe + 20ULL, &optionalBytes, 2) || optionalBytes < 120 ||
      !read(pe + 22ULL, &flags, 2) || !(flags & 0x2000))
    return Vst2ModuleStatus::kInvalid;
  const auto opt = pe + 24ULL;
  std::uint16_t format = 0;
  std::uint32_t directories = 0, exportRva = 0, exportBytes = 0;
  if (!read(opt, &format, 2) || format != 0x20b ||
      !read(opt + 108, &directories, 4) || directories < 1 ||
      !read(opt + 112, &exportRva, 4) || !read(opt + 116, &exportBytes, 4) ||
      !exportRva || exportBytes < 40) return Vst2ModuleStatus::kNotPlugin;
  struct Section { std::uint32_t rva, bytes, raw; };
  std::vector<Section> table;
  for (std::uint16_t i = 0; i < sections; ++i) {
    Section section{};
    const auto pos = opt + optionalBytes + static_cast<std::uint64_t>(i) * 40;
    if (!read(pos + 12, &section.rva, 4) || !read(pos + 16, &section.bytes, 4) ||
        !read(pos + 20, &section.raw, 4)) return Vst2ModuleStatus::kInvalid;
    table.push_back(section);
  }
  const auto locate = [&](std::uint32_t rva, std::size_t bytes) -> std::uint64_t {
    for (const auto& section : table) {
      if (rva >= section.rva && static_cast<std::uint64_t>(rva) - section.rva <= section.bytes &&
          bytes <= section.bytes - (static_cast<std::uint64_t>(rva) - section.rva)) {
        const auto offset = section.raw + (static_cast<std::uint64_t>(rva) - section.rva);
        if (offset <= size && bytes <= size - offset) return offset;
      }
    }
    return std::numeric_limits<std::uint64_t>::max();
  };
  const auto exp = locate(exportRva, 40);
  if (exp == std::numeric_limits<std::uint64_t>::max()) return Vst2ModuleStatus::kInvalid;
  std::uint32_t count = 0, names = 0;
  if (!read(exp + 24, &count, 4) || count > 65536 ||
      !read(exp + 32, &names, 4)) return Vst2ModuleStatus::kInvalid;
  const auto list = locate(names, static_cast<std::size_t>(count) * 4);
  if (list == std::numeric_limits<std::uint64_t>::max()) return Vst2ModuleStatus::kInvalid;
  for (std::uint32_t i = 0; i < count; ++i) {
    std::uint32_t nameRva = 0;
    if (!read(list + static_cast<std::uint64_t>(i) * 4, &nameRva, 4))
      return Vst2ModuleStatus::kInvalid;
    const auto name = locate(nameRva, 14);
    std::array<char, 14> text{};
    if (!read(name, text.data(), text.size())) continue;
    if (std::string(text.data(), 14) == std::string("VSTPluginMain\0", 14) ||
        std::string(text.data(), 5) == std::string("main\0", 5))
      return Vst2ModuleStatus::kSupported;
  }
  return Vst2ModuleStatus::kNotPlugin;
}
}
