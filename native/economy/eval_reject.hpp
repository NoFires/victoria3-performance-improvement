#pragma once

namespace v3::eval_reject {

enum class Reason : unsigned { none, priority, foreign, domestic };

constexpr bool allowed(bool multiplayer, bool nested, bool matched, int kind) noexcept {
    return !multiplayer && !nested && matched && kind >= 0 && kind <= 2;
}

// 0x166b814..0x166b89d. The preparation calls supply er+0x45 and
// er+0x30 (below the home threshold). Both survive 0x164d390 unchanged.
constexpr Reason decide(bool bit7, bool preferred, bool er45, bool has_any,
                        bool positive58, bool same_country, int kind, bool below) noexcept {
    if (kind < 0 || kind > 2) return Reason::none;
    if (bit7) return preferred && !er45 ? Reason::priority : Reason::none;
    if (!has_any || !positive58) return Reason::none;
    if (!same_country) return Reason::foreign;
    return kind == 2 || !below ? Reason::domestic : Reason::none;
}

// Within one country and building type, a preferred winner can only be
// replaced by another preferred winner. The foreign gate rejects every
// remaining state. Domestic winners can still change cand+0x58.
// Always recheck cand+0x81 and consume any mode draw in commit order.
constexpr bool stable(Reason reason) noexcept {
    return reason == Reason::priority || reason == Reason::foreign;
}

} // namespace v3::eval_reject
