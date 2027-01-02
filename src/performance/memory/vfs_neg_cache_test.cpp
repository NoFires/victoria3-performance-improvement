#ifdef NDEBUG
#undef NDEBUG
#endif
#include "vfs_neg_cache.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace vnc = v3::vfs_neg_cache;

namespace {

void test_normalize_and_hash() {
    std::uint64_t h1 = 0, h2 = 0, h3 = 0;
    assert(vnc::normalize_and_hash("common/defines/00_defines.txt", h1) == 29);
    assert(vnc::normalize_and_hash("COMMON/Defines/00_DEFINES.TXT", h2) == 29);
    assert(h1 == h2 && (h1 & 1ULL) == 1ULL);
    assert(h1 == vnc::fnv1a_lower_bytes("common/defines/00_defines.txt", 29));

    assert(vnc::normalize_and_hash("common/a.txt", h3) > 0 && h3 != h1);

    // Unsafe paths must ALL return -1 (zero false-negative contract).
    const char* bad_paths[] = {
        nullptr,
        "",
        "/",
        "/common/a.txt",
        "common/",
        "common//a.txt",
        "common/./a.txt",
        "common/../a.txt",
        ".",
        "..",
        "common\\a.txt",
        "common/COMMON~1/a.txt",
        "common/a~1.txt",
        "common/a:stream",
        "common/a*.txt",
        "common/a?.txt",
        "common/a\".txt",
        "common/a<.txt",
        "common/a>.txt",
        "common/a|.txt",
        "common/a.txt.",
        "common/a.txt ",
        "common/dir /a.txt",
        "common/dir./a.txt",
        "CON",
        "con.txt",
        "common/PRN.gfx",
        "common/aux",
        "common/nul.dat",
        "common/COM1",
        "common/lpt9.txt",
        "common/\x01.txt",
        "common/\x1f.txt",
        "gfx/m\xc3\xa9" "diterran\xc3\xa9" "e.dds", // non-ASCII UTF-8
    };
    for (const char* p : bad_paths) {
        std::uint64_t h = 0;
        assert(vnc::normalize_and_hash(p, h) == -1);
    }

    // COM10 / NUL1 are valid NTFS filenames (only COM1..9, LPT1..9, CON/PRN/AUX/NUL rejected).
    assert(vnc::normalize_and_hash("common/COM10.txt", h1) > 0);
    assert(vnc::normalize_and_hash("common/con_extra.txt", h1) > 0);

    // Length boundary.
    std::string too_long(vnc::kMaxRelPath, 'a');
    assert(vnc::normalize_and_hash(too_long.c_str(), h1) == -1);
    std::string just_ok(vnc::kMaxRelPath - 1u, 'a');
    assert(vnc::normalize_and_hash(just_ok.c_str(), h1) == static_cast<int>(vnc::kMaxRelPath - 1u));
}

void test_root_classification_and_opaque_reuse() {
    char norm[vnc::kMaxRootPath]{};
    const char* game = "c:/games/vic3";
    assert(vnc::normalize_root_path("C:\\Games\\Vic3\\game\\", norm, sizeof(norm)));
    assert(std::strcmp(norm, "c:/games/vic3/game") == 0);
    assert(vnc::classify_normalized_root(norm, game) == vnc::RootClass::game);

    assert(vnc::normalize_root_path("C:/Games/Vic3/jomini", norm, sizeof(norm)));
    assert(vnc::classify_normalized_root(norm, game) == vnc::RootClass::game);

    assert(vnc::normalize_root_path("C:/Games/Vic3/clausewitz/", norm, sizeof(norm)));
    assert(vnc::classify_normalized_root(norm, game) == vnc::RootClass::game);

    assert(vnc::normalize_root_path("C:/Games/Vic3/platform_specific_game_data/", norm, sizeof(norm)));
    assert(vnc::classify_normalized_root(norm, game) == vnc::RootClass::game);

    assert(vnc::normalize_root_path("C:/Games/Vic3/game/dlc/dlc001_test/", norm, sizeof(norm)));
    assert(vnc::classify_normalized_root(norm, game) == vnc::RootClass::dlc);

    // Nested subdirectory inside dlc is NOT a DLC root.
    assert(vnc::normalize_root_path("C:/Games/Vic3/game/dlc/dlc001_test/sub", norm, sizeof(norm)));
    assert(vnc::classify_normalized_root(norm, game) == vnc::RootClass::other);

    // Workshop items can update in place even if their numeric root never changes.
    assert(vnc::normalize_root_path("D:\\Steam\\steamapps\\workshop\\content\\529340\\3385002128\\", norm, sizeof(norm)));
    assert(vnc::classify_normalized_root(norm, game) == vnc::RootClass::other);
    assert(vnc::normalize_root_path("D:/Steam/steamapps/workshop/content/529340/3385002128/game/dlc/dlc001_test", norm, sizeof(norm)));
    assert(vnc::classify_normalized_root(norm, game) == vnc::RootClass::other);

    // Workshop non-digit / nested / user docs / editable local mod / game root rejected.
    assert(vnc::normalize_root_path("D:/Steam/steamapps/workshop/content/529340/not_digits", norm, sizeof(norm)));
    assert(vnc::classify_normalized_root(norm, game) == vnc::RootClass::other);
    assert(vnc::normalize_root_path("D:/Docs/Paradox Interactive/Victoria 3/mod/my_mod", norm, sizeof(norm)));
    assert(vnc::classify_normalized_root(norm, game) == vnc::RootClass::other);
    assert(vnc::normalize_root_path("D:/Docs/Paradox Interactive/Victoria 3", norm, sizeof(norm)));
    assert(vnc::classify_normalized_root(norm, game) == vnc::RootClass::other);
    assert(vnc::normalize_root_path("C:/Games/Vic3", norm, sizeof(norm)));
    assert(vnc::classify_normalized_root(norm, game) == vnc::RootClass::other);
    // Traversal rejected during normalization.
    assert(!vnc::normalize_root_path("C:/Games/Vic3/game/../mod", norm, sizeof(norm)));

    // Pointer-reuse safety: strcmp detects when a recycled opaque pointer refers to another root.
    assert(vnc::opaque_matches("C:\\Games\\Vic3\\game\\dlc\\a\\", "C:\\Games\\Vic3\\game\\dlc\\a\\"));
    assert(!vnc::opaque_matches("C:\\Games\\Vic3\\game\\dlc\\a\\", "C:\\Games\\Vic3\\game\\dlc\\b\\"));
    assert(!vnc::opaque_matches(nullptr, "a"));
}

void test_hash_set_and_mount_override() {
    vnc::RootHashSet mod_high;
    vnc::RootHashSet dlc_mid;
    vnc::RootHashSet base_low;

    auto add = [](vnc::RootHashSet& s, const char* rel) {
        std::uint64_t h = 0;
        assert(vnc::normalize_and_hash(rel, h) > 0);
        assert(s.push(h));
    };

    // Simulate prepend mount order: mod_high -> dlc_mid -> base_low.
    add(mod_high, "common");
    add(mod_high, "common/defines");
    add(mod_high, "common/defines/01_mod.txt");
    add(mod_high, "common/defines/01_mod.txt"); // duplicate dedup
    add(dlc_mid, "common");
    add(dlc_mid, "events");
    add(dlc_mid, "events/dlc_ev.txt");
    for (int i = 0; i < 500; ++i) {
        char buf[64]{};
        std::snprintf(buf, sizeof(buf), "common/items/file_%03d.txt", i);
        add(base_low, buf);
    }
    add(base_low, "common");
    add(base_low, "common/items");
    assert(mod_high.finalize() && dlc_mid.finalize() && base_low.finalize());
    assert(mod_high.size() == 3u);

    auto probe_has = [](const vnc::RootHashSet& s, const char* rel) {
        std::uint64_t h = 0;
        if (vnc::normalize_and_hash(rel, h) < 0) return true; // safe fallback
        return s.contains(h);
    };

    // Higher-priority roots miss base files -> safely fall through to base_low hit.
    const char* target = "COMMON/ITEMS/FILE_250.TXT";
    assert(!probe_has(mod_high, target));
    assert(!probe_has(dlc_mid, target));
    assert(probe_has(base_low, target));

    // Parent dirs are present in root sets (0 false negatives for dir stat).
    assert(probe_has(mod_high, "common/defines"));
    assert(probe_has(dlc_mid, "events"));
    assert(!probe_has(mod_high, "events"));

    // Simulated collision safety: forced hash match turns miss into conservative OS lookup.
    std::uint64_t collide_h = 0;
    assert(vnc::normalize_and_hash("common/defines/01_mod.txt", collide_h) > 0);
    assert(mod_high.contains(collide_h)); // true => "maybe present", zero FN.
}

void test_canary_and_env_summary() {
    vnc::CanaryGate gate;
    gate.reset();
    assert(!gate.is_tripped());
    int verifications = 0;
    for (std::uint64_t i = 1; i <= 128; ++i) {
        if (gate.should_verify(64ULL)) {
            ++verifications;
            gate.record_verify(false);
        }
    }
    assert(verifications == 2 && gate.checked_total.load() == 2u && !gate.is_tripped());
    // Single false negative trips permanently.
    gate.record_verify(true);
    assert(gate.is_tripped() && gate.mismatches.load() == 1u);

    assert(vnc::parse_enabled_env(nullptr));
    assert(vnc::parse_enabled_env("1"));
    assert(!vnc::parse_enabled_env("0"));
    assert(vnc::parse_mode_env(nullptr) == vnc::Mode::on);
    assert(vnc::parse_mode_env("") == vnc::Mode::on);
    assert(vnc::parse_mode_env("measure") == vnc::Mode::measure);
    assert(vnc::parse_mode_env("ON") == vnc::Mode::on);
    assert(vnc::parse_mode_env("off") == vnc::Mode::off);
    assert(vnc::parse_mode_env("0") == vnc::Mode::off);

    // Both native miss paths replace an earlier PhysFS error before returning.
    std::int32_t tls_err = 0;
    assert(vnc::set_err_not_found(&tls_err));
    assert(tls_err == vnc::kPhysfsErrNotFound);
    tls_err = 0x17;
    assert(vnc::set_err_not_found(&tls_err));
    assert(tls_err == vnc::kPhysfsErrNotFound);
    assert(!vnc::set_err_not_found(nullptr));

    char buf[256]{};
    const std::size_t n = vnc::format_summary(
        buf, sizeof(buf), vnc::Mode::on, 0, 22, 2, 36451, 1000, 950, 935, 5, 15, 0);
    assert(n > 0);
    assert(std::string(buf) ==
           "[vfs_neg_cache] mode=on tripped=0 roots=22 skipped_roots=2 keys=36451 "
           "probes=1000 pred_misses=950 fast_skips=935 unsafe=5 canary=15 mismatches=0\n");
    char tiny[8]{};
    assert(vnc::format_summary(tiny, sizeof(tiny), vnc::Mode::off, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0) == 0);
    assert(tiny[0] == '\0');
}

} // namespace

int main() {
    test_normalize_and_hash();
    test_root_classification_and_opaque_reuse();
    test_hash_set_and_mount_override();
    vnc::RootHashSet old;
    assert(old.push(7) && old.finalize() && old.current());
    std::thread(vnc::invalidate_vfs_neg_cache).join();
    assert(!old.current() && old.contains(7)); // storage remains valid for in-flight readers
    vnc::RootHashSet fresh;
    assert(fresh.current());
    test_canary_and_env_summary();
    std::puts("PASS vfs_neg_cache normalize/unsafe, root allowlist, opaque reuse, hash set, mount order, canary, summary");
    return 0;
}
