// Tests v3mac::relocate() and install() by really executing the trampolines and hooks.
#include "../src/runtime.cpp"
#include <cinttypes>
#include <iterator>

namespace v3mac {
const std::uint8_t kGameUuid[16] = {};  // uuid_matches() is not under test
}

// Each function under test takes (x0, x1) and returns x0. The instruction being relocated is one
// of the first four; everything from offset 16 on runs in place, reached through the trampoline.
// ALT keeps a function in the same linker atom as the block before it (its backward targets).
#define ENTRY(name) ".globl _" #name "\n.p2align 2\n_" #name ":\n"
#define ALT(name) ".globl _" #name "\n.alt_entry _" #name "\n_" #name ":\n"
// Branch to a target after the moved bytes (FWD) or before the function (BACK). The branch label
// is L<name>. Falling through reaches "+0x10"; the target adds 0x100.
#define FWD(name, i0, i1, i2, i3) \
    ENTRY(name) i0 "\n" i1 "\n" i2 "\n" i3 "\n add x0, x0, #0x10\n ret\n" \
    "L" #name ":\n add x0, x0, #0x100\n ret\n"
#define BACK(name, i0, i1, i2, i3) \
    ENTRY(name##_block) "L" #name ":\n add x0, x0, #0x100\n ret\n" \
    ALT(name) i0 "\n" i1 "\n" i2 "\n" i3 "\n add x0, x0, #0x10\n ret\n"
#define A1 "add x0, x0, #1"
#define A2 "add x0, x0, #2"
#define A4 "add x0, x0, #4"

asm(".text\n"
    // b
    ENTRY(t_b_fwd)
    "add x0, x0, #1\n b Lt_b_fwd\n add x0, x0, #100\n add x0, x0, #100\n add x0, x0, #100\n ret\n"
    "Lt_b_fwd:\n add x0, x0, #10\n ret\n"
    ENTRY(t_b_back_block)
    "Lt_b_back:\n add x0, x0, #20\n ret\n"
    ALT(t_b_back)
    "add x0, x0, #1\n add x0, x0, #2\n add x0, x0, #4\n b Lt_b_back\n ret\n"
    // bl: the callee returns into the trampoline, which must carry on with the moved code
    ENTRY(t_bl_fwd)
    "stp x29, x30, [sp, #-16]!\n bl Lt_bl_fwd\n add x0, x0, #1\n add x0, x0, #2\n"
    "add x0, x0, #4\n ldp x29, x30, [sp], #16\n ret\n"
    "Lt_bl_fwd:\n add x0, x0, #100\n ret\n"
    ENTRY(t_bl_back_block)
    "Lt_bl_back:\n add x0, x0, #200\n ret\n"
    ALT(t_bl_back)
    "stp x29, x30, [sp, #-16]!\n add x0, x0, #1\n add x0, x0, #2\n bl Lt_bl_back\n"
    "add x0, x0, #4\n ldp x29, x30, [sp], #16\n ret\n"
    // conditional branches on x1, at every position, both directions
    FWD(t_cbz_x, "cbz x1, Lt_cbz_x", A1, A2, A4)
    BACK(t_cbnz_x, A1, A2, "cbnz x1, Lt_cbnz_x", A4)
    BACK(t_cbz_w, A1, "cbz w1, Lt_cbz_w", A2, A4)
    FWD(t_cbnz_w, A1, A2, A4, "cbnz w1, Lt_cbnz_w")
    FWD(t_tbz63, "tbz x1, #63, Lt_tbz63", A1, A2, A4)
    FWD(t_tbz0, A1, "tbz w1, #0, Lt_tbz0", A2, A4)
    BACK(t_tbz40, A1, "tbz x1, #40, Lt_tbz40", A2, A4)
    BACK(t_tbnz31, A1, A2, "tbnz w1, #31, Lt_tbnz31", A4)
    BACK(t_tbnz32, A1, A2, "tbnz x1, #32, Lt_tbnz32", A4)
    FWD(t_tbnz3, A1, A2, A4, "tbnz x1, #3, Lt_tbnz3")
    FWD(t_blt, "cmp x1, #5", "b.lt Lt_blt", A1, A2)
    BACK(t_bhi, A1, A2, "cmp x1, #5", "b.hi Lt_bhi")
    FWD(t_beq, A1, "cmp x1, #5", "b.eq Lt_beq", A2)
    // flags set in the moved bytes are still live after both kinds of jump back
    ENTRY(t_flags)
    "cmp x0, x1\n nop\n nop\n nop\n cset x0, lt\n cset x2, lo\n add x0, x0, x2, lsl #1\n ret\n"
    ENTRY(t_flags_taken_block)
    "Lt_flags_taken:\n cset x2, mi\n add x0, x2, #2\n ret\n"
    ALT(t_flags_taken)
    "add x2, x0, #0\n cmp x2, x1\n nop\n b.ne Lt_flags_taken\n mov x0, #1\n ret\n"
    // shape of the real refresh entry: ldr (immediate, not literal) then cbz around a frame
    ENTRY(t_refresh_shape)
    "ldrsw x8, [x1, #4]\n cbz w8, Lt_refresh_out\n sub sp, sp, #32\n stp x29, x30, [sp, #16]\n"
    "add x0, x0, x8\n ldp x29, x30, [sp, #16]\n add sp, sp, #32\n"
    "Lt_refresh_out:\n ret\n"
    ENTRY(t_plain)
    "sub sp, sp, #32\n stp x29, x30, [sp, #16]\n add x29, sp, #16\n str x0, [sp, #8]\n"
    "ldr x0, [sp, #8]\n add x0, x0, #7\n ldp x29, x30, [sp, #16]\n add sp, sp, #32\n ret\n"
    // adr with all four low-bit patterns; x0 points at four result words
    ENTRY(t_adr_fwd)
    "adr x1, Lt_adr_fwd\n adr x2, Lt_adr_fwd+1\n adr x3, Lt_adr_fwd+2\n adr x4, Lt_adr_fwd+3\n"
    "stp x1, x2, [x0]\n stp x3, x4, [x0, #16]\n ret\n"
    "Lt_adr_fwd:\n .quad 0x1122334455667788\n"
    ENTRY(t_adr_back_block)
    "Lt_adr_back:\n .quad 0x8877665544332211\n"
    ALT(t_adr_back)
    "adr x1, Lt_adr_back\n adr x2, Lt_adr_back+1\n adr x3, Lt_adr_back+2\n adr x4, Lt_adr_back+3\n"
    "stp x1, x2, [x0]\n stp x3, x4, [x0, #16]\n ret\n"
    // adrp forward into __DATA, backward to a page well before the code
    ENTRY(t_adrp_fwd)
    "adrp x1, _g_first@PAGE\n add x1, x1, _g_first@PAGEOFF\n ldr x0, [x1]\n adrp x2, _g_second@PAGE\n"
    "add x2, x2, _g_second@PAGEOFF\n ldr x2, [x2]\n add x0, x0, x2\n ret\n"
    ENTRY(t_far_data)
    ".quad 0x0badc0de12345678\n .space 0x8000\n"
    ALT(t_adrp_back)
    "adrp x1, _t_far_data@PAGE\n add x1, x1, _t_far_data@PAGEOFF\n ldr x0, [x1]\n add x0, x0, #1\n"
    "add x0, x0, #2\n ret\n"
    // install() targets
    ENTRY(t_pair_a) "add x0, x0, #1\n add x0, x0, #2\n add x0, x0, #3\n add x0, x0, #4\n ret\n"
    ENTRY(t_pair_b) "add x0, x0, #5\n add x0, x0, #6\n add x0, x0, #7\n add x0, x0, #8\n ret\n"
    ENTRY(t_literal)
    "ldr x1, Lt_literal\n add x0, x0, x1\n nop\n nop\n ret\n .p2align 3\n"
    "Lt_literal:\n .quad 40\n"
    // the first 16 bytes straddle a 16 KiB page boundary
    ".p2align 14\n"
    ENTRY(t_straddle_pad) ".space 16384 - 8\n"
    ALT(t_straddle)
    "add x0, x0, #1\n add x0, x0, #2\n add x0, x0, #4\n add x0, x0, #8\n add x0, x0, #16\n ret\n"
    ".p2align 2\n");

#define DECLARE(name) extern "C" std::uint64_t name(std::uint64_t, std::uint64_t)
DECLARE(t_b_fwd); DECLARE(t_b_back); DECLARE(t_bl_fwd); DECLARE(t_bl_back);
DECLARE(t_cbz_x); DECLARE(t_cbnz_x); DECLARE(t_cbz_w); DECLARE(t_cbnz_w);
DECLARE(t_tbz63); DECLARE(t_tbz0); DECLARE(t_tbz40); DECLARE(t_tbnz31); DECLARE(t_tbnz32); DECLARE(t_tbnz3);
DECLARE(t_blt); DECLARE(t_bhi); DECLARE(t_beq); DECLARE(t_flags); DECLARE(t_flags_taken);
DECLARE(t_refresh_shape); DECLARE(t_plain); DECLARE(t_adr_fwd); DECLARE(t_adr_back);
DECLARE(t_adrp_fwd); DECLARE(t_adrp_back); DECLARE(t_far_data);
DECLARE(t_pair_a); DECLARE(t_pair_b); DECLARE(t_literal); DECLARE(t_straddle);

extern "C" {
__attribute__((used)) std::uint64_t g_first = 1000;
__attribute__((used)) std::uint64_t g_second = 337;
}

namespace {

using Fn = std::uint64_t (*)(std::uint64_t, std::uint64_t);
int checks = 0, failures = 0;

void expect(bool ok, const char* what, int line, std::uint64_t got = 0, std::uint64_t want = 0) {
    ++checks;
    if (ok) return;
    ++failures;
    std::fprintf(stderr, "FAIL line %d: %s (got %#" PRIx64 ", want %#" PRIx64 ")\n", line, what, got, want);
}
#define CHECK(c) expect((c), #c, __LINE__)
#define CHECK_EQ(a, b) do { const std::uint64_t got_ = (a), want_ = (b); \
    expect(got_ == want_, #a " == " #b, __LINE__, got_, want_); } while (0)

std::uintptr_t address(Fn f) { return reinterpret_cast<std::uintptr_t>(f); }
const std::uint32_t* words(Fn f) { return reinterpret_cast<const std::uint32_t*>(f); }

// Relocates the first four instructions of f into fresh executable memory.
Fn trampoline(Fn f) {
    std::uint32_t out[48];
    const auto n = v3mac::relocate(words(f), address(f), out, std::size(out));
    CHECK(n > 0);
    if (!n) std::exit(1);
    const auto task = mach_task_self();
    mach_vm_address_t memory = 0;
    if (mach_vm_allocate(task, &memory, 0x4000, VM_FLAGS_ANYWHERE)) std::exit(1);
    if (mach_vm_write(task, memory, reinterpret_cast<vm_offset_t>(out), static_cast<mach_msg_type_number_t>(n * 4)))
        std::exit(1);
    if (mach_vm_protect(task, memory, 0x4000, false, VM_PROT_READ | VM_PROT_EXECUTE)) std::exit(1);
    sys_icache_invalidate(reinterpret_cast<void*>(memory), n * 4);
    return reinterpret_cast<Fn>(memory);
}

// Encoders for the word-level cases; offsets are in bytes from the instruction itself.
constexpr std::uint32_t kNop = 0xd503201f;
std::uint32_t field(std::int64_t offset, unsigned bits) {
    return static_cast<std::uint32_t>(offset >> 2) & ((1u << bits) - 1);
}
std::uint32_t enc_b(std::int64_t o) { return 0x14000000 | field(o, 26); }
std::uint32_t enc_bl(std::int64_t o) { return 0x94000000 | field(o, 26); }
std::uint32_t enc_bcond(unsigned cond, std::int64_t o) { return 0x54000000 | field(o, 19) << 5 | cond; }
std::uint32_t enc_cb(bool nz, bool wide, unsigned rt, std::int64_t o) {
    return 0x34000000 | std::uint32_t{wide} << 31 | std::uint32_t{nz} << 24 | field(o, 19) << 5 | rt;
}
std::uint32_t enc_tb(bool nz, unsigned bit, unsigned rt, std::int64_t o) {
    return 0x36000000 | (bit >> 5) << 31 | std::uint32_t{nz} << 24 | (bit & 31) << 19 | field(o, 14) << 5 | rt;
}
std::uint32_t enc_adr(bool page, unsigned rd, std::int64_t imm) {
    const auto v = static_cast<std::uint32_t>(imm) & 0x1fffff;
    return 0x10000000 | std::uint32_t{page} << 31 | (v & 3) << 29 | (v >> 2) << 5 | rd;
}
std::uint64_t literal(const std::uint32_t* p) { return p[0] | static_cast<std::uint64_t>(p[1]) << 32; }

struct Conditional {
    const char* name;
    Fn f;
    std::uint64_t before, all_adds;          // sum added ahead of the branch, and by all adds
    std::vector<std::uint64_t> taken, not_taken;  // values of x1
};

void test_conditionals() {
    constexpr std::uint64_t one = 1, high = one << 32, all = ~std::uint64_t{0};
    const Conditional cases[] = {
        {"cbz x", t_cbz_x, 0, 7, {0}, {5, high}},
        {"cbnz x", t_cbnz_x, 3, 7, {5, high, all}, {0}},
        {"cbz w", t_cbz_w, 1, 7, {0, high}, {1, all}},       // only the low word counts
        {"cbnz w", t_cbnz_w, 7, 7, {1, all}, {0, high}},
        {"tbz #63", t_tbz63, 0, 7, {0, all >> 1}, {one << 63}},
        {"tbz w #0", t_tbz0, 1, 7, {0, 2}, {1}},
        {"tbz #40", t_tbz40, 1, 7, {0, ~(one << 40)}, {one << 40}},
        {"tbnz w #31", t_tbnz31, 3, 7, {one << 31}, {0, ~(one << 31)}},
        {"tbnz #32", t_tbnz32, 3, 7, {high}, {0, ~high}},
        {"tbnz #3", t_tbnz3, 7, 7, {8}, {0, ~std::uint64_t{8}}},
        {"b.lt", t_blt, 0, 3, {4, all /* -1 */}, {5, 6}},
        {"b.hi", t_bhi, 3, 3, {6, all}, {5, 0}},
        {"b.eq", t_beq, 1, 3, {5}, {4, 6}},
    };
    for (const auto& c : cases) {
        const auto moved = trampoline(c.f);
        for (const bool take : {true, false})
            for (const auto x1 : take ? c.taken : c.not_taken) {
                const std::uint64_t want = 0x1000 + (take ? c.before + 0x100 : c.all_adds + 0x10);
                const auto native = c.f(0x1000, x1), ours = moved(0x1000, x1);
                expect(native == want, c.name, __LINE__, native, want);  // the case itself is sound
                expect(ours == want, c.name, __LINE__, ours, want);
            }
    }
}

void test_execution() {
    for (const auto& [f, add] : {std::pair<Fn, std::uint64_t>{t_b_fwd, 11}, {t_b_back, 27},
                                 {t_bl_fwd, 107}, {t_bl_back, 207}, {t_plain, 7}}) {
        const auto moved = trampoline(f);
        for (const std::uint64_t x : {std::uint64_t{0}, std::uint64_t{5}, ~std::uint64_t{0}}) {
            CHECK_EQ(f(x, 0), x + add);
            CHECK_EQ(moved(x, 0), x + add);
        }
    }

    const auto flags = trampoline(t_flags), taken = trampoline(t_flags_taken);
    const std::uint64_t values[] = {0, 1, 5, ~std::uint64_t{0}, std::uint64_t{1} << 63};
    for (const auto a : values)
        for (const auto b : values) {
            CHECK_EQ(flags(a, b), t_flags(a, b));
            CHECK_EQ(taken(a, b), t_flags_taken(a, b));
        }

    const auto shape = trampoline(t_refresh_shape);
    for (const std::int32_t n : {0, 1, -7, 123456}) {
        const std::int32_t data[] = {99, n};
        const auto x1 = reinterpret_cast<std::uint64_t>(data);
        CHECK_EQ(shape(1000, x1), 1000 + static_cast<std::uint64_t>(std::int64_t{n}));
    }

    for (const Fn f : {t_adr_fwd, t_adr_back}) {
        std::uint64_t native[4] = {}, ours[4] = {};
        f(reinterpret_cast<std::uint64_t>(native), 0);
        trampoline(f)(reinterpret_cast<std::uint64_t>(ours), 0);
        CHECK(!std::memcmp(native, ours, sizeof(native)));
        for (unsigned i = 1; i < 4; ++i) CHECK_EQ(ours[i], ours[0] + i);
        CHECK(f == t_adr_fwd ? ours[0] > address(f) : ours[0] < address(f));
        CHECK_EQ(*reinterpret_cast<const std::uint64_t*>(ours[0]),
                 f == t_adr_fwd ? 0x1122334455667788u : 0x8877665544332211u);
    }

    CHECK((reinterpret_cast<std::uintptr_t>(&g_first) & ~0xfffu) > (address(t_adrp_fwd) & ~0xfffu));
    CHECK_EQ(trampoline(t_adrp_fwd)(0, 0), 1337u);
    CHECK((address(t_far_data) & ~0xfffu) < (address(t_adrp_back) & ~0xfffu));
    CHECK_EQ(trampoline(t_adrp_back)(0, 0), 0x0badc0de12345678u + 3);
}

void test_words() {
    using v3mac::relocate;
    // The encoders agree with the assembler.
    CHECK_EQ(words(t_cbz_x)[0], enc_cb(false, true, 1, 24));
    CHECK_EQ(words(t_tbz63)[0], enc_tb(false, 63, 1, 24));
    CHECK_EQ(words(t_b_fwd)[1], enc_b(20));
    CHECK_EQ(words(t_adr_fwd)[1], enc_adr(false, 2, 28 - 4 + 1));

    std::uint32_t out[64];
    std::uint32_t plain[4] = {0xd10083ff, 0xa9017bfd, 0x910043fd, 0xf90007e0};
    CHECK_EQ(relocate(plain, 0x100004000, out, 64), 8u);
    CHECK(!std::memcmp(out, plain, sizeof(plain)));
    CHECK_EQ(out[4], 0x58000051u);
    CHECK_EQ(out[5], 0xd61f0220u);
    CHECK_EQ(literal(out + 6), 0x100004010u);

    // Loads through registers or immediates share bits with literal loads but must be copied.
    for (const std::uint32_t load : {0xf9400000u, 0xb9800000u, 0xa9400000u, 0xf8400000u, 0xf8606800u,
                                     0x3dc00000u, 0xd9400000u, 0x885f7c00u}) {
        std::uint32_t code[4] = {load, load, load, load};
        CHECK_EQ(relocate(code, 0x100004000, out, 64), 8u);
        CHECK(!std::memcmp(out, code, sizeof(code)));
    }

    // Extreme displacements keep their sign.
    constexpr std::uint64_t pc = 0x300000000, end = pc + 16;
    for (unsigned i = 0; i < 4; ++i) {
        const std::uint64_t here = pc + i * 4;
        const auto run = [&](std::uint32_t w) {
            std::uint32_t code[4] = {kNop, kNop, kNop, kNop};
            code[i] = w;
            const auto n = relocate(code, pc, out, 64);
            CHECK(n > 0);
            if (n) CHECK_EQ(literal(out + n - 2), end);
            return n;
        };
        // the largest offsets, and the nearest ones on either side of the moved bytes
        for (const std::int64_t o : {-(std::int64_t{1} << 27), (std::int64_t{1} << 27) - 4,
                                     -4 - std::int64_t{i} * 4, 16 - std::int64_t{i} * 4}) {
            run(enc_b(o));
            CHECK_EQ(literal(out + i + 2), here + static_cast<std::uint64_t>(o));
            run(enc_bl(o));
            CHECK_EQ(out[i], 0x58000071u);
            CHECK_EQ(out[i + 1], 0xd63f0220u);
            CHECK_EQ(out[i + 2], 0x14000003u);
            CHECK_EQ(literal(out + i + 3), here + static_cast<std::uint64_t>(o));
        }
        const auto conditional = [&](std::uint32_t w, std::uint32_t kept, std::int64_t o) {
            run(w);
            CHECK_EQ(out[i], kept);
            CHECK_EQ(out[i + 1], 0x14000005u);
            CHECK_EQ(out[i + 2], 0x58000051u);
            CHECK_EQ(out[i + 3], 0xd61f0220u);
            CHECK_EQ(literal(out + i + 4), here + static_cast<std::uint64_t>(o));
        };
        for (const std::int64_t o : {-(std::int64_t{1} << 20), (std::int64_t{1} << 20) - 4})
            for (unsigned cond = 0; cond < 16; ++cond) conditional(enc_bcond(cond, o), enc_bcond(cond, 8), o);
        for (const std::int64_t o : {-(std::int64_t{1} << 20), (std::int64_t{1} << 20) - 4})
            for (const bool nz : {false, true})
                for (const bool wide : {false, true}) conditional(enc_cb(nz, wide, 30, o), enc_cb(nz, wide, 30, 8), o);
        for (const std::int64_t o : {-(std::int64_t{1} << 15), (std::int64_t{1} << 15) - 4})
            for (const bool nz : {false, true})
                for (const unsigned bit : {0u, 31u, 32u, 63u}) conditional(enc_tb(nz, bit, 17, o), enc_tb(nz, bit, 17, 8), o);
        for (const std::int64_t imm : {-(std::int64_t{1} << 20), (std::int64_t{1} << 20) - 1, std::int64_t{-1}, std::int64_t{3}})
            for (const bool page : {false, true})
                for (const unsigned rd : {0u, 8u, 30u}) {
                    run(enc_adr(page, rd, imm));
                    CHECK_EQ(out[i], 0x58000040u | rd);
                    CHECK_EQ(out[i + 1], 0x14000003u);
                    CHECK_EQ(literal(out + i + 2), page ? (here & ~std::uint64_t{0xfff}) + static_cast<std::uint64_t>(imm * 4096)
                                                        : here + static_cast<std::uint64_t>(imm));
                }
    }
}

std::vector<std::uint32_t (*)(std::int64_t)> branch_kinds() {
    return {
        [](std::int64_t o) { return enc_b(o); },
        [](std::int64_t o) { return enc_bl(o); },
        [](std::int64_t o) { return enc_bcond(0, o); },
        [](std::int64_t o) { return enc_cb(false, true, 0, o); },
        [](std::int64_t o) { return enc_cb(true, false, 3, o); },
        [](std::int64_t o) { return enc_tb(false, 40, 0, o); },
        [](std::int64_t o) { return enc_tb(true, 2, 5, o); },
    };
}

void test_refusals() {
    using v3mac::relocate;
    constexpr std::uint64_t pc = 0x100004000;
    std::uint32_t out[64];
    for (const auto make : branch_kinds())
        for (int i = 0; i < 4; ++i) {
            std::uint32_t code[4] = {kNop, kNop, kNop, kNop};
            for (const int target : {0, 4, 8, 12}) {
                code[i] = make(target - i * 4);
                CHECK_EQ(relocate(code, pc, out, 64), 0u);
            }
            for (const int target : {-4, 16, 20}) {  // just outside the moved bytes
                code[i] = make(target - i * 4);
                CHECK(relocate(code, pc, out, 64) > 0);
            }
        }
    // ldr w/x, ldrsw, prfm, ldr s/d/q, all PC-relative
    for (const std::uint32_t load : {0x18000000u, 0x58000000u, 0x98000000u, 0xd8000000u, 0x1c000000u, 0x5c000000u, 0x9c000000u})
        for (int i = 0; i < 5; ++i)
            for (const int offset : {-64, 8, 4096}) {
                std::uint32_t code[5] = {kNop, kNop, kNop, kNop, kNop};
                code[i] = load | field(offset, 19) << 5 | 1;
                CHECK(i < 4 ? relocate(code, pc, out, 64) == 0 : relocate(code, pc, out, 64) == 8);
            }
    CHECK_EQ(relocate(words(t_literal), address(t_literal), out, 64), 0u);
    // bc.cond, and values the closing jump through x17 would destroy
    const std::uint32_t refused[] = {
        enc_bcond(0, 64) | 16,  // bc.eq
        0xaa0003f0, 0xaa0003f1,  // mov x16, x0 ; mov x17, x0
        0x91000410, 0xd2800031,  // add x16, x0, #1 ; mov x17, #1
        0xf9400011, 0xa9404400,  // ldr x17, [x0] ; ldp x0, x17, [x0]
        enc_adr(false, 16, 64), enc_adr(true, 17, 1),
    };
    for (const auto w : refused)
        for (int i = 0; i < 4; ++i) {
            std::uint32_t code[4] = {kNop, kNop, kNop, kNop};
            code[i] = w;
            CHECK_EQ(relocate(code, pc, out, 64), 0u);
        }
}

void test_capacity() {
    using v3mac::relocate;
    constexpr std::uint64_t pc = 0x100004000;
    constexpr std::uint32_t canary = 0xdeadbeef;
    std::vector<std::vector<std::uint32_t>> sequences = {{kNop, kNop, kNop, kNop}};
    for (const auto make : branch_kinds())
        sequences.push_back({make(64), make(64), make(64), make(64)});
    sequences.push_back({enc_adr(true, 0, 1), enc_bl(64), enc_bcond(1, -64), kNop});
    std::size_t largest = 0;
    for (const auto& code : sequences) {
        std::uint32_t out[64];
        const auto need = relocate(code.data(), pc, out, 64);
        CHECK(need >= 8);
        largest = std::max(largest, need);
        for (std::size_t capacity = 0; capacity <= need + 1; ++capacity) {
            std::fill(std::begin(out), std::end(out), canary);
            CHECK_EQ(relocate(code.data(), pc, out, capacity), capacity < need ? 0 : need);
            for (std::size_t i = capacity; i < 64; ++i)
                if (out[i] != canary) { expect(false, "wrote past capacity", __LINE__, i, capacity); break; }
        }
    }
    CHECK_EQ(largest, 28u);
    CHECK(largest <= v3mac::kSlot);
}

__attribute__((noinline)) std::uint64_t victim(std::uint64_t a, std::uint64_t b) {
    volatile std::uint64_t spill[8];
    for (unsigned i = 0; i < 8; ++i) spill[i] = a * i + b;
    return spill[3] + spill[7];
}

constexpr unsigned kHooked = 5;
Fn original[kHooked];
unsigned hits[kHooked];
template<unsigned N>
std::uint64_t replacement(std::uint64_t a, std::uint64_t b) {
    ++hits[N];
    return original[N](a, b) + (std::uint64_t{N + 1} << 40);
}

bool patched(Fn f, Fn to) {
    const auto* w = words(f);
    return w[0] == 0x58000050 && w[1] == 0xd61f0200 && literal(w + 2) == address(to);
}

void test_install() {
    const Fn targets[kHooked] = {victim, t_pair_a, t_pair_b, t_straddle, t_refresh_shape};
    const Fn replacements[kHooked] = {replacement<0>, replacement<1>, replacement<2>, replacement<3>, replacement<4>};
    const auto hook = [&](unsigned i) {
        return v3mac::Hook{reinterpret_cast<void*>(targets[i]), reinterpret_cast<void*>(replacements[i]),
                           reinterpret_cast<void**>(&original[i])};
    };
    volatile Fn call[kHooked];  // no inlining, folding or reuse of earlier results
    std::uint32_t before[kHooked][4];
    for (unsigned i = 0; i < kHooked; ++i) {
        call[i] = targets[i];
        std::memcpy(before[i], words(targets[i]), 16);
    }
    CHECK((address(t_straddle) & ~std::uintptr_t{0x3fff}) != ((address(t_straddle) + 15) & ~std::uintptr_t{0x3fff}));
    CHECK((address(t_pair_a) & ~std::uintptr_t{0x3fff}) == ((address(t_pair_b) + 15) & ~std::uintptr_t{0x3fff}));

    const std::int32_t data[] = {0, 9};
    const auto argument = [&](unsigned i) { return i == 4 ? reinterpret_cast<std::uint64_t>(data) : 11u; };
    std::uint64_t plain[kHooked];
    for (unsigned i = 0; i < kHooked; ++i) plain[i] = call[i](100, argument(i));
    CHECK_EQ(plain[0], victim(100, 11));

    CHECK(v3mac::install(nullptr, 0));
    // All or nothing: one unusable entry must leave every other function alone.
    Fn unused = nullptr;
    const v3mac::Hook bad[] = {
        {reinterpret_cast<void*>(t_literal), reinterpret_cast<void*>(replacements[0]), reinterpret_cast<void**>(&unused)},
        {reinterpret_cast<void*>(&g_first), reinterpret_cast<void*>(replacements[0]), reinterpret_cast<void**>(&unused)},
        {reinterpret_cast<char*>(targets[0]) + 2, reinterpret_cast<void*>(replacements[0]), reinterpret_cast<void**>(&unused)},
    };
    for (const auto& b : bad) {
        const v3mac::Hook list[] = {hook(0), b};
        CHECK(!v3mac::install(list, 2));
        CHECK(!std::memcmp(before[0], words(targets[0]), 16));
        CHECK(!original[0] && !unused);
    }

    const v3mac::Hook hooks[] = {hook(0), hook(1), hook(2), hook(3), hook(4)};
    CHECK(v3mac::install(hooks, kHooked));
    for (unsigned i = 0; i < kHooked; ++i) {
        CHECK(patched(targets[i], replacements[i]));
        CHECK(original[i] != nullptr);
        CHECK_EQ(call[i](100, argument(i)), plain[i] + (std::uint64_t{i + 1} << 40));
        CHECK_EQ(hits[i], 1u);
        CHECK_EQ(original[i](100, argument(i)), plain[i]);  // the trampoline is the native function
        CHECK_EQ(hits[i], 1u);
    }
    // Untouched code sharing the replaced pages still runs.
    CHECK_EQ(t_plain(1, 0), 8u);
    CHECK_EQ(t_b_back(1, 0), 28u);
    // A second hook on the same entry is refused, and the first one stays.
    Fn again = nullptr;
    const v3mac::Hook twice{reinterpret_cast<void*>(targets[1]), reinterpret_cast<void*>(replacements[0]),
                            reinterpret_cast<void**>(&again)};
    CHECK(!v3mac::install(&twice, 1));
    CHECK(!again && patched(targets[1], replacements[1]));
    CHECK_EQ(call[1](100, 11), plain[1] + (std::uint64_t{2} << 40));
}

} // namespace

int main() {
    setenv("V3PERF_LOG", "/dev/null", 1);  // the refusals below are expected
    test_words();
    test_refusals();
    test_capacity();
    test_conditionals();
    test_execution();
    test_install();  // last: it patches this binary
    std::printf("runtime_test: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
