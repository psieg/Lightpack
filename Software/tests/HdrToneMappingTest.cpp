/*
 * HdrToneMappingTest.cpp
 *
 *	Project: Prismatik
 *
 *	Prismatik is a free, open-source software: you can redistribute it and/or
 *	modify it under the terms of the GNU General Public License as published
 *	by the Free Software Foundation, either version 2 of the License, or
 *	(at your option) any later version.
 *
 *	Prismatik and Lightpack files is distributed in the hope that it will be
 *	useful, but WITHOUT ANY WARRANTY; without even the implied warranty of
 *	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.	See the GNU
 *	General Public License for more details.
 *
 *	You should have received a copy of the GNU General Public License
 *	along with this program.	If not, see <http://www.gnu.org/licenses/>.
 *
 */

#include "HdrToneMappingTest.hpp"
#include "../grab/include/HdrToneMapping.hpp"
#include "../grab/include/calculations.hpp"

#include <QtTest>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <vector>

namespace
{

double srgb8ToLinear(int c)
{
	const double s = static_cast<double>(c) / 255.0;
	return (s <= 0.04045) ? (s / 12.92) : std::pow((s + 0.055) / 1.055, 2.4);
}

// IEEE-754 float -> binary16 encoder for test vectors (normal, subnormal, zero, Inf, NaN)
std::uint16_t floatToHalfBits(float value)
{
	if (std::isnan(value))
		return 0x7E00u;
	if (value == 0.0f)
		return std::signbit(value) ? 0x8000u : 0x0000u;
	if (!std::isfinite(value))
		return std::signbit(value) ? 0xFC00u : 0x7C00u;

	const std::uint16_t sign = std::signbit(value) ? 0x8000u : 0x0000u;
	const float absVal = std::fabs(value);
	if (absVal > 65504.0f)
		return static_cast<std::uint16_t>(sign | 0x7BFFu);

	int exp = 0;
	const float mantNorm = std::frexp(absVal, &exp); // absVal = mantNorm * 2^exp, mantNorm in [0.5, 1)
	const int unbiasedExp = exp - 1;

	if (unbiasedExp < -14) {
		const int subMant = static_cast<int>(std::lround(std::ldexp(absVal, 24)));
		const int clampedMant = std::clamp(subMant, 0, 0x03FF);
		return static_cast<std::uint16_t>(sign | clampedMant);
	}

	const int biasedExp = unbiasedExp + 15;
	int mant = static_cast<int>(std::lround((mantNorm * 2.0 - 1.0) * 1024.0));
	int finalExp = biasedExp;
	if (mant >= 1024) {
		mant = 0;
		++finalExp;
	}
	if (finalExp >= 31)
		return static_cast<std::uint16_t>(sign | 0x7C00u);

	return static_cast<std::uint16_t>(sign | (finalExp << 10) | mant);
}

void writeFp16Pixel(unsigned char *dst, float r, float g, float b, float a = 1.0f)
{
	const std::uint16_t vals[4] = {
		floatToHalfBits(r),
		floatToHalfBits(g),
		floatToHalfBits(b),
		floatToHalfBits(a)
	};
	std::memcpy(dst, vals, sizeof(vals));
}

void writeRawHalfPixel(unsigned char *dst, std::uint16_t r, std::uint16_t g, std::uint16_t b, std::uint16_t a)
{
	const std::uint16_t vals[4] = { r, g, b, a };
	std::memcpy(dst, vals, sizeof(vals));
}

} // namespace

