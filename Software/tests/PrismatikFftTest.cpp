/*
 * PrismatikFftTest.cpp
 *
 *	Project: Prismatik
 *
 *	Prismatik is a free, open-source software: you can redistribute it and/or modify
 *	it under the terms of the GNU General Public License as published by
 *	the Free Software Foundation, either version 2 of the License, or
 *	(at your option) any later version.
 *
 *	Prismatik and Lightpack files is distributed in the hope that it will be useful,
 *	but WITHOUT ANY WARRANTY; without even the implied warranty of
 *	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.	See the GNU
 *	General Public License for more details.
 *
 *	You should have received a copy of the GNU General Public License
 *	along with this program.	If not, see <http://www.gnu.org/licenses/>.
 *
 */

#include "PrismatikFftTest.hpp"

#include <QtTest>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

#include "../math/include/PrismatikFft.hpp"

using PrismatikMath::AudioRingBuffer;
using PrismatikMath::RealFftAnalyzer;

namespace
{
	constexpr double kPi = 3.14159265358979323846;

	std::vector<float> makeSineWave(size_t count, double bin, float amplitude = 1.0f, size_t fftBufferSamples = 2048, size_t startSample = 0)
	{
		std::vector<float> samples(count);
		for (size_t i = 0; i < count; ++i) {
			const double phase = 2.0 * kPi * bin * static_cast<double>(startSample + i) / static_cast<double>(fftBufferSamples);
			samples[i] = amplitude * static_cast<float>(std::sin(phase));
		}
		return samples;
	}

	void verifyIntegerBinSineSpectrum(const std::vector<float>& fft, size_t targetBin, float expectedAmplitude = 1.0f)
	{
		const size_t fftSize = fft.size();
		QVERIFY(targetBin >= 2);
		QVERIFY(targetBin + 3 < fftSize);

		const float tol = 0.01f * expectedAmplitude;

		QVERIFY2(std::abs(fft[targetBin] - expectedAmplitude) < tol,
			qPrintable(QStringLiteral("Expected fft[%1] ~ %2, got %3").arg(targetBin).arg(expectedAmplitude).arg(fft[targetBin])));

		QVERIFY2(std::abs(fft[targetBin - 1] - 0.5f * expectedAmplitude) < tol,
			qPrintable(QStringLiteral("Expected fft[%1] ~ %2, got %3").arg(targetBin - 1).arg(0.5f * expectedAmplitude).arg(fft[targetBin - 1])));
		QVERIFY2(std::abs(fft[targetBin + 1] - 0.5f * expectedAmplitude) < tol,
			qPrintable(QStringLiteral("Expected fft[%1] ~ %2, got %3").arg(targetBin + 1).arg(0.5f * expectedAmplitude).arg(fft[targetBin + 1])));

		QVERIFY2(fft[targetBin - 2] < 0.005f * expectedAmplitude,
			qPrintable(QStringLiteral("Expected fft[%1] < %2, got %3").arg(targetBin - 2).arg(0.005f * expectedAmplitude).arg(fft[targetBin - 2])));
		QVERIFY2(fft[targetBin + 2] < 0.005f * expectedAmplitude,
			qPrintable(QStringLiteral("Expected fft[%1] < %2, got %3").arg(targetBin + 2).arg(0.005f * expectedAmplitude).arg(fft[targetBin + 2])));

		QVERIFY2(fft[targetBin + 3] < 0.03f * expectedAmplitude,
			qPrintable(QStringLiteral("Expected fft[%1] < %2, got %3").arg(targetBin + 3).arg(0.03f * expectedAmplitude).arg(fft[targetBin + 3])));
		if (targetBin >= 3) {
			QVERIFY2(fft[targetBin - 3] < 0.03f * expectedAmplitude,
				qPrintable(QStringLiteral("Expected fft[%1] < %2, got %3").arg(targetBin - 3).arg(0.03f * expectedAmplitude).arg(fft[targetBin - 3])));
		}

		for (size_t i = 0; i < fftSize; ++i) {
			const size_t dist = (i > targetBin) ? (i - targetBin) : (targetBin - i);
			if (dist >= 10) {
				QVERIFY2(fft[i] < 0.002f * expectedAmplitude,
					qPrintable(QStringLiteral("Expected far bin fft[%1] < %2, got %3").arg(i).arg(0.002f * expectedAmplitude).arg(fft[i])));
			}
		}
	}
}

