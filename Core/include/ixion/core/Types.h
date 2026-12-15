#pragma once

#include <cstddef>
#include <cstdint>

namespace ixion {

using u8  = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

using i8  = std::int8_t;
using i16 = std::int16_t;
using i32 = std::int32_t;
using i64 = std::int64_t;

using f32 = float;
using f64 = double;

using usize = std::size_t;
using uptr  = std::uintptr_t;

constexpr usize Kilobytes(usize kb) noexcept { return kb * 1024ULL; }
constexpr usize Megabytes(usize mb) noexcept { return mb * 1024ULL * 1024ULL; }

} // namespace ixion