void HdrToneMappingTest::testHalfToNonNegativeLinear()
{
	using Grab::HdrToneMapping::halfToNonNegativeLinear;
	using Grab::HdrToneMapping::kMaxHalfFloatFinite;

	QCOMPARE(halfToNonNegativeLinear(0x0000u), 0.0f); // +0.0
	QCOMPARE(halfToNonNegativeLinear(0x8000u), 0.0f); // -0.0 -> 0
	QVERIFY(std::fabs(halfToNonNegativeLinear(0x0001u) - std::ldexp(1.0f, -24)) < 1e-12f); // smallest subnormal
	QCOMPARE(halfToNonNegativeLinear(0x3800u), 0.5f);
	QCOMPARE(halfToNonNegativeLinear(0x3C00u), 1.0f);
	QCOMPARE(halfToNonNegativeLinear(0x4200u), 3.0f);
	QCOMPARE(halfToNonNegativeLinear(0x7BFFu), kMaxHalfFloatFinite);
	QCOMPARE(halfToNonNegativeLinear(0x7C00u), kMaxHalfFloatFinite); // +Inf clamped finite
	QCOMPARE(halfToNonNegativeLinear(0xFC00u), 0.0f); // -Inf -> 0
	QCOMPARE(halfToNonNegativeLinear(0xBC00u), 0.0f); // -1.0 -> 0
	QCOMPARE(halfToNonNegativeLinear(0x7E00u), 0.0f); // +qNaN -> 0
	QCOMPARE(halfToNonNegativeLinear(0xFE00u), 0.0f); // -qNaN -> 0
}

void HdrToneMappingTest::testAll65536HalfValuesAreFiniteAndNonNegative()
{
	using Grab::HdrToneMapping::halfToNonNegativeLinear;
	using Grab::HdrToneMapping::kMaxHalfFloatFinite;

	for (std::uint32_t i = 0; i <= 0xFFFFu; ++i) {
		const float v = halfToNonNegativeLinear(static_cast<std::uint16_t>(i));
		QVERIFY(std::isfinite(v));
		QVERIFY(v >= 0.0f);
		QVERIFY(v <= kMaxHalfFloatFinite);
	}
}

void HdrToneMappingTest::testLinearToSrgb8EdgeCases()
{
	using Grab::HdrToneMapping::linearToSrgb8;

	QCOMPARE(linearToSrgb8(0.0f), static_cast<std::uint8_t>(0));
	QCOMPARE(linearToSrgb8(-0.0f), static_cast<std::uint8_t>(0));
	QCOMPARE(linearToSrgb8(-1.0f), static_cast<std::uint8_t>(0));
	QCOMPARE(linearToSrgb8(std::numeric_limits<float>::quiet_NaN()), static_cast<std::uint8_t>(0));
	QCOMPARE(linearToSrgb8(-std::numeric_limits<float>::infinity()), static_cast<std::uint8_t>(0));
	QCOMPARE(linearToSrgb8(1.0f), static_cast<std::uint8_t>(255));
	QCOMPARE(linearToSrgb8(2.5f), static_cast<std::uint8_t>(255));
	QCOMPARE(linearToSrgb8(std::numeric_limits<float>::infinity()), static_cast<std::uint8_t>(255));

	// IEC 61966-2-1 piecewise threshold 0.0031308 -> 12.92 * 0.0031308 * 255 ≈ 10.31 -> 10
	const std::uint8_t knee = linearToSrgb8(0.0031308f);
	QVERIFY(knee >= 10 && knee <= 11);
}

void HdrToneMappingTest::testSdrWhiteLevelToScale()
{
	using Grab::HdrToneMapping::kDefaultSdrWhiteScale;
	using Grab::HdrToneMapping::kMaxSdrWhiteScale;
	using Grab::HdrToneMapping::kMinSdrWhiteScale;
	using Grab::HdrToneMapping::sdrWhiteLevelToScale;

	QCOMPARE(sdrWhiteLevelToScale(0), kDefaultSdrWhiteScale);
	QCOMPARE(sdrWhiteLevelToScale(1000), 1.0f);
	QCOMPARE(sdrWhiteLevelToScale(3000), 3.0f);
	QCOMPARE(sdrWhiteLevelToScale(6000), 6.0f);
	QCOMPARE(sdrWhiteLevelToScale(50), kMinSdrWhiteScale);
	QCOMPARE(sdrWhiteLevelToScale(100000), kMaxSdrWhiteScale);
}

