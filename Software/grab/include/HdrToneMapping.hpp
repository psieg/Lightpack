/*
 * HdrToneMapping.hpp
 *
 *	Project: Lightpack
 *
 *	Copyright (c) 2026 Lightpack team
 *
 *	Lightpack is free software: you can redistribute it and/or modify
 *	it under the terms of the GNU General Public License as published by
 *	the Free Software Foundation, either version 2 of the License, or
 *	(at your option) any later version.
 *
 *	Lightpack is distributed in the hope that it will be useful,
 *	but WITHOUT ANY WARRANTY; without even the implied warranty of
 *	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.	See the
 *	GNU General Public License for more details.
 *
 *	You should have received a copy of the GNU General Public License
 *	along with this program.	If not, see <http://www.gnu.org/licenses/>.
 *
 */

#pragma once

#include <cstddef>
#include <cstdint>

namespace Grab
{
namespace HdrToneMapping
{

inline constexpr float kDefaultSdrWhiteScale = 1.0f; // 80 nits
inline constexpr float kMinSdrWhiteScale = 0.25f;   // 20 nits
inline constexpr float kMaxSdrWhiteScale = 16.0f;   // 1280 nits
inline constexpr float kMaxHalfFloatFinite = 65504.0f;

float halfToNonNegativeLinear(std::uint16_t h);
std::uint8_t linearToSrgb8(float linear01);
float sdrWhiteLevelToScale(std::uint32_t windowsSdrWhiteLevel);

void toneMapLinearScRgbToSrgb8(
	float r,
	float g,
	float b,
	float sdrWhiteScale,
	std::uint8_t &outR,
	std::uint8_t &outG,
	std::uint8_t &outB);

bool convertRgba16fToArgb(
	const unsigned char *srcData,
	std::size_t srcBytesPerRow,
	std::uint32_t width,
	std::uint32_t height,
	float sdrWhiteScale,
	unsigned char *dstData,
	std::size_t dstBytesPerRow);

} // namespace HdrToneMapping
} // namespace Grab