void PrismatikFftTest::testHannWindowSizingSymmetryAndSum()
{
	RealFftAnalyzer analyzer(2048);
	QCOMPARE(analyzer.sampleCount(), size_t(2048));
	QCOMPARE(analyzer.spectrumSize(), size_t(1024));

	const std::vector<float>& w = analyzer.window();
	QCOMPARE(w.size(), size_t(2048));

	double sum = 0.0;
	for (size_t i = 0; i < w.size(); ++i) {
		QVERIFY(w[i] >= 0.0f);
		QVERIFY2(std::abs(w[i] - w[w.size() - 1 - i]) < 1e-6f,
			qPrintable(QStringLiteral("Hann window not symmetric at index %1").arg(i)));
		sum += w[i];
	}

	QVERIFY2(std::abs(sum - 1.0) < 1e-5,
		qPrintable(QStringLiteral("Expected normalized Hann sum ~ 1.0, got %1").arg(sum)));
	QVERIFY(w.front() < 1e-6f);
	QVERIFY(w.back() < 1e-6f);

	const float expectedPeakWeight = 2.0f / static_cast<float>(w.size() - 1);
	QVERIFY2(std::abs(w[w.size() / 2] - expectedPeakWeight) < 1e-5f,
		qPrintable(QStringLiteral("Expected midpoint weight ~ %1, got %2").arg(expectedPeakWeight).arg(w[w.size() / 2])));
}

void PrismatikFftTest::testIntegerBinSineSpectra()
{
	RealFftAnalyzer analyzer(2048);
	std::vector<float> spectrum(analyzer.spectrumSize(), 0.0f);

	for (size_t bin : { size_t(2), size_t(46), size_t(700) }) {
		const std::vector<float> input = makeSineWave(analyzer.sampleCount(), static_cast<double>(bin), 1.0f, analyzer.sampleCount());
		analyzer.computeSpectrum(input.data(), spectrum.data());
		verifyIntegerBinSineSpectrum(spectrum, bin);
	}
}

void PrismatikFftTest::testFractionalBinHannSidelobeSuppression()
{
	RealFftAnalyzer analyzer(2048);
	std::vector<float> spectrum(analyzer.spectrumSize(), 0.0f);

	const std::vector<float> input = makeSineWave(analyzer.sampleCount(), 46.5, 1.0f, analyzer.sampleCount());
	analyzer.computeSpectrum(input.data(), spectrum.data());

	QVERIFY2(spectrum[46] > 0.80f && spectrum[46] < 0.90f,
		qPrintable(QStringLiteral("Expected fft[46] in (0.80, 0.90), got %1").arg(spectrum[46])));
	QVERIFY2(spectrum[47] > 0.80f && spectrum[47] < 0.90f,
		qPrintable(QStringLiteral("Expected fft[47] in (0.80, 0.90), got %1").arg(spectrum[47])));

	for (size_t i = 0; i < spectrum.size(); ++i) {
		if (i <= 42 || i >= 51) {
			QVERIFY2(spectrum[i] < 0.02f,
				qPrintable(QStringLiteral("Expected Hann sidelobe fft[%1] < 0.02, got %2").arg(i).arg(spectrum[i])));
		}
		if (i <= 38 || i >= 55) {
			QVERIFY2(spectrum[i] < 0.002f,
				qPrintable(QStringLiteral("Expected far Hann sidelobe fft[%1] < 0.002, got %2").arg(i).arg(spectrum[i])));
		}
	}
}

void PrismatikFftTest::testDcScalingAndAmplitudeProportionality()
{
	RealFftAnalyzer analyzer(2048);
	std::vector<float> spectrum(analyzer.spectrumSize(), 0.0f);

	const std::vector<float> dcInput(analyzer.sampleCount(), 0.5f);
	analyzer.computeSpectrum(dcInput.data(), spectrum.data());
	QVERIFY2(std::abs(spectrum[0] - 0.5f) < 0.005f,
		qPrintable(QStringLiteral("Expected DC bin fft[0] ~ 0.5, got %1").arg(spectrum[0])));
	for (size_t i = 2; i < spectrum.size(); ++i) {
		QVERIFY2(spectrum[i] < 0.005f,
			qPrintable(QStringLiteral("Expected non-DC bin fft[%1] < 0.005, got %2").arg(i).arg(spectrum[i])));
	}

	const std::vector<float> scaledSine = makeSineWave(analyzer.sampleCount(), 46.0, 0.289f, analyzer.sampleCount());
	analyzer.computeSpectrum(scaledSine.data(), spectrum.data());
	QVERIFY2(std::abs(spectrum[46] - 0.289f) < 0.005f,
		qPrintable(QStringLiteral("Expected fft[46] ~ 0.289, got %1").arg(spectrum[46])));
}