void HdrToneMappingTest::testSdrRoundTripWithoutClipping()
{
	// Verify SDR grey 127 (issue #343 exact repro) and colored patches round-trip
	// without clipping to white across typical Windows SDR content brightness scales.
	const float whiteScales[] = { 1.0f, 2.5f, 3.0f, 6.0f };
	const int samples[][3] = {
		{   0,   0,   0 },
		{  64,  64,  64 },
		{ 127, 127, 127 },
		{ 200, 100,  50 },
		{ 255, 255, 255 }
	};

	for (float whiteScale : whiteScales) {
		for (const auto &rgb : samples) {
			const float linR = static_cast<float>(srgb8ToLinear(rgb[0]) * whiteScale);
			const float linG = static_cast<float>(srgb8ToLinear(rgb[1]) * whiteScale);
			const float linB = static_cast<float>(srgb8ToLinear(rgb[2]) * whiteScale);

			std::uint8_t outR = 0, outG = 0, outB = 0;
			Grab::HdrToneMapping::toneMapLinearScRgbToSrgb8(linR, linG, linB, whiteScale, outR, outG, outB);

			QVERIFY2(std::abs(static_cast<int>(outR) - rgb[0]) <= 1,
				qPrintable(QString("R mismatch at whiteScale=%1: expected %2 got %3").arg(whiteScale).arg(rgb[0]).arg(outR)));
			QVERIFY2(std::abs(static_cast<int>(outG) - rgb[1]) <= 1,
				qPrintable(QString("G mismatch at whiteScale=%1: expected %2 got %3").arg(whiteScale).arg(rgb[1]).arg(outG)));
			QVERIFY2(std::abs(static_cast<int>(outB) - rgb[2]) <= 1,
				qPrintable(QString("B mismatch at whiteScale=%1: expected %2 got %3").arg(whiteScale).arg(rgb[2]).arg(outB)));
		}
	}
}

void HdrToneMappingTest::testHdrHighlightPreservesHue()
{
	// 400-nit orange (5.0, 1.07, 0.0 in 80-nit units; peak > 3.0 SDR white scale)
	// Per-channel hard clipping would produce yellow (255, 255, 0) instead of orange.
	std::uint8_t outR = 0, outG = 0, outB = 0;
	Grab::HdrToneMapping::toneMapLinearScRgbToSrgb8(5.0f, 1.07f, 0.0f, 3.0f, outR, outG, outB);
	QCOMPARE(outR, static_cast<std::uint8_t>(255));
	QVERIFY2(outG >= 125 && outG <= 132, qPrintable(QString("Expected orange green channel ~128, got %1").arg(outG)));
	QCOMPARE(outB, static_cast<std::uint8_t>(0));

	// Bright cyan (0.0, 4.0, 4.0) at 1.0x SDR white -> (0, 255, 255)
	Grab::HdrToneMapping::toneMapLinearScRgbToSrgb8(0.0f, 4.0f, 4.0f, 1.0f, outR, outG, outB);
	QCOMPARE(outR, static_cast<std::uint8_t>(0));
	QCOMPARE(outG, static_cast<std::uint8_t>(255));
	QCOMPARE(outB, static_cast<std::uint8_t>(255));

	// +Inf and NaN channels remain safe without NaN propagation
	Grab::HdrToneMapping::toneMapLinearScRgbToSrgb8(
		std::numeric_limits<float>::infinity(),
		std::numeric_limits<float>::quiet_NaN(),
		0.0f,
		3.0f,
		outR, outG, outB);
	QCOMPARE(outR, static_cast<std::uint8_t>(255));
	QCOMPARE(outG, static_cast<std::uint8_t>(0));
	QCOMPARE(outB, static_cast<std::uint8_t>(0));
}

