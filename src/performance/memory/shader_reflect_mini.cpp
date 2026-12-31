#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include "shader_reflect_mini.hpp"
#include <MinHook.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

namespace v3::shader_reflect_mini {
namespace {

using ReflectInitFn = bool(WINAPI*)(unsigned char* shader, const void* dxbc, std::uint32_t size);

ReflectInitFn g_orig_reflect_init = nullptr;
bool g_installed = false;

std::atomic<std::uint64_t> g_replaced{0};
std::atomic<std::uint64_t> g_skipped{0};
std::atomic<std::uint64_t> g_unexpected{0};
std::atomic<std::uint64_t> g_dropped_cbuffers{0};
std::atomic<std::uint64_t> g_dropped_vars{0};
std::atomic<std::uint64_t> g_mini_bytes{0};

void note_unexpected() noexcept {
    g_unexpected.fetch_add(1, std::memory_order_relaxed);
}

inline bool guid_equal(const GUID& a, const GUID& b) noexcept {
    return std::memcmp(&a, &b, sizeof(GUID)) == 0;
}

inline std::size_t align_up(std::size_t value, std::size_t align) noexcept {
    return (value + (align - 1u)) & ~(align - 1u);
}

inline std::size_t bounded_strlen(const char* s) noexcept {
    if (!s) return 0u;
    const void* nul = std::memchr(s, '\0', kMaxNameLen + 1u);
    if (!nul) return kMaxNameLen + 1u;
    return static_cast<std::size_t>(static_cast<const char*>(nul) - s);
}

struct SortItem {
    D3D11_SHADER_INPUT_BIND_DESC desc;
    std::uint16_t orig_index;
};

class MiniReflection final : public ID3D11ShaderReflection {
public:
    MiniReflection(const D3D11_SHADER_DESC& desc,
                   std::uint32_t input_count,
                   std::uint32_t bind_count,
                   D3D11_SIGNATURE_PARAMETER_DESC* inputs,
                   D3D11_SHADER_INPUT_BIND_DESC* bindings,
                   std::uint16_t* orig_to_sorted,
                   void (*on_unexpected)() noexcept) noexcept
        : ref_count_(1),
          desc_(desc),
          input_count_(input_count),
          bind_count_(bind_count),
          inputs_(inputs),
          bindings_(bindings),
          orig_to_sorted_(orig_to_sorted),
          on_unexpected_(on_unexpected) {
        desc_.Creator = "";
    }

    ~MiniReflection() noexcept = default;

    MiniReflection(const MiniReflection&) = delete;
    MiniReflection& operator=(const MiniReflection&) = delete;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (guid_equal(riid, kIidUnknown) || guid_equal(riid, kIidShaderReflection)) {
            *out = static_cast<ID3D11ShaderReflection*>(this);
            AddRef();
            return S_OK;
        }
        record_unexpected();
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return ref_count_.fetch_add(1u, std::memory_order_relaxed) + 1u;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG prev = ref_count_.fetch_sub(1u, std::memory_order_acq_rel);
        if (prev == 1u) {
            this->~MiniReflection();
            std::free(this);
            return 0u;
        }
        return prev - 1u;
    }

    HRESULT STDMETHODCALLTYPE GetDesc(D3D11_SHADER_DESC* desc) override {
        if (!desc) return E_INVALIDARG;
        *desc = desc_;
        return S_OK;
    }

    ID3D11ShaderReflectionConstantBuffer* STDMETHODCALLTYPE
    GetConstantBufferByIndex(UINT) override {
        record_unexpected();
        return nullptr;
    }

    ID3D11ShaderReflectionConstantBuffer* STDMETHODCALLTYPE
    GetConstantBufferByName(const char*) override {
        record_unexpected();
        return nullptr;
    }

