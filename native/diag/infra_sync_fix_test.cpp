#include "infra_sync_fix.hpp"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace v3::infra_sync_fix;

namespace {

unsigned g_create_calls = 0;
unsigned g_enable_calls = 0, g_remove_calls = 0;
MH_STATUS g_create_status = MH_OK;
MH_STATUS g_enable_status = MH_OK;
bool g_missing_original = false;
LPVOID g_last_target = nullptr;
std::uint32_t g_orig_set_flag = 1u;
unsigned g_orig_calls = 0;

void WINAPI fake_orig_setup(void*, std::uint32_t* desc) {
    ++g_orig_calls;
    if (desc) *desc |= g_orig_set_flag;
}

void test_rewrite_and_roles() {
    assert(parse_env_enabled(nullptr));
    assert(parse_env_enabled(L""));
    assert(parse_env_enabled(L"1"));
    assert(parse_env_enabled(L"00"));
    assert(!parse_env_enabled(L"0"));

    // Roles 1 & 2 flip bit 0 -> bit 1 while preserving upper bits.
    for (unsigned role : {1u, 2u}) {
        bool changed = false;
        assert(rewrite_flags(role, 0u, &changed) == 0u && !changed);
        assert(rewrite_flags(role, 1u, &changed) == 2u && changed);
        assert(rewrite_flags(role, 2u, &changed) == 2u && !changed);
        assert(rewrite_flags(role, 3u, &changed) == 2u && changed);
        assert(rewrite_flags(role, 0x15u, &changed) == 0x16u && changed);
        assert(rewrite_flags(role, 0x14u, &changed) == 0x14u && !changed);
    }

    // Roles 0, 3, 255 leave all flags untouched.
    for (unsigned role : {0u, 3u, 255u}) {
        bool changed = true;
        for (std::uint32_t f : {0u, 1u, 2u, 3u, 0x15u}) {
            assert(rewrite_flags(role, f, &changed) == f && !changed);
        }
    }
}

void test_prepare_and_hook() {
    std::vector<unsigned char> base_vec(kMpRoleRva + 16u, 0);
    unsigned char* base = base_vec.data();

    // Explicit opt-out skips this hook.
    g_create_calls = 0;
    assert(SetEnvironmentVariableW(L"V3PERF_INFRA_SERIAL", L"1"));
    assert(install(base, false) && g_create_calls == 0 && !g_enabled.load());
    assert(!install(nullptr, true) && g_create_calls == 0 && !g_enabled.load());
    assert(SetEnvironmentVariableW(L"V3PERF_INFRA_SERIAL", L"0"));
    std::memcpy(base + kInfraTaskSetupRva, kInfraTaskSetupSig, 24);
    assert(install(base, true) && g_create_calls == 0 && !g_enabled.load());
    assert(SetEnvironmentVariableW(L"V3PERF_INFRA_SERIAL", nullptr));

    // Reject even a mismatch in the last signature byte before creating any hook.
    base[kInfraTaskSetupRva + 23] ^= 1u;
    assert(!install(base, true) && g_create_calls == 0 && !g_enabled.load());
    base[kInfraTaskSetupRva + 23] ^= 1u;

    // MH_CreateHook failure returns false and leaves g_enabled false.
    g_create_status = MH_ERROR_UNSUPPORTED_FUNCTION;
    assert(!install(base, true) && g_create_calls == 1 && !g_enabled.load());
    g_create_status = MH_OK;
    g_missing_original = true;
    assert(!install(base, true) && g_create_calls == 2 && !g_enabled.load());
    g_missing_original = false;
    assert(g_enable_calls == 0 && g_remove_calls == 1);

    // After the core batch is live, only this target may be enabled or removed.
    g_enable_status = MH_ERROR_MEMORY_PROTECT;
    assert(!install(base, true) && !g_enabled.load());
    assert(g_enable_calls == 1 && g_remove_calls == 2);
    g_enable_status = MH_OK;

    // Valid install enables hook on exact RVA.
    g_create_calls = 0;
    assert(install(base, true) && g_create_calls == 1 && g_enabled.load());
    assert(g_enable_calls == 2 && g_remove_calls == 2);
    assert(g_last_target == base + kInfraTaskSetupRva);

    // SP role=0 preserves parallel bit 0.
    base[kMpRoleRva] = 0;
    std::uint32_t desc = 0x10u;
    g_orig_set_flag = 1u;
    hook_setup(nullptr, &desc);
    assert(desc == 0x11u && g_orig_calls == 1);

    // MP client role=1 flips bit 0 -> bit 1, preserving bit 4.
    base[kMpRoleRva] = 1;
    desc = 0x10u;
    hook_setup(nullptr, &desc);
    assert(desc == 0x12u && g_orig_calls == 2);

    // MP host role=2 with bit0|bit1 -> bit1 only.
    base[kMpRoleRva] = 2;
    desc = 0x02u;
    hook_setup(nullptr, &desc);
    assert(desc == 0x02u && g_orig_calls == 3);

    // MP host with bit 0 clear leaves flags untouched.
    desc = 0x04u;
    g_orig_set_flag = 0u;
    hook_setup(nullptr, &desc);
    assert(desc == 0x04u && g_orig_calls == 4);

    // role > 2 leaves parallel bit 0 untouched.
    base[kMpRoleRva] = 3;
    desc = 0x00u;
    g_orig_set_flag = 1u;
    hook_setup(nullptr, &desc);
    assert(desc == 0x01u && g_orig_calls == 5);

    // Null desc is safe.
    base[kMpRoleRva] = 1;
    hook_setup(nullptr, nullptr);
    assert(g_orig_calls == 6);

    char line[128]{};
    assert(format_summary(line, sizeof(line), false, 99u) == 0);
    assert(format_summary(line, 10u, true, 99u) == 0);
#ifdef V3_PROFILE
    const std::size_t n = summary(line, sizeof(line));
    assert(n == std::strlen(line));
    assert(std::strcmp(line, "[diag_infra_fix] enabled=1 serialized=2\n") == 0);
#else
    assert(summary(line, sizeof(line)) == 0);
    const std::size_t n = format_summary(line, sizeof(line), true, 2u);
    assert(n == std::strlen(line));
    assert(std::strcmp(line, "[diag_infra_fix] enabled=1 serialized=2\n") == 0);
#endif
}

} // namespace

extern "C" MH_STATUS WINAPI MH_CreateHook(LPVOID target, LPVOID, LPVOID* original) {
    ++g_create_calls;
    g_last_target = target;
    if (original && !g_missing_original) *original = reinterpret_cast<LPVOID>(fake_orig_setup);
    return g_create_status;
}

extern "C" MH_STATUS WINAPI MH_EnableHook(LPVOID target) {
    assert(target && target == g_last_target && orig_setup == fake_orig_setup);
    ++g_enable_calls;
    return g_enable_status;
}

extern "C" MH_STATUS WINAPI MH_RemoveHook(LPVOID target) {
    assert(target && target == g_last_target);
    ++g_remove_calls;
    return MH_OK;
}

int main() {
    test_rewrite_and_roles();
    test_prepare_and_hook();
    std::puts("ok: infra_sync_fix flags, role gating, env toggle, sig check, MH failure, summary");
    return 0;
}