void HdrToneMappingTest::testLargeFiniteAndWhiteScaleEdgeCases()
{
	std::uint8_t outR = 0, outG = 0, outB = 0;

	// Large finite floats near FLT_MAX at minimum SDR white scale (0.25) must not overflow to Inf*0 = NaN -> black
	const float huge = std::numeric_limits<float>::max();
	Grab::HdrToneMapping::toneMapLinearScRgbToSrgb8(huge, huge * 0.25f, 0.0f, 0.25f, outR, outG, outB);
	QCOMPARE(outR, static_cast<std::uint8_t>(255));
	QVERIFY(outG >= 134 && outG <= 140); // linear 0.25 -> ~137 in sRGB
	QCOMPARE(outB, static_cast<std::uint8_t>(0));

	// Direct division by rawPeak preserves ratio at FLT_MAX even under FTZ/DAZ
	Grab::HdrToneMapping::toneMapLinearScRgbToSrgb8(huge, huge * 0.5f, 0.0f, 3.0f, outR, outG, outB);
	QCOMPARE(outR, static_cast<std::uint8_t>(255));
	QVERIFY(outG >= 186 && outG <= 190); // linear 0.5 -> ~188 in sRGB
	QCOMPARE(outB, static_cast<std::uint8_t>(0));

	Grab::HdrToneMapping::toneMapLinearScRgbToSrgb8(huge, huge, 0.0f, 3.0f, outR, outG, outB);
	QCOMPARE(outR, static_cast<std::uint8_t>(255));
	QCOMPARE(outG, static_cast<std::uint8_t>(255));
	QCOMPARE(outB, static_cast<std::uint8_t>(0));

	// Windows 11 ACM linear-sRGB identity (sdrWhiteScale = 1.0 maps 1.0 white to 255)
	Grab::HdrToneMapping::toneMapLinearScRgbToSrgb8(1.0f, 1.0f, 1.0f, Grab::HdrToneMapping::kDefaultSdrWhiteScale, outR, outG, outB);
	QCOMPARE(outR, static_cast<std::uint8_t>(255));
	QCOMPARE(outG, static_cast<std::uint8_t>(255));
	QCOMPARE(outB, static_cast<std::uint8_t>(255));

	// Invalid or out-of-range SDR white scales map to distinct clamp targets without div-by-zero.
	// Using 0.25f linear red distinguishes kMin (0.25 -> 255), kDefault (1.0 -> ~137), and kMax (16.0 -> ~34).
	for (float lowScale : { 0.0f, -2.0f }) {
		Grab::HdrToneMapping::toneMapLinearScRgbToSrgb8(0.25f, 0.0f, 0.0f, lowScale, outR, outG, outB);
		QCOMPARE(outR, static_cast<std::uint8_t>(255));
		QCOMPARE(outG, static_cast<std::uint8_t>(0));
		QCOMPARE(outB, static_cast<std::uint8_t>(0));
	}
	for (float nonFiniteScale : {
		std::numeric_limits<float>::quiet_NaN(),
		std::numeric_limits<float>::infinity(),
		-std::numeric_limits<float>::infinity()
	}) {
		Grab::HdrToneMapping::toneMapLinearScRgbToSrgb8(0.25f, 0.0f, 0.0f, nonFiniteScale, outR, outG, outB);
		QVERIFY2(outR >= 134 && outR <= 140, qPrintable(QString("Expected default white scale ~137, got %1").arg(outR)));
		QCOMPARE(outG, static_cast<std::uint8_t>(0));
		QCOMPARE(outB, static_cast<std::uint8_t>(0));
	}
	Grab::HdrToneMapping::toneMapLinearScRgbToSrgb8(0.25f, 0.0f, 0.0f, 100.0f, outR, outG, outB);
	QVERIFY2(outR >= 32 && outR <= 36, qPrintable(QString("Expected max white scale ~34, got %1").arg(outR)));
	QCOMPARE(outG, static_cast<std::uint8_t>(0));
	QCOMPARE(outB, static_cast<std::uint8_t>(0));
}

void HdrToneMappingTest::testWideGamutNegativeChannelsClamped()
{
	std::uint8_t outR = 0, outG = 0, outB = 0;
	Grab::HdrToneMapping::toneMapLinearScRgbToSrgb8(1.2f, -0.05f, -0.02f, 1.0f, outR, outG, outB);
	QCOMPARE(outR, static_cast<std::uint8_t>(255));
	QCOMPARE(outG, static_cast<std::uint8_t>(0));
	QCOMPARE(outB, static_cast<std::uint8_t>(0));
}

