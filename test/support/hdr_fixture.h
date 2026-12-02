#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace Incubator::Test
{
    inline std::vector<uint8_t> hdrHeader(uint32_t width, uint32_t height)
    {
        const auto header = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y " + std::to_string(height) +
                            " +X " + std::to_string(width) + "\n";
        return {header.begin(), header.end()};
    }

    inline std::vector<uint8_t> makeHdrFixture(const std::array<uint8_t, 4>& north,
                                               const std::array<uint8_t, 4>& south)
    {
        constexpr uint32_t width = 6;
        constexpr uint32_t height = 4;
        auto bytes = hdrHeader(width, height);
        for (uint32_t y = 0; y < height; ++y)
        {
            const auto& pixel = y < height / 2 ? north : south;
            for (uint32_t x = 0; x < width; ++x)
                bytes.insert(bytes.end(), pixel.begin(), pixel.end());
        }
        return bytes;
    }
}  // namespace Incubator::Test
