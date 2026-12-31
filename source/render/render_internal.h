#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace fx {

// Internal helpers shared between renderer translation units.
// Not public API: external code uses the Renderer class (render.h).

bool readWholeFile(const std::string& path, std::vector<uint8_t>& out);

inline uint32_t div255u(uint32_t v) { return (v + 1u + (v >> 8)) >> 8; }

} // namespace fx
