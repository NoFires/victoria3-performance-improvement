#pragma once
#include <cstddef>
#include <cstdint>
namespace v3::action_batch {
bool prepare(unsigned char* image, std::uint64_t mode, bool record) noexcept;
std::size_t summary(char* buf, std::size_t cap) noexcept;
} // namespace v3::action_batch
