#pragma once

#include "eval_reject.hpp"
#include "invest_priority_fast.hpp"

namespace v3::eval_reject {
enum class Mode { off, check, fast };
inline constexpr Mode mode = Mode::off;
using invest_priority_fast::PriorityCtx;
using Byte = unsigned char;

struct Loop {
    PriorityCtx* ctx;
    Byte* country;
    Loop* previous;
    bool inside = false;
    Loop(PriorityCtx*, Byte*) noexcept;
    ~Loop() noexcept;
    Loop(const Loop&) = delete;
    Loop& operator=(const Loop&) = delete;
};
bool prepare(Byte* base) noexcept;
std::size_t summary(char*, std::size_t) noexcept;
} // namespace v3::eval_reject