void PrismatikFftTest::test4096SampleModeAndRepeatability()
{
	RealFftAnalyzer analyzer(4096);
	QCOMPARE(analyzer.sampleCount(), size_t(4096));
	QCOMPARE(analyzer.spectrumSize(), size_t(2048));

	const std::vector<float> input = makeSineWave(analyzer.sampleCount(), 120.0, 0.75f, analyzer.sampleCount());
	std::vector<float> firstRun(analyzer.spectrumSize(), 0.0f);
	std::vector<float> secondRun(analyzer.spectrumSize(), 0.0f);

	analyzer.computeSpectrum(input.data(), firstRun.data());
	analyzer.computeSpectrum(input.data(), secondRun.data());

	QCOMPARE(firstRun, secondRun);
	verifyIntegerBinSineSpectrum(firstRun, 120, 0.75f);
}

void PrismatikFftTest::testRingBufferWrapAroundLinearization()
{
	constexpr size_t kN = 2048;
	AudioRingBuffer ring(kN);
	RealFftAnalyzer analyzer(kN);

	const std::vector<float> continuous = makeSineWave(2500, 46.0, 1.0f, kN, 0);
	ring.pushInterleavedFloat32(continuous.data(), 1500, 1);
	ring.pushInterleavedFloat32(continuous.data() + 1500, 1000, 1);

	std::vector<float> linear(kN, 0.0f);
	ring.copyLinearized(linear.data());

	for (size_t i = 0; i < kN; ++i) {
		QCOMPARE(linear[i], continuous[452 + i]);
	}

	std::vector<float> spectrum(analyzer.spectrumSize(), 0.0f);
	analyzer.computeSpectrum(linear.data(), spectrum.data());
	verifyIntegerBinSineSpectrum(spectrum, 46);
}

void PrismatikFftTest::testRingBufferSilenceAndReset()
{
	constexpr size_t kN = 2048;
	AudioRingBuffer ring(kN);
	const std::vector<float> ones(kN, 1.0f);
	ring.pushInterleavedFloat32(ones.data(), kN, 1);
	ring.pushSilence(512);

	std::vector<float> linear(kN, 0.0f);
	ring.copyLinearized(linear.data());
	for (size_t i = 0; i < kN - 512; ++i)
		QCOMPARE(linear[i], 1.0f);
	for (size_t i = kN - 512; i < kN; ++i)
		QCOMPARE(linear[i], 0.0f);

	ring.reset();
	ring.copyLinearized(linear.data());
	for (float v : linear)
		QCOMPARE(v, 0.0f);
}

void PrismatikFftTest::testRingBufferPcmDecodersAndDownmix()
{
	constexpr size_t kN = 2048;
	RealFftAnalyzer analyzer(kN);
	std::vector<float> linear(kN, 0.0f);
	std::vector<float> spectrum(analyzer.spectrumSize(), 0.0f);

	// 16-bit signed PCM stereo (channel 0 silent, channel 1 bin 46) -> 0.5x amplitude
	{
		AudioRingBuffer ring(kN);
		const std::vector<float> sine = makeSineWave(kN, 46.0, 1.0f, kN);
		std::vector<int16_t> pcm16(kN * 2, 0);
		for (size_t i = 0; i < kN; ++i) {
			const double scaled = std::clamp(static_cast<double>(sine[i]) * 32767.0, -32768.0, 32767.0);
			pcm16[i * 2 + 1] = static_cast<int16_t>(std::llround(scaled));
		}
		ring.pushInterleavedInt16(pcm16.data(), kN, 2);
		ring.copyLinearized(linear.data());
		analyzer.computeSpectrum(linear.data(), spectrum.data());
		verifyIntegerBinSineSpectrum(spectrum, 46, 0.5f);
	}

	// Packed 24-bit little-endian PCM (mono bin 100 + boundary value check)
	{
		AudioRingBuffer smallRing(3);
		const uint8_t boundaryBytes[9] = {
			0x00, 0x00, 0x80, // -8388608 -> -1.0f
			0xFF, 0xFF, 0xFF, // -1
			0xFF, 0xFF, 0x7F  // +8388607
		};
		smallRing.pushInterleavedInt24(boundaryBytes, 3, 1);
		std::vector<float> out(3, 0.0f);
		smallRing.copyLinearized(out.data());
		QCOMPARE(out[0], -1.0f);
		QVERIFY(std::abs(out[1] - (-1.0f / 8388608.0f)) < 1e-8f);
		QVERIFY(std::abs(out[2] - (8388607.0f / 8388608.0f)) < 1e-7f);

		AudioRingBuffer ring(kN);
		const std::vector<float> sine = makeSineWave(kN, 100.0, 1.0f, kN);
		std::vector<uint8_t> pcm24(kN * 3, 0);
		for (size_t i = 0; i < kN; ++i) {
			const long long val = std::clamp(std::llround(static_cast<double>(sine[i]) * 8388607.0), -8388608LL, 8388607LL);
			const uint32_t u = static_cast<uint32_t>(static_cast<int32_t>(val));
			pcm24[i * 3 + 0] = static_cast<uint8_t>(u & 0xFFu);
			pcm24[i * 3 + 1] = static_cast<uint8_t>((u >> 8) & 0xFFu);
			pcm24[i * 3 + 2] = static_cast<uint8_t>((u >> 16) & 0xFFu);
		}
		ring.pushInterleavedInt24(pcm24.data(), kN, 1);
		ring.copyLinearized(linear.data());
		analyzer.computeSpectrum(linear.data(), spectrum.data());
		verifyIntegerBinSineSpectrum(spectrum, 100, 1.0f);
	}

	// 32-bit signed PCM 4-channel downmix (only ch3 active at bin 200 -> 0.25x amplitude)
	{
		AudioRingBuffer ring(kN);
		const std::vector<float> sine = makeSineWave(kN, 200.0, 1.0f, kN);
		std::vector<int32_t> pcm32(kN * 4, 0);
		for (size_t i = 0; i < kN; ++i) {
			const double scaled = std::clamp(static_cast<double>(sine[i]) * 2147483647.0, -2147483648.0, 2147483647.0);
			pcm32[i * 4 + 3] = static_cast<int32_t>(std::llround(scaled));
		}
		ring.pushInterleavedInt32(pcm32.data(), kN, 4);
		ring.copyLinearized(linear.data());
		analyzer.computeSpectrum(linear.data(), spectrum.data());
		verifyIntegerBinSineSpectrum(spectrum, 200, 0.25f);
	}
}

