/*
 * HdrToneMapping.cpp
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

#include "HdrToneMapping.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>

static_assert(std::numeric_limits<float>::is_iec559, "IEEE-754 float required for binary16 conversion");

namespace Grab
{
namespace HdrToneMapping
{

namespace
{

constexpr std::size_t kSrgbLutMaxIndex = 8192;

float decodeHalfNonNegative(std::uint16_t h)
{
	// Clamp all negative values (wide-gamut negative scRGB, -0, -Inf) to 0.
	if ((h & 0x8000u) != 0)
		return 0.0f;

	const std::uint32_t exp = (h >> 10) & 0x1Fu;
	const std::uint32_t mant = h & 0x03FFu;

	if (exp == 0x1Fu) {
		// NaN -> 0, +Inf -> largest finite IEEE-754 half float
		return mant != 0 ? 0.0f : kMaxHalfFloatFinite;
	}

	if (exp == 0) {
		if (mant == 0)
			return 0.0f;
		return std::ldexp(static_cast<float>(mant), -24);
	}

	const std::uint32_t fBits = ((exp + 112u) << 23) | (mant << 13);
	float result = 0.0f;
	std::memcpy(&result, &fBits, sizeof(result));
	return result;
}

const std::array<float, 65536> &halfLut()
{
	static const std::unique_ptr<std::array<float, 65536>> lut = []() {
		auto table = std::make_unique<std::array<float, 65536>>();
		for (std::uint32_t i = 0; i < 65536; ++i) {
			(*table)[i] = decodeHalfNonNegative(static_cast<std::uint16_t>(i));
		}
		return table;
	}();
	return *lut;
}

const std::array<std::uint8_t, kSrgbLutMaxIndex + 1> &srgbLut()
{
	static const std::array<std::uint8_t, kSrgbLutMaxIndex + 1> lut = []() {
		std::array<std::uint8_t, kSrgbLutMaxIndex + 1> table{};
		for (std::size_t i = 0; i <= kSrgbLutMaxIndex; ++i) {
			const double x = static_cast<double>(i) / static_cast<double>(kSrgbLutMaxIndex);
			const double srgb = (x <= 0.0031308)
				? (12.92 * x)
				: (1.055 * std::pow(x, 1.0 / 2.4) - 0.055);
			const double clamped = (std::max)(0.0, (std::min)(1.0, srgb));
			table[i] = static_cast<std::uint8_t>(std::lround(clamped * 255.0));
		}
		return table;
	}();
	return lut;
}

inline std::uint8_t linearToSrgb8WithLut(const std::array<std::uint8_t, kSrgbLutMaxIndex + 1> &lut, float linear01)
{
	if (!(linear01 > 0.0f))
		return 0;
	if (linear01 >= 1.0f)
		return 255;
	const std::size_t idx = static_cast<std::size_t>(linear01 * static_cast<float>(kSrgbLutMaxIndex) + 0.5f);
	return lut[idx <= kSrgbLutMaxIndex ? idx : kSrgbLutMaxIndex];
}

inline float sanitizeNonNegativeLinear(float v)
{
	if (std::isnan(v) || v <= 0.0f)
		return 0.0f;
	if (!std::isfinite(v))
		return kMaxHalfFloatFinite;
	return v;
}

inline float normalizeWhiteScale(float sdrWhiteScale)
{
	if (!std::isfinite(sdrWhiteScale))
		return kDefaultSdrWhiteScale;
	return (std::max)(kMinSdrWhiteScale, (std::min)(kMaxSdrWhiteScale, sdrWhiteScale));
}

inline void mapScaledLinearRgbToSrgb8(
	float lr,
	float lg,
	float lb,
	float safeWhite,
	float invWhite,
	const std::array<std::uint8_t, kSrgbLutMaxIndex + 1> &srgbTable,
	std::uint8_t &outR,
	std::uint8_t &outG,
	std::uint8_t &outB)
{
	// Hue-preserving peak normalization: keep SDR signals in [0, safeWhite] exact and
	// compress >safeWhite HDR highlights proportionally before white scaling so large finite
	// floats (up to FLT_MAX) never overflow to +Inf.
	const float rawPeak = (std::max)(lr, (std::max)(lg, lb));
	if (rawPeak > safeWhite) {
		lr /= rawPeak;
		lg /= rawPeak;
		lb /= rawPeak;
	} else {
		lr *= invWhite;
		lg *= invWhite;
		lb *= invWhite;
	}

	outR = linearToSrgb8WithLut(srgbTable, lr);
	outG = linearToSrgb8WithLut(srgbTable, lg);
	outB = linearToSrgb8WithLut(srgbTable, lb);
}

} // namespace

float halfToNonNegativeLinear(std::uint16_t h)
{
	return halfLut()[h];
}

std::uint8_t linearToSrgb8(float linear01)
{
	return linearToSrgb8WithLut(srgbLut(), linear01);
}

float sdrWhiteLevelToScale(std::uint32_t windowsSdrWhiteLevel)
{
	if (windowsSdrWhiteLevel == 0)
		return kDefaultSdrWhiteScale;
	return normalizeWhiteScale(static_cast<float>(windowsSdrWhiteLevel) / 1000.0f);
}

void toneMapLinearScRgbToSrgb8(
	float r,
	float g,
	float b,
	float sdrWhiteScale,
	std::uint8_t &outR,
	std::uint8_t &outG,
	std::uint8_t &outB)
{
	const float safeWhite = normalizeWhiteScale(sdrWhiteScale);
	const float invWhite = 1.0f / safeWhite;
	mapScaledLinearRgbToSrgb8(
		sanitizeNonNegativeLinear(r),
		sanitizeNonNegativeLinear(g),
		sanitizeNonNegativeLinear(b),
		safeWhite,
		invWhite,
		srgbLut(),
		outR,
		outG,
		outB);
}

bool convertRgba16fToArgb(
	const unsigned char *srcData,
	std::size_t srcBytesPerRow,
	std::uint32_t width,
	std::uint32_t height,
	float sdrWhiteScale,
	unsigned char *dstData,
	std::size_t dstBytesPerRow)
{
	if (!srcData || !dstData || width == 0 || height == 0)
		return false;

	if (static_cast<std::size_t>(width) > (static_cast<std::size_t>(-1) / 8u))
		return false;

	const std::size_t minSrcRowBytes = static_cast<std::size_t>(width) * 8u;
	const std::size_t minDstRowBytes = static_cast<std::size_t>(width) * 4u;
	if (srcBytesPerRow < minSrcRowBytes || dstBytesPerRow < minDstRowBytes)
		return false;

	const std::size_t maxSize = (std::numeric_limits<std::size_t>::max)();
	if (static_cast<std::size_t>(height) > maxSize / srcBytesPerRow
		|| static_cast<std::size_t>(height) > maxSize / dstBytesPerRow)
	{
		return false;
	}

	const auto &hLut = halfLut();
	const auto &sLut = srgbLut();
	const float safeWhite = normalizeWhiteScale(sdrWhiteScale);
	const float invWhite = 1.0f / safeWhite;

	for (std::uint32_t y = 0; y < height; ++y) {
		const unsigned char *srcPixel = srcData + static_cast<std::size_t>(y) * srcBytesPerRow;
		unsigned char *dstPixel = dstData + static_cast<std::size_t>(y) * dstBytesPerRow;

		for (std::uint32_t x = 0; x < width; ++x) {
			std::uint16_t hR = 0;
			std::uint16_t hG = 0;
			std::uint16_t hB = 0;
			std::memcpy(&hR, srcPixel + 0, sizeof(hR));
			std::memcpy(&hG, srcPixel + 2, sizeof(hG));
			std::memcpy(&hB, srcPixel + 4, sizeof(hB));

			std::uint8_t outR = 0;
			std::uint8_t outG = 0;
			std::uint8_t outB = 0;
			mapScaledLinearRgbToSrgb8(
				hLut[hR],
				hLut[hG],
				hLut[hB],
				safeWhite,
				invWhite,
				sLut,
				outR,
				outG,
				outB);

			// BufferFormatArgb stores bytes as [B, G, R, A] in memory.
			dstPixel[0] = outB;
			dstPixel[1] = outG;
			dstPixel[2] = outR;
			dstPixel[3] = 0xFFu;

			srcPixel += 8;
			dstPixel += 4;
		}
	}

	return true;
}

} // namespace HdrToneMapping
} // namespace Grab