void HdrToneMappingTest::testConvertRgba16fToArgbWithPaddingAndAvgColor()
{
	constexpr std::uint32_t kWidth = 4;
	constexpr std::uint32_t kHeight = 2;
	constexpr std::size_t kSrcPitch = 40; // padded (> 4 * 8 = 32 bytes)
	constexpr std::size_t kDstPitch = 20; // padded (> 4 * 4 = 16 bytes)

	std::vector<unsigned char> src(kHeight * kSrcPitch, 0xAA);
	std::vector<unsigned char> dst(kHeight * kDstPitch, 0);

	// 400-nit orange across all 4x2 pixels at sdrWhiteScale = 3.0 -> ~rgb(255, 128, 0)
	for (std::uint32_t y = 0; y < kHeight; ++y) {
		for (std::uint32_t x = 0; x < kWidth; ++x) {
			writeFp16Pixel(src.data() + y * kSrcPitch + x * 8, 5.0f, 1.07f, 0.0f);
		}
	}

	QVERIFY(Grab::HdrToneMapping::convertRgba16fToArgb(
		src.data(), kSrcPitch, kWidth, kHeight, 3.0f, dst.data(), kDstPitch));

	// Feed converted BufferFormatArgb directly into Grab::Calculations::calculateAvgColor
	const QRgb avg = Grab::Calculations::calculateAvgColor(
		dst.data(), BufferFormatArgb, kDstPitch, QRect(0, 0, kWidth, kHeight));
	QCOMPARE(qRed(avg), 255);
	QVERIFY(qGreen(avg) >= 125 && qGreen(avg) <= 132);
	QCOMPARE(qBlue(avg), 0);
}

void HdrToneMappingTest::testConvertRgba16fToArgbSdrAndSpecialFp16Values()
{
	// Verify SDR grey 127 through actual FP16 binary16 pixels & non-1.0 alpha preservation
	std::vector<unsigned char> src(16, 0);
	std::vector<unsigned char> dst(8, 0);

	const float grey127Lin = static_cast<float>(srgb8ToLinear(127) * 3.0);
	writeFp16Pixel(src.data() + 0, grey127Lin, grey127Lin, grey127Lin, 0.0f);
	// +Inf R, qNaN G, negative B, non-1.0 alpha
	writeRawHalfPixel(src.data() + 8, 0x7C00u, 0x7E00u, 0xBC00u, 0x3800u);

	QVERIFY(Grab::HdrToneMapping::convertRgba16fToArgb(src.data(), 16, 2, 1, 3.0f, dst.data(), 8));

	// Pixel 0: grey 127 in BGRA, alpha forced opaque 0xFF
	QVERIFY(std::abs(static_cast<int>(dst[0]) - 127) <= 1);
	QVERIFY(std::abs(static_cast<int>(dst[1]) - 127) <= 1);
	QVERIFY(std::abs(static_cast<int>(dst[2]) - 127) <= 1);
	QCOMPARE(dst[3], static_cast<std::uint8_t>(0xFF));

	// Pixel 1: (+Inf, qNaN, -1.0) -> pure red (255, 0, 0) in BGRA
	QCOMPARE(dst[4], static_cast<std::uint8_t>(0));
	QCOMPARE(dst[5], static_cast<std::uint8_t>(0));
	QCOMPARE(dst[6], static_cast<std::uint8_t>(255));
	QCOMPARE(dst[7], static_cast<std::uint8_t>(0xFF));
}

void HdrToneMappingTest::testConvertRgba16fToArgbRejectsInvalidArgs()
{
	unsigned char src[64] = {};
	unsigned char dst[32] = {};

	QCOMPARE(Grab::HdrToneMapping::convertRgba16fToArgb(nullptr, 32, 4, 1, 1.0f, dst, 16), false);
	QCOMPARE(Grab::HdrToneMapping::convertRgba16fToArgb(src, 32, 4, 1, 1.0f, nullptr, 16), false);
	QCOMPARE(Grab::HdrToneMapping::convertRgba16fToArgb(src, 32, 0, 1, 1.0f, dst, 16), false);
	QCOMPARE(Grab::HdrToneMapping::convertRgba16fToArgb(src, 32, 4, 0, 1.0f, dst, 16), false);
	QCOMPARE(Grab::HdrToneMapping::convertRgba16fToArgb(src, 24, 4, 1, 1.0f, dst, 16), false); // srcPitch < 32
	QCOMPARE(Grab::HdrToneMapping::convertRgba16fToArgb(src, 32, 4, 1, 1.0f, dst, 12), false); // dstPitch < 16

	const std::size_t hugePitch = (std::numeric_limits<std::size_t>::max)() / 2u;
	QCOMPARE(Grab::HdrToneMapping::convertRgba16fToArgb(src, hugePitch, 4, 3, 1.0f, dst, 16), false);
	QCOMPARE(Grab::HdrToneMapping::convertRgba16fToArgb(src, 32, 4, 3, 1.0f, dst, hugePitch), false);
}
