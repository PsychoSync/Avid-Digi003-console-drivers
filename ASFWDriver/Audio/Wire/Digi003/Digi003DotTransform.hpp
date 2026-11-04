// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Copyright (C) 2012,2015 Robin Gareus <robin@gareus.org>
 * Copyright (C) 2012 Damien Zammit <damien@zamaudio.com>
 * Copyright (c) 2026 ASFireWire Project
 *
 * Adapted from x42/003amdtp digimagic.c at
 * aed4d8ab187d2a4ea63d9d3486852a6e1cea8ddc.
 * Changes: C++ byte-value interface, private state, bounded tail counter.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <https://www.gnu.org/licenses/>.
 */
#pragma once

#include <array>
#include <cstdint>

namespace ASFW::Audio::Digi003 {

// Private GPL testing path. Do not treat this file as Apache-2.0 code.
// One instance per playback stream, continuous across channels/frames/packets.
class DotTransform final {
public:
    void Reset() noexcept { carry_ = 0; index_ = 0; offset_ = 0; }

    [[nodiscard]] uint8_t Encode(uint8_t middleByte) noexcept {
        const uint8_t encoded = middleByte ^ carry_;
        if (middleByte != 0) {
            index_ = encoded;
            offset_ = 0;
        }
        if (offset_ < 15) {
            ++offset_;
            carry_ = Salt(index_, offset_);
        }
        return encoded;
    }

private:
    [[nodiscard]] static uint8_t Salt(uint8_t index, uint8_t offset) noexcept {
        static constexpr std::array<uint8_t, 16> length{
            0, 1, 3, 5, 7, 9, 11, 13, 14, 12, 10, 8, 6, 4, 2, 0};
        static constexpr std::array<uint8_t, 15> lowNibble{
            0x8, 0x7, 0x9, 0x6, 0xa, 0x5, 0xb, 0x4, 0xc, 0x3, 0xd, 0x2, 0xe, 0x1, 0xf};
        static constexpr std::array<uint8_t, 15> highRing{
            0x0, 0x6, 0xf, 0x8, 0x7, 0x5, 0x3, 0x4, 0xc, 0xd, 0xe, 0x1, 0x2, 0xb, 0xa};
        static constexpr std::array<uint8_t, 16> highOffset{
            0, 11, 12, 6, 7, 5, 1, 4, 3, 0x00, 14, 13, 8, 9, 10, 2};
        const uint8_t tailLength = length[index & 0xfU];
        if (offset > tailLength) return 0;
        const uint8_t high = index >> 4U;
        const uint8_t saltHigh = high == 9 ? 9 : highRing[(highOffset[high] + offset) % 15U];
        return static_cast<uint8_t>((saltHigh << 4U) | lowNibble[14U + offset - tailLength]);
    }

    uint8_t carry_{0};
    uint8_t index_{0};
    uint8_t offset_{0};
};

} // namespace ASFW::Audio::Digi003