    HRESULT STDMETHODCALLTYPE GetResourceBindingDesc(UINT index,
                                                     D3D11_SHADER_INPUT_BIND_DESC* desc) override {
        if (!desc || index >= bind_count_) return E_INVALIDARG;
        *desc = bindings_[orig_to_sorted_[index]];
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE
    GetInputParameterDesc(UINT index, D3D11_SIGNATURE_PARAMETER_DESC* desc) override {
        if (!desc || index >= input_count_) return E_INVALIDARG;
        *desc = inputs_[index];
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE
    GetOutputParameterDesc(UINT, D3D11_SIGNATURE_PARAMETER_DESC*) override {
        record_unexpected();
        return E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE
    GetPatchConstantParameterDesc(UINT, D3D11_SIGNATURE_PARAMETER_DESC*) override {
        record_unexpected();
        return E_NOTIMPL;
    }

    ID3D11ShaderReflectionVariable* STDMETHODCALLTYPE GetVariableByName(const char*) override {
        record_unexpected();
        return nullptr;
    }

    HRESULT STDMETHODCALLTYPE
    GetResourceBindingDescByName(const char* name, D3D11_SHADER_INPUT_BIND_DESC* desc) override {
        if (!name || !desc) return E_INVALIDARG;
        std::uint32_t lo = 0u;
        std::uint32_t hi = bind_count_;
        while (lo < hi) {
            const std::uint32_t mid = lo + (hi - lo) / 2u;
            const char* cur = bindings_[mid].Name ? bindings_[mid].Name : "";
            const int cmp = std::strcmp(cur, name);
            if (cmp < 0) {
                lo = mid + 1u;
            } else {
                hi = mid;
            }
        }
        if (lo >= bind_count_) return E_INVALIDARG;
        const char* cur = bindings_[lo].Name ? bindings_[lo].Name : "";
        if (std::strcmp(cur, name) != 0) return E_INVALIDARG;
        *desc = bindings_[lo];
        return S_OK;
    }

    UINT STDMETHODCALLTYPE GetMovInstructionCount() override {
        record_unexpected();
        return 0u;
    }
    UINT STDMETHODCALLTYPE GetMovcInstructionCount() override {
        record_unexpected();
        return 0u;
    }
    UINT STDMETHODCALLTYPE GetConversionInstructionCount() override {
        record_unexpected();
        return 0u;
    }
    UINT STDMETHODCALLTYPE GetBitwiseInstructionCount() override {
        record_unexpected();
        return 0u;
    }
    D3D_PRIMITIVE STDMETHODCALLTYPE GetGSInputPrimitive() override {
        record_unexpected();
        return D3D_PRIMITIVE_UNDEFINED;
    }
    WINBOOL STDMETHODCALLTYPE IsSampleFrequencyShader() override {
        record_unexpected();
        return FALSE;
    }
    UINT STDMETHODCALLTYPE GetNumInterfaceSlots() override {
        record_unexpected();
        return 0u;
    }
    HRESULT STDMETHODCALLTYPE GetMinFeatureLevel(D3D_FEATURE_LEVEL*) override {
        record_unexpected();
        return E_NOTIMPL;
    }
    UINT STDMETHODCALLTYPE GetThreadGroupSize(UINT*, UINT*, UINT*) override {
        record_unexpected();
        return 0u;
    }
    UINT64 STDMETHODCALLTYPE GetRequiresFlags() override {
        record_unexpected();
        return 0ULL;
    }

private:
    void record_unexpected() const noexcept {
        if (on_unexpected_) on_unexpected_();
    }

    std::atomic<ULONG> ref_count_;
    D3D11_SHADER_DESC desc_;
    std::uint32_t input_count_;
    std::uint32_t bind_count_;
    D3D11_SIGNATURE_PARAMETER_DESC* inputs_;
    D3D11_SHADER_INPUT_BIND_DESC* bindings_;
    std::uint16_t* orig_to_sorted_;
    void (*on_unexpected_)() noexcept;
};

bool match_sig(const unsigned char* base, std::uintptr_t rva, const char* hex24) noexcept {
    unsigned char expected[24]{};
    auto hex_val = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (int i = 0; i < 24; ++i) {
        const int hi = hex_val(hex24[i * 2]);
        const int lo = hex_val(hex24[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        expected[i] = static_cast<unsigned char>((hi << 4) | lo);
    }
    return std::memcmp(base + rva, expected, 24) == 0;
}

bool parse_enabled(bool default_value) noexcept {
    char buf[16]{};
    const DWORD n = GetEnvironmentVariableA("V3PERF_SHADER_REFLECT_MINI", buf, sizeof(buf));
    if (n == 0 || n >= sizeof(buf)) return default_value;
    if (buf[0] == '0' && buf[1] == '\0') return false;
    if (buf[0] == '1' && buf[1] == '\0') return true;
    return default_value;
}

bool WINAPI on_reflect_init(unsigned char* shader, const void* dxbc, std::uint32_t size) {
    const bool ok = g_orig_reflect_init(shader, dxbc, size);
    if (!ok || !shader) return ok;

    ID3D11ShaderReflection* real = nullptr;
    std::memcpy(&real, shader + kShaderReflectionOff, sizeof(real));
    if (!real) return ok;

    std::uint64_t cb_count = 0;
    std::uint64_t var_count = 0;
    std::uint64_t bytes = 0;
    ID3D11ShaderReflection* mini = build_mini_reflection(
        real, &cb_count, &var_count, &bytes, &note_unexpected);
    if (!mini) {
        g_skipped.fetch_add(1u, std::memory_order_relaxed);
        return ok;
    }

    std::memcpy(shader + kShaderReflectionOff, &mini, sizeof(mini));
    real->Release();

    g_replaced.fetch_add(1u, std::memory_order_relaxed);
    g_dropped_cbuffers.fetch_add(cb_count, std::memory_order_relaxed);
    g_dropped_vars.fetch_add(var_count, std::memory_order_relaxed);
    g_mini_bytes.fetch_add(bytes, std::memory_order_relaxed);
    return ok;
}

}  // namespace

ID3D11ShaderReflection* build_mini_reflection(
    ID3D11ShaderReflection* real,
    std::uint64_t* out_dropped_cbuffers,
    std::uint64_t* out_dropped_vars,
    std::uint64_t* out_mini_bytes,
    void (*on_unexpected)() noexcept) noexcept {
    if (!real) return nullptr;

    D3D11_SHADER_DESC desc{};
    if (FAILED(real->GetDesc(&desc))) return nullptr;
    if (desc.InputParameters > kMaxInputParams || desc.BoundResources > kMaxBoundResources) {
        return nullptr;
    }

    const std::uint32_t in_n = desc.InputParameters;
    const std::uint32_t bind_n = desc.BoundResources;

    D3D11_SIGNATURE_PARAMETER_DESC* tmp_in = nullptr;
    SortItem* tmp_bind = nullptr;
    if (in_n > 0u) {
        tmp_in = static_cast<D3D11_SIGNATURE_PARAMETER_DESC*>(
            std::malloc(in_n * sizeof(D3D11_SIGNATURE_PARAMETER_DESC)));
        if (!tmp_in) return nullptr;
    }
    if (bind_n > 0u) {
        tmp_bind = static_cast<SortItem*>(std::malloc(bind_n * sizeof(SortItem)));
        if (!tmp_bind) {
            std::free(tmp_in);
            return nullptr;
        }
    }
    auto free_tmp = [&]() noexcept {
        std::free(tmp_in);
        std::free(tmp_bind);
    };

    std::size_t str_bytes = 0u;
    for (std::uint32_t i = 0u; i < in_n; ++i) {
        if (FAILED(real->GetInputParameterDesc(i, &tmp_in[i]))) {
            free_tmp();
            return nullptr;
        }
        const std::size_t len = bounded_strlen(tmp_in[i].SemanticName);
        if (len > kMaxNameLen) {
            free_tmp();
            return nullptr;
        }
        str_bytes += len + 1u;
    }

    for (std::uint32_t i = 0u; i < bind_n; ++i) {
        tmp_bind[i].orig_index = static_cast<std::uint16_t>(i);
        if (FAILED(real->GetResourceBindingDesc(i, &tmp_bind[i].desc))) {
            free_tmp();
            return nullptr;
        }
        const std::size_t len = bounded_strlen(tmp_bind[i].desc.Name);
        if (len > kMaxNameLen) {
            free_tmp();
            return nullptr;
        }
        str_bytes += len + 1u;
    }

    if (bind_n > 1u) {
        std::sort(tmp_bind, tmp_bind + bind_n, [](const SortItem& a, const SortItem& b) noexcept {
            const char* na = a.desc.Name ? a.desc.Name : "";
            const char* nb = b.desc.Name ? b.desc.Name : "";
            const int cmp = std::strcmp(na, nb);
            if (cmp != 0) return cmp < 0;
            return a.orig_index < b.orig_index;
        });
    }

    // Single contiguous allocation: [MiniReflection][inputs][bindings][orig_to_sorted][strings].
    const std::size_t off_in = align_up(sizeof(MiniReflection), alignof(D3D11_SIGNATURE_PARAMETER_DESC));
    const std::size_t off_bind = align_up(off_in + in_n * sizeof(D3D11_SIGNATURE_PARAMETER_DESC),
                                          alignof(D3D11_SHADER_INPUT_BIND_DESC));
    const std::size_t off_map = align_up(off_bind + bind_n * sizeof(D3D11_SHADER_INPUT_BIND_DESC),
                                         alignof(std::uint16_t));
    const std::size_t off_str = off_map + bind_n * sizeof(std::uint16_t);
    const std::size_t total_bytes = off_str + str_bytes;

    auto* mem = static_cast<unsigned char*>(std::malloc(total_bytes));
    if (!mem) {
        free_tmp();
        return nullptr;
    }

    auto* inputs = in_n > 0u
        ? reinterpret_cast<D3D11_SIGNATURE_PARAMETER_DESC*>(mem + off_in)
        : nullptr;
    auto* bindings = bind_n > 0u
        ? reinterpret_cast<D3D11_SHADER_INPUT_BIND_DESC*>(mem + off_bind)
        : nullptr;
    auto* orig_to_sorted = bind_n > 0u
        ? reinterpret_cast<std::uint16_t*>(mem + off_map)
        : nullptr;
    char* str_cursor = reinterpret_cast<char*>(mem + off_str);

    auto copy_str = [&](const char* src) noexcept -> const char* {
        if (!src) {
            *str_cursor = '\0';
            return str_cursor++;
        }
        const std::size_t len = std::strlen(src);
        std::memcpy(str_cursor, src, len + 1u);
        const char* out = str_cursor;
        str_cursor += len + 1u;
        return out;
    };

    for (std::uint32_t i = 0u; i < in_n; ++i) {
        inputs[i] = tmp_in[i];
        inputs[i].SemanticName = copy_str(tmp_in[i].SemanticName);
    }

    for (std::uint32_t i = 0u; i < bind_n; ++i) {
        bindings[i] = tmp_bind[i].desc;
        bindings[i].Name = copy_str(tmp_bind[i].desc.Name);
        orig_to_sorted[tmp_bind[i].orig_index] = static_cast<std::uint16_t>(i);
    }

    free_tmp();

    if (out_dropped_cbuffers) *out_dropped_cbuffers = desc.ConstantBuffers;
    if (out_dropped_vars) {
        std::uint64_t vars = 0u;
#ifdef V3_PROFILE
        if (desc.ConstantBuffers <= 256u) {
            for (UINT i = 0u; i < desc.ConstantBuffers; ++i) {
                ID3D11ShaderReflectionConstantBuffer* cb = real->GetConstantBufferByIndex(i);
                D3D11_SHADER_BUFFER_DESC bd{};
                if (cb && SUCCEEDED(cb->GetDesc(&bd))) vars += bd.Variables;
            }
        }
#endif
        *out_dropped_vars = vars;
    }
    if (out_mini_bytes) *out_mini_bytes = total_bytes;

    return new (mem) MiniReflection(
        desc, in_n, bind_n, inputs, bindings, orig_to_sorted, on_unexpected);
}

bool prepare(unsigned char* base, bool enabled) noexcept {
    if (g_installed || !base || !parse_enabled(enabled)) return true;

    if (!match_sig(base, kRvaShaderReflectInit, "488bc4488958084889701055574156488d68d84881ec1001") ||
        !match_sig(base, kRvaD3dReflectCall,    "ff15b9258d0085c00f8926030000443835e1be050275b88b") ||
        !match_sig(base, kRvaShaderDtor,        "48895c24084889742410574883ec208bfa488bd9488d05d5")) {
        return true;
    }

    if (MH_CreateHook(base + kRvaShaderReflectInit,
                      reinterpret_cast<void*>(&on_reflect_init),
                      reinterpret_cast<void**>(&g_orig_reflect_init)) != MH_OK) {
        g_orig_reflect_init = nullptr;
        return true;
    }
    g_installed = true;
    return true;
}

Counters stats() noexcept {
    return Counters{
        g_replaced.load(std::memory_order_relaxed),
        g_skipped.load(std::memory_order_relaxed),
        g_unexpected.load(std::memory_order_relaxed),
        g_dropped_cbuffers.load(std::memory_order_relaxed),
        g_dropped_vars.load(std::memory_order_relaxed),
        g_mini_bytes.load(std::memory_order_relaxed),
    };
}

std::size_t format_summary(char* buf, std::size_t cap) noexcept {
    if (!buf || cap == 0u) return 0u;
    const Counters c = stats();
    const int n = std::snprintf(
        buf, cap,
        "[shader_reflect_mini] installed=%d replaced=%llu skipped=%llu unexpected=%llu "
        "cbuffers=%llu vars=%llu mini_bytes=%llu\n",
        g_installed ? 1 : 0,
        static_cast<unsigned long long>(c.replaced),
        static_cast<unsigned long long>(c.skipped),
        static_cast<unsigned long long>(c.unexpected_slots),
        static_cast<unsigned long long>(c.dropped_cbuffers),
        static_cast<unsigned long long>(c.dropped_vars),
        static_cast<unsigned long long>(c.mini_bytes));
    return n > 0 ? std::min<std::size_t>(static_cast<std::size_t>(n), cap - 1u) : 0u;
}

}  // namespace v3::shader_reflect_mini
