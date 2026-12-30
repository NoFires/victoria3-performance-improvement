#include "shader_reflect_mini.hpp"

#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace v3::shader_reflect_mini;

namespace {

std::atomic<int> g_unexpected_calls{0};
void count_unexpected() noexcept { g_unexpected_calls.fetch_add(1, std::memory_order_relaxed); }

class FakeCB final : public ID3D11ShaderReflectionConstantBuffer {
public:
    explicit FakeCB(UINT vars) : vars_(vars) {}
    HRESULT STDMETHODCALLTYPE GetDesc(D3D11_SHADER_BUFFER_DESC* desc) override {
        if (!desc) return E_INVALIDARG;
        *desc = {};
        desc->Variables = vars_;
        return S_OK;
    }
    ID3D11ShaderReflectionVariable* STDMETHODCALLTYPE GetVariableByIndex(UINT) override { return nullptr; }
    ID3D11ShaderReflectionVariable* STDMETHODCALLTYPE GetVariableByName(const char*) override { return nullptr; }
private:
    UINT vars_;
};

class FakeReflection final : public ID3D11ShaderReflection {
public:
    D3D11_SHADER_DESC desc{};
    std::vector<std::string> input_names;
    std::vector<D3D11_SIGNATURE_PARAMETER_DESC> inputs;
    std::vector<std::string> bind_names;
    std::vector<D3D11_SHADER_INPUT_BIND_DESC> binds;
    std::vector<FakeCB> cbs;
    int ref = 1;
    bool released_to_zero = false;
    bool fail_bind = false;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(++ref); }
    ULONG STDMETHODCALLTYPE Release() override {
        if (--ref == 0) released_to_zero = true;
        return static_cast<ULONG>(ref);
    }
    HRESULT STDMETHODCALLTYPE GetDesc(D3D11_SHADER_DESC* out) override {
        if (!out) return E_INVALIDARG;
        *out = desc;
        return S_OK;
    }
    ID3D11ShaderReflectionConstantBuffer* STDMETHODCALLTYPE GetConstantBufferByIndex(UINT i) override {
        return i < cbs.size() ? &cbs[i] : nullptr;
    }
    ID3D11ShaderReflectionConstantBuffer* STDMETHODCALLTYPE GetConstantBufferByName(const char*) override { return nullptr; }
    HRESULT STDMETHODCALLTYPE GetResourceBindingDesc(UINT i, D3D11_SHADER_INPUT_BIND_DESC* out) override {
        if (fail_bind || !out || i >= binds.size()) return E_INVALIDARG;
        *out = binds[i];
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetInputParameterDesc(UINT i, D3D11_SIGNATURE_PARAMETER_DESC* out) override {
        if (!out || i >= inputs.size()) return E_INVALIDARG;
        *out = inputs[i];
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetOutputParameterDesc(UINT, D3D11_SIGNATURE_PARAMETER_DESC*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetPatchConstantParameterDesc(UINT, D3D11_SIGNATURE_PARAMETER_DESC*) override { return E_NOTIMPL; }
    ID3D11ShaderReflectionVariable* STDMETHODCALLTYPE GetVariableByName(const char*) override { return nullptr; }
    HRESULT STDMETHODCALLTYPE GetResourceBindingDescByName(const char*, D3D11_SHADER_INPUT_BIND_DESC*) override { return E_NOTIMPL; }
    UINT STDMETHODCALLTYPE GetMovInstructionCount() override { return 0; }
    UINT STDMETHODCALLTYPE GetMovcInstructionCount() override { return 0; }
    UINT STDMETHODCALLTYPE GetConversionInstructionCount() override { return 0; }
    UINT STDMETHODCALLTYPE GetBitwiseInstructionCount() override { return 0; }
    D3D_PRIMITIVE STDMETHODCALLTYPE GetGSInputPrimitive() override { return D3D_PRIMITIVE_UNDEFINED; }
    WINBOOL STDMETHODCALLTYPE IsSampleFrequencyShader() override { return FALSE; }
    UINT STDMETHODCALLTYPE GetNumInterfaceSlots() override { return 0; }
    HRESULT STDMETHODCALLTYPE GetMinFeatureLevel(D3D_FEATURE_LEVEL*) override { return E_NOTIMPL; }
    UINT STDMETHODCALLTYPE GetThreadGroupSize(UINT*, UINT*, UINT*) override { return 0; }
    UINT64 STDMETHODCALLTYPE GetRequiresFlags() override { return 0; }
};

void test_round_trip_and_interning() {
    FakeReflection fake;
    fake.desc.Version = 0x50u;
    fake.desc.Creator = "Microsoft (R) HLSL Shader Compiler";
    fake.desc.ConstantBuffers = 3u;
    fake.desc.InputParameters = 2u;
    fake.desc.BoundResources = 5u;
    fake.cbs.emplace_back(12u);
    fake.cbs.emplace_back(7u);
    fake.cbs.emplace_back(3u);

    fake.input_names = {"POSITION", "TEXCOORD"};
    fake.inputs.resize(2);
    fake.inputs[0].SemanticName = fake.input_names[0].c_str();
    fake.inputs[0].SemanticIndex = 0u;
    fake.inputs[0].Register = 0u;
    fake.inputs[0].Mask = 0xfu;
    fake.inputs[1].SemanticName = fake.input_names[1].c_str();
    fake.inputs[1].SemanticIndex = 1u;
    fake.inputs[1].Register = 3u;
    fake.inputs[1].Mask = 0x3u;

    // Unsorted + duplicate name (must resolve to lowest original index, case-sensitive).
    fake.bind_names = {"zTex", "DupTex", "Albedo", "DupTex", "albedo"};
    fake.binds.resize(5);
    for (UINT i = 0; i < 5; ++i) {
        fake.binds[i].Name = fake.bind_names[i].c_str();
        fake.binds[i].BindPoint = i * 2u + 1u;
        fake.binds[i].BindCount = 1u;
    }

    std::uint64_t cbs = 0, vars = 0, bytes = 0;
    ID3D11ShaderReflection* mini = build_mini_reflection(&fake, &cbs, &vars, &bytes, &count_unexpected);
    assert(mini != nullptr);
    assert(cbs == 3u && bytes > 0u);
#ifdef V3_PROFILE
    assert(vars == 22u);
#else
    assert(vars == 0u);
#endif

    // Mutate and wipe source strings to prove zero dangling pointers after real->Release().
    for (auto& s : fake.input_names) std::fill(s.begin(), s.end(), 'X');
    for (auto& s : fake.bind_names) std::fill(s.begin(), s.end(), 'Y');
    fake.Release();
    assert(fake.released_to_zero);

    D3D11_SHADER_DESC desc{};
    assert(SUCCEEDED(mini->GetDesc(&desc)));
    assert(desc.Version == 0x50u && desc.InputParameters == 2u && desc.BoundResources == 5u);
    assert(desc.Creator != nullptr && std::strcmp(desc.Creator, "") == 0);

    D3D11_SIGNATURE_PARAMETER_DESC ip{};
    assert(SUCCEEDED(mini->GetInputParameterDesc(0, &ip)));
    assert(std::strcmp(ip.SemanticName, "POSITION") == 0 && ip.Register == 0u && ip.Mask == 0xfu);
    assert(SUCCEEDED(mini->GetInputParameterDesc(1, &ip)));
    assert(std::strcmp(ip.SemanticName, "TEXCOORD") == 0 && ip.SemanticIndex == 1u && ip.Register == 3u);
    assert(mini->GetInputParameterDesc(2, &ip) == E_INVALIDARG);

    // Original index order preserved.
    D3D11_SHADER_INPUT_BIND_DESC bd{};
    assert(SUCCEEDED(mini->GetResourceBindingDesc(0, &bd)));
    assert(std::strcmp(bd.Name, "zTex") == 0 && bd.BindPoint == 1u);
    assert(SUCCEEDED(mini->GetResourceBindingDesc(3, &bd)));
    assert(std::strcmp(bd.Name, "DupTex") == 0 && bd.BindPoint == 7u);
    assert(mini->GetResourceBindingDesc(5, &bd) == E_INVALIDARG);

    // Binary search by name (case-sensitive + duplicate picks first orig index = 1 -> BindPoint 3).
    assert(SUCCEEDED(mini->GetResourceBindingDescByName("Albedo", &bd)) && bd.BindPoint == 5u);
    assert(SUCCEEDED(mini->GetResourceBindingDescByName("albedo", &bd)) && bd.BindPoint == 9u);
    assert(SUCCEEDED(mini->GetResourceBindingDescByName("DupTex", &bd)) && bd.BindPoint == 3u);
    assert(SUCCEEDED(mini->GetResourceBindingDescByName("zTex", &bd)) && bd.BindPoint == 1u);
    assert(mini->GetResourceBindingDescByName("ALBEDO", &bd) == E_INVALIDARG);
    assert(mini->GetResourceBindingDescByName("Missing", &bd) == E_INVALIDARG);
    assert(mini->GetResourceBindingDescByName(nullptr, &bd) == E_INVALIDARG);

    // COM QI / AddRef / Release + unexpected slot counting.
    g_unexpected_calls.store(0);
    void* qi = nullptr;
    assert(SUCCEEDED(mini->QueryInterface(kIidUnknown, &qi)) && qi == mini);
    static_cast<IUnknown*>(qi)->Release();
    assert(SUCCEEDED(mini->QueryInterface(kIidShaderReflection, &qi)) && qi == mini);
    static_cast<ID3D11ShaderReflection*>(qi)->Release();
    assert(mini->GetConstantBufferByIndex(0) == nullptr);
    assert(mini->GetConstantBufferByName("foo") == nullptr);
    assert(mini->GetVariableByName("bar") == nullptr);
    assert(mini->GetOutputParameterDesc(0, &ip) == E_NOTIMPL);
    constexpr GUID kIidOther = {
        0x6e6ffa6au, 0x9baeu, 0x4613u,
        {0xa5u, 0x1eu, 0x91u, 0x65u, 0x2du, 0x50u, 0x8cu, 0x21u},
    };
    assert(mini->QueryInterface(kIidOther, &qi) == E_NOINTERFACE);
    assert(g_unexpected_calls.load() == 5);

    assert(mini->AddRef() == 2u);
    assert(mini->Release() == 1u);
    assert(mini->Release() == 0u);
}

void test_limits_and_failures() {
    FakeReflection fake;
    fake.desc.InputParameters = kMaxInputParams + 1u;
    assert(build_mini_reflection(&fake) == nullptr);

    fake.desc.InputParameters = 0u;
    fake.desc.BoundResources = kMaxBoundResources + 1u;
    assert(build_mini_reflection(&fake) == nullptr);

    fake.desc.BoundResources = 1u;
    fake.bind_names = {"ok"};
    fake.binds.resize(1);
    fake.binds[0].Name = fake.bind_names[0].c_str();
    fake.fail_bind = true;
    assert(build_mini_reflection(&fake) == nullptr);
    assert(build_mini_reflection(nullptr) == nullptr);

    // Zero-input / zero-binding shader succeeds cleanly.
    fake.fail_bind = false;
    fake.desc.BoundResources = 0u;
    ID3D11ShaderReflection* empty = build_mini_reflection(&fake);
    assert(empty != nullptr);
    D3D11_SHADER_INPUT_BIND_DESC bd{};
    assert(empty->GetResourceBindingDescByName("a", &bd) == E_INVALIDARG);
    assert(empty->Release() == 0u);

    // Graceful prepare() no-op when disabled or null base.
    assert(prepare(nullptr, true));
    char summary[256]{};
    assert(format_summary(summary, sizeof(summary)) > 0u);
}

}  // namespace

int main() {
    test_round_trip_and_interning();
    test_limits_and_failures();
    std::puts("shader_reflect_mini_test: round-trip, interning, sorted/dup lookup, QI/refcount, caps OK");
    return 0;
}