void PrismatikFftTest::testRingBufferOversizedPush()
{
	AudioRingBuffer ring(8);
	const std::vector<float> samples = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13 };
	ring.pushInterleavedFloat32(samples.data(), samples.size(), 1);

	std::vector<float> out(8, 0.0f);
	ring.copyLinearized(out.data());
	const std::vector<float> expected = { 6, 7, 8, 9, 10, 11, 12, 13 };
	QCOMPARE(out, expected);
}

void PrismatikFftTest::testNonFiniteSamplesSanitized()
{
	constexpr size_t kN = 2048;
	const float kNan = std::numeric_limits<float>::quiet_NaN();
	const float kInf = std::numeric_limits<float>::infinity();

	// 1. AudioRingBuffer sanitizes NaN / +Inf / -Inf in pushSample and pushInterleavedFloat32
	{
		AudioRingBuffer ring(8);
		ring.pushSample(kNan);
		ring.pushSample(kInf);
		ring.pushSample(-kInf);
		ring.pushSample(0.5f);
		const std::vector<float> interleaved = { kNan, 1.0f, kInf, -0.5f, -kInf, 0.25f, 0.5f, 0.5f };
		ring.pushInterleavedFloat32(interleaved.data(), 4, 2);

		std::vector<float> out(8, -99.0f);
		ring.copyLinearized(out.data());
		for (float v : out)
			QVERIFY(std::isfinite(v));
		QCOMPARE(out[0], 0.0f);
		QCOMPARE(out[1], 0.0f);
		QCOMPARE(out[2], 0.0f);
		QCOMPARE(out[3], 0.5f);
		QCOMPARE(out[4], 0.5f);
		QCOMPARE(out[5], -0.25f);
		QCOMPARE(out[6], 0.125f);
		QCOMPARE(out[7], 0.5f);
	}

	// 2. RealFftAnalyzer::computeSpectrum sanitizes direct non-finite time-domain inputs
	{
		RealFftAnalyzer analyzer(kN);
		std::vector<float> input = makeSineWave(kN, 46.0, 1.0f, kN);
		input[0] = kNan;
		input[17] = kInf;
		input[1024] = -kInf;

		std::vector<float> spectrum(analyzer.spectrumSize(), -1.0f);
		analyzer.computeSpectrum(input.data(), spectrum.data());
		for (size_t i = 0; i < spectrum.size(); ++i) {
			QVERIFY2(std::isfinite(spectrum[i]) && spectrum[i] >= 0.0f,
				qPrintable(QStringLiteral("Non-finite or negative bin[%1]=%2").arg(i).arg(spectrum[i])));
		}
		QVERIFY(spectrum[46] > 0.9f);
	}
}
