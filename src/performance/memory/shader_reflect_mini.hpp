#pragma once

#ifndef D3D_COMPILER_VERSION
#define D3D_COMPILER_VERSION 47
#endif

#include <windows.h>
#include <d3d11shader.h>

#include <cstddef>
#include <cstdint>

namespace v3::shader_reflect_mini {

static_assert(sizeof(D3D11_SHADER_DESC) == 160);
static_assert(sizeof(D3D11_SIGNATURE_PARAMETER_DESC) == 40);
static_assert(sizeof(D3D11_SHADER_INPUT_BIND_DESC) == 40);

inline constexpr std::uint32_t kMaxInputParams = 256u;
inline constexpr std::uint32_t kMaxBoundResources = 1024u;
inline constexpr std::size_t kMaxNameLen = 4096u;

// Verified Victoria 3 1.15.3 RVAs (base 0x140000000).
inline constexpr std::uintptr_t kRvaShaderReflectInit = 0x3c9c5f0u;
inline constexpr std::uintptr_t kRvaD3dReflectCall = 0x3c9ca99u;
inline constexpr std::uintptr_t kRvaShaderDtor = 0x3c9c560u;
inline constexpr std::size_t kShaderReflectionOff = 0x28u;

// Exact IID_IUnknown and IID_ID3D11ShaderReflection (d3dcompiler_47, matches 0x4b12920 in 1.15.3).
inline constexpr GUID kIidUnknown = {
    0x00000000u, 0x0000u, 0x0000u,
    {0xc0u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x46u},
};
inline constexpr GUID kIidShaderReflection = {
    0x8d536ca1u, 0x0ccau, 0x4956u,
    {0xa8u, 0x37u, 0x78u, 0x69u, 0x63u, 0x75u, 0x55u, 0x84u},
};

struct Counters {
    std::uint64_t replaced = 0;
    std::uint64_t skipped = 0;
    std::uint64_t unexpected_slots = 0;
    std::uint64_t dropped_cbuffers = 0;
    std::uint64_t dropped_vars = 0;
    std::uint64_t mini_bytes = 0;
};

// Pure testable builder: snapshots only the reflection metadata Victoria 3 1.15.3 uses
// (desc, input params, resource bindings + interned strings) into a single flat malloc block.
// Returns nullptr on out-of-range counts, read errors, or allocation failure.
ID3D11ShaderReflection* build_mini_reflection(
    ID3D11ShaderReflection* real,
    std::uint64_t* out_dropped_cbuffers = nullptr,
    std::uint64_t* out_dropped_vars = nullptr,
    std::uint64_t* out_mini_bytes = nullptr,
    void (*on_unexpected)() noexcept = nullptr) noexcept;

// Runtime hook lifecycle (implemented in shader_reflect_mini.cpp).
bool prepare(unsigned char* base, bool enabled) noexcept;
Counters stats() noexcept;
std::size_t format_summary(char* buf, std::size_t cap) noexcept;

}  // namespace v3::shader_reflect_mini
