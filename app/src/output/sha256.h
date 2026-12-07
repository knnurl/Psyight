// SHA-256 (FIPS 180-4) and HMAC-SHA256 (RFC 2104), for the node firmware update's image check
// and password proof (output/node_update.h). Portable C++, no dependency; tested against the
// standard vectors.
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace psyight {

using Sha256Digest = std::array<std::uint8_t, 32>;

class Sha256 {
  public:
    Sha256();
    void update(std::span<const std::uint8_t> data);
    void update(std::string_view text);
    Sha256Digest finish(); // Once; the object is spent afterwards.

  private:
    void block(const std::uint8_t *p);
    std::array<std::uint32_t, 8> h_;
    std::array<std::uint8_t, 64> buffer_{};
    size_t used_ = 0;
    std::uint64_t length_ = 0; // Bytes.
};

Sha256Digest sha256(std::span<const std::uint8_t> data);
Sha256Digest hmac_sha256(std::string_view key, std::string_view message);
std::string hex_lower(std::span<const std::uint8_t> bytes);

} // namespace psyight
