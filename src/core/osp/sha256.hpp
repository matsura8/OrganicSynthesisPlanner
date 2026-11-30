// Organic Synthesis Planner - SHA-256 (FIPS 180-4) for credential hashes and
// pairing codes (OSP-COMPUTE-06). Small, dependency-free.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace osp {

[[nodiscard]] std::array<std::uint8_t, 32> sha256(std::string_view data);
[[nodiscard]] std::string sha256_hex(std::string_view data);

}  // namespace osp
