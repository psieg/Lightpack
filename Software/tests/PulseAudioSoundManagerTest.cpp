/*
 * PulseAudioSoundManagerTest.cpp
 *
 *	Project: Prismatik
 *
 *	Prismatik is a free, open-source software: you can redistribute it and/or
 *	modify it under the terms of the GNU General Public License as published by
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

#include "PulseAudioSoundManagerTest.hpp"

#include <QtTest>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThread>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <memory>
#include <vector>

#include "../src/PulseAudioSoundManager.hpp"
#include "../src/Settings.hpp"
#include "../src/SoundVisualizer.hpp"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

using namespace SettingsScope;

namespace {

QList<QRgb> makeZeroColors(int count)
{
	QList<QRgb> colors;
	colors.reserve(count);
	for (int i = 0; i < count; ++i)
		colors.append(0);
	return colors;
}

std::vector<float> makeSineWave(size_t count, double bin, float amplitude = 1.0f, size_t fftBufferSamples = 2048, size_t startSample = 0)
{
	std::vector<float> samples(count);
	for (size_t i = 0; i < count; ++i) {
		const double phase = 2.0 * M_PI * bin * static_cast<double>(startSample + i) / static_cast<double>(fftBufferSamples);
		samples[i] = amplitude * static_cast<float>(std::sin(phase));
	}
	return samples;
}

void verifyIntegerBinSineSpectrum(const float *fft, size_t fftSize, size_t targetBin, float expectedAmplitude = 1.0f)
{
	QVERIFY(fft != nullptr);
	QVERIFY(targetBin >= 2);
	QVERIFY(targetBin + 3 < fftSize);

	const float tol = 0.01f * expectedAmplitude;

	// Peak at target bin should match expected sine amplitude
	QVERIFY2(std::abs(fft[targetBin] - expectedAmplitude) < tol,
		qPrintable(QStringLiteral("Expected fft[%1] ~ %2, got %3").arg(targetBin).arg(expectedAmplitude).arg(fft[targetBin])));

	// Hann window main-lobe spreads half-amplitude (~0.5 * expectedAmplitude) into adjacent +/-1 bins
	QVERIFY2(std::abs(fft[targetBin - 1] - 0.5f * expectedAmplitude) < tol,
		qPrintable(QStringLiteral("Expected fft[%1] ~ %2, got %3").arg(targetBin - 1).arg(0.5f * expectedAmplitude).arg(fft[targetBin - 1])));
	QVERIFY2(std::abs(fft[targetBin + 1] - 0.5f * expectedAmplitude) < tol,
		qPrintable(QStringLiteral("Expected fft[%1] ~ %2, got %3").arg(targetBin + 1).arg(0.5f * expectedAmplitude).arg(fft[targetBin + 1])));

	// Hann main-lobe zero crossings at +/-2 bins
	QVERIFY2(fft[targetBin - 2] < 0.005f * expectedAmplitude,
		qPrintable(QStringLiteral("Expected fft[%1] < %2, got %3").arg(targetBin - 2).arg(0.005f * expectedAmplitude).arg(fft[targetBin - 2])));
	QVERIFY2(fft[targetBin + 2] < 0.005f * expectedAmplitude,
		qPrintable(QStringLiteral("Expected fft[%1] < %2, got %3").arg(targetBin + 2).arg(0.005f * expectedAmplitude).arg(fft[targetBin + 2])));

	// First sidelobe at +/-3 bins is suppressed to <= -31.5 dB (~0.027)
	QVERIFY2(fft[targetBin + 3] < 0.03f * expectedAmplitude,
		qPrintable(QStringLiteral("Expected fft[%1] < %2, got %3").arg(targetBin + 3).arg(0.03f * expectedAmplitude).arg(fft[targetBin + 3])));
	if (targetBin >= 3) {
		QVERIFY2(fft[targetBin - 3] < 0.03f * expectedAmplitude,
			qPrintable(QStringLiteral("Expected fft[%1] < %2, got %3").arg(targetBin - 3).arg(0.03f * expectedAmplitude).arg(fft[targetBin - 3])));
	}

	// Far bins must be strongly attenuated
	for (size_t i = 0; i < fftSize; ++i) {
		const size_t dist = (i > targetBin) ? (i - targetBin) : (targetBin - i);
		if (dist >= 10) {
			QVERIFY2(fft[i] < 0.002f * expectedAmplitude,
				qPrintable(QStringLiteral("Expected far bin fft[%1] < %2, got %3").arg(i).arg(0.002f * expectedAmplitude).arg(fft[i])));
		}
	}
}

QList<bool> enableLedsForTest(int count)
{
	QList<bool> prevEnabled;
	prevEnabled.reserve(count);
	for (int i = 0; i < count; ++i) {
		prevEnabled.append(Settings::isLedEnabled(i));
		Settings::setLedEnabled(i, true);
	}
	return prevEnabled;
}

void restoreLedStates(const QList<bool> &prevEnabled)
{
	for (int i = 0; i < prevEnabled.size(); ++i) {
		Settings::setLedEnabled(i, prevEnabled[i]);
	}
}

class FakeSoundManagerForPolicyTest : public SoundManagerBase
{
public:
	explicit FakeSoundManagerForPolicyTest(QObject *parent = nullptr)
		: SoundManagerBase(parent)
	{
		m_isInited = true;
	}

	void start(bool isEnabled) override
	{
		m_isRequested = isEnabled;
		startCalls.append({ isEnabled, m_device });
		if (!isEnabled) {
			m_isEnabled = false;
			return;
		}
		if (m_device == failingDeviceId) {
			m_isEnabled = false;
			return;
		}
		m_isEnabled = true;
	}

	bool init() override { m_isInited = true; return true; }

	void populateDeviceList(QList<SoundManagerDeviceInfo> &devices, int &recommended) override
	{
		devices.append(SoundManagerDeviceInfo(QStringLiteral("Mic 10"), 4, SoundManagerDeviceInfo::Input));
		devices.append(SoundManagerDeviceInfo(QStringLiteral("Speaker 10"), 2, SoundManagerDeviceInfo::Loopback));
		devices.append(SoundManagerDeviceInfo(defaultOutputDeviceName(), SoundManagerDeviceInfo::DefaultOutputId, SoundManagerDeviceInfo::Default));
		devices.append(SoundManagerDeviceInfo(defaultInputDeviceName(), SoundManagerDeviceInfo::DefaultInputId, SoundManagerDeviceInfo::Default));
		devices.append(SoundManagerDeviceInfo(QStringLiteral("Mic 2"), 3, SoundManagerDeviceInfo::Input));
		devices.append(SoundManagerDeviceInfo(QStringLiteral("Speaker 2"), 1, SoundManagerDeviceInfo::Loopback));
		recommended = SoundManagerDeviceInfo::DefaultOutputId;
	}

	int failingDeviceId{ SoundManagerDeviceInfo::DefaultInputId };
	QList<QPair<bool, int>> startCalls;
	using SoundManagerBase::m_isEnabled;
	using SoundManagerBase::m_isRequested;
};

} // namespace

void PulseAudioSoundManagerTest::initTestCase()
{
	qRegisterMetaType<QList<SoundManagerDeviceInfo>>();
	static QTemporaryDir s_configDir;
	QVERIFY(s_configDir.isValid());
	Settings::Initialize(s_configDir.path(), false);
}

void PulseAudioSoundManagerTest::testInitBuffersWeightsSizingAndSum()
{
	PulseAudioSoundManager manager;
	QVERIFY(manager.init_buffers());

	const size_t expectedSamples = manager.fftSize() * 2;
	QCOMPARE(manager.m_buffer_samples, expectedSamples);
	QCOMPARE(manager.m_pa_buf.size(), expectedSamples * manager.m_ss.channels);
	QCOMPARE(manager.m_input.size(), expectedSamples);
	QCOMPARE(manager.m_weights.size(), expectedSamples);
	QCOMPARE(manager.m_fftStaging.size(), manager.fftSize());
	QCOMPARE(manager.m_pa_samples_read, size_t(0));
	QCOMPARE(manager.m_ss.format, PA_SAMPLE_FLOAT32NE);

	double weightSum = 0.0;
	for (size_t i = 0; i < expectedSamples; ++i) {
		QVERIFY(manager.m_weights[i] >= 0.0f);
		QVERIFY2(std::abs(manager.m_weights[i] - manager.m_weights[expectedSamples - 1 - i]) < 1e-6f,
			qPrintable(QStringLiteral("Hann window not symmetric at index %1").arg(i)));
		weightSum += manager.m_weights[i];
	}

	QVERIFY2(std::abs(weightSum - 1.0) < 1e-5,
		qPrintable(QStringLiteral("Expected normalized Hann sum ~ 1.0, got %1").arg(weightSum)));
	QVERIFY(manager.m_weights.front() < 1e-6f);
	QVERIFY(manager.m_weights.back() < 1e-6f);

	const float expectedPeakWeight = 2.0f / static_cast<float>(expectedSamples - 1);
	QVERIFY2(std::abs(manager.m_weights[expectedSamples / 2] - expectedPeakWeight) < 1e-5f,
		qPrintable(QStringLiteral("Expected midpoint weight ~ %1, got %2")
			.arg(expectedPeakWeight).arg(manager.m_weights[expectedSamples / 2])));
}

void PulseAudioSoundManagerTest::testLowFrequencySineBin2()
{
	PulseAudioSoundManager manager;
	QVERIFY(manager.init_buffers());

	manager.m_pa_buf = makeSineWave(manager.m_buffer_samples, 2.0, 1.0f, manager.m_buffer_samples);
	manager.process_fft();
	manager.updateFft();

	verifyIntegerBinSineSpectrum(manager.fft(), manager.fftSize(), 2);
}

void PulseAudioSoundManagerTest::testMidFrequencySineBin46()
{
	PulseAudioSoundManager manager;
	QVERIFY(manager.init_buffers());

	manager.m_pa_buf = makeSineWave(manager.m_buffer_samples, 46.0, 1.0f, manager.m_buffer_samples);
	manager.process_fft();
	manager.updateFft();

	verifyIntegerBinSineSpectrum(manager.fft(), manager.fftSize(), 46);
}

void PulseAudioSoundManagerTest::testHighFrequencySineBin700()
{
	PulseAudioSoundManager manager;
	QVERIFY(manager.init_buffers());

	manager.m_pa_buf = makeSineWave(manager.m_buffer_samples, 700.0, 1.0f, manager.m_buffer_samples);
	manager.process_fft();
	manager.updateFft();

	verifyIntegerBinSineSpectrum(manager.fft(), manager.fftSize(), 700);
}

void PulseAudioSoundManagerTest::testFractionalBinHannSidelobeSuppression()
{
	PulseAudioSoundManager manager;
	QVERIFY(manager.init_buffers());

	// Half-bin frequency produces worst-case spectral leakage if no time-domain window is applied.
	manager.m_pa_buf = makeSineWave(manager.m_buffer_samples, 46.5, 1.0f, manager.m_buffer_samples);
	manager.process_fft();
	manager.updateFft();

	const float *fft = manager.fft();
	const size_t nFft = manager.fftSize();

	// Energy splits evenly between adjacent bins 46 and 47 (~0.849 for normalized Hann)
	QVERIFY2(fft[46] > 0.80f && fft[46] < 0.90f,
		qPrintable(QStringLiteral("Expected fft[46] in (0.80, 0.90), got %1").arg(fft[46])));
	QVERIFY2(fft[47] > 0.80f && fft[47] < 0.90f,
		qPrintable(QStringLiteral("Expected fft[47] in (0.80, 0.90), got %1").arg(fft[47])));

	// Sidelobes drop rapidly outside the 4-bin Hann main lobe (unwindowed rectangular DFT at bin 55 is ~0.037)
	for (size_t i = 0; i < nFft; ++i) {
		if (i <= 42 || i >= 51) {
			QVERIFY2(fft[i] < 0.02f,
				qPrintable(QStringLiteral("Expected Hann sidelobe fft[%1] < 0.02, got %2").arg(i).arg(fft[i])));
		}
		if (i <= 38 || i >= 55) {
			QVERIFY2(fft[i] < 0.002f,
				qPrintable(QStringLiteral("Expected far Hann sidelobe fft[%1] < 0.002, got %2").arg(i).arg(fft[i])));
		}
	}
}

void PulseAudioSoundManagerTest::testDcScalingAndAmplitudeProportionality()
{
	PulseAudioSoundManager manager;
	QVERIFY(manager.init_buffers());

	// DC bin (i == 0) must be scaled by 1.0, not 2.0
	std::fill(manager.m_pa_buf.begin(), manager.m_pa_buf.end(), 0.5f);
	manager.process_fft();
	manager.updateFft();
	QVERIFY2(std::abs(manager.fft()[0] - 0.5f) < 0.005f,
		qPrintable(QStringLiteral("Expected DC bin fft[0] ~ 0.5, got %1").arg(manager.fft()[0])));
	for (size_t i = 2; i < manager.fftSize(); ++i) {
		QVERIFY2(manager.fft()[i] < 0.005f,
			qPrintable(QStringLiteral("Expected non-DC bin fft[%1] < 0.005, got %2").arg(i).arg(manager.fft()[i])));
	}

	// Reference non-unit amplitude matching MacOSSoundManager/WASAPI reference note (~0.289)
	manager.m_pa_buf = makeSineWave(manager.m_buffer_samples, 46.0, 0.289f, manager.m_buffer_samples);
	manager.process_fft();
	manager.updateFft();
	QVERIFY2(std::abs(manager.fft()[46] - 0.289f) < 0.005f,
		qPrintable(QStringLiteral("Expected fft[46] ~ 0.289, got %1").arg(manager.fft()[46])));
}

void PulseAudioSoundManagerTest::testStreamBufferLeftoverSampleTracking()
{
	PulseAudioSoundManager manager;
	QVERIFY(manager.init_buffers());
	const size_t N = manager.m_buffer_samples;
	const size_t nFft = manager.fftSize();

	// Part 1: Uneven chunks crossing one buffer boundary and preserving leftover samples
	const std::vector<float> twoFramesBin46 = makeSineWave(N * 2, 46.0, 1.0f, N, 0);

	// Chunk 1: 1500 samples (< N)
	manager.consumeAudioData(twoFramesBin46.data(), 1500 * sizeof(float));
	manager.updateFft();
	QCOMPARE(manager.m_pa_samples_read, size_t(1500));
	QCOMPARE(manager.fft()[46], 0.0f);

	// Chunk 2: 1000 samples (completes first N=2048 frame, leaves 452 samples)
	manager.consumeAudioData(twoFramesBin46.data() + 1500, 1000 * sizeof(float));
	manager.updateFft();
	QCOMPARE(manager.m_pa_samples_read, size_t(452));
	verifyIntegerBinSineSpectrum(manager.fft(), nFft, 46);

	// Reset FFT output to prove the next completed frame recalculates cleanly
	manager.clearFftBuffers();

	// Chunk 3: remaining 1596 samples (452 + 1596 = 2048)
	manager.consumeAudioData(twoFramesBin46.data() + 2500, (N * 2 - 2500) * sizeof(float));
	manager.updateFft();
	QCOMPARE(manager.m_pa_samples_read, size_t(0));
	verifyIntegerBinSineSpectrum(manager.fft(), nFft, 46);

	// Part 2: Single oversized chunk (> 2 * N) processes multiple frames and retains tail
	const std::vector<float> frameA = makeSineWave(N, 2.0, 1.0f, N, 0);
	const std::vector<float> frameB = makeSineWave(N, 46.0, 1.0f, N, 0);
	const std::vector<float> frameC = makeSineWave(N, 100.0, 1.0f, N, 0);
	const size_t tailCount = 904;

	std::vector<float> bigChunk;
	bigChunk.reserve(N * 2 + tailCount);
	bigChunk.insert(bigChunk.end(), frameA.begin(), frameA.end());
	bigChunk.insert(bigChunk.end(), frameB.begin(), frameB.end());
	bigChunk.insert(bigChunk.end(), frameC.begin(), frameC.begin() + tailCount);

	manager.consumeAudioData(bigChunk.data(), bigChunk.size() * sizeof(float));
	manager.updateFft();
	QCOMPARE(manager.m_pa_samples_read, tailCount);
	verifyIntegerBinSineSpectrum(manager.fft(), nFft, 46);

	// Zero / sub-frame sizes should be harmless no-ops
	manager.consumeAudioData(bigChunk.data(), 0);
	manager.consumeAudioData(bigChunk.data(), sizeof(float) - 1);
	QCOMPARE(manager.m_pa_samples_read, tailCount);

	// Completing the third frame produces the bin-100 spectrum seamlessly
	manager.consumeAudioData(frameC.data() + tailCount, (N - tailCount) * sizeof(float));
	manager.updateFft();
	QCOMPARE(manager.m_pa_samples_read, size_t(0));
	verifyIntegerBinSineSpectrum(manager.fft(), nFft, 100);
}

void PulseAudioSoundManagerTest::testStereoChannelDownmix()
{
	PulseAudioSoundManager manager;
	manager.m_ss.channels = 2;
	QVERIFY(manager.init_buffers());

	const size_t N = manager.m_buffer_samples;
	const size_t nFft = manager.fftSize();
	const std::vector<float> left = makeSineWave(N, 46.0, 1.0f, N);
	const std::vector<float> right = makeSineWave(N, 200.0, 1.0f, N);

	std::vector<float> interleaved(N * 2);

	// Channel 0 silent, channel 1 active -> downmix produces 0.5x amplitude at channel 1's bin 200
	for (size_t i = 0; i < N; ++i) {
		interleaved[i * 2] = 0.0f;
		interleaved[i * 2 + 1] = right[i];
	}
	manager.consumeAudioData(interleaved.data(), interleaved.size() * sizeof(float));
	manager.updateFft();
	QCOMPARE(manager.m_pa_samples_read, size_t(0));
	verifyIntegerBinSineSpectrum(manager.fft(), nFft, 200, 0.5f);

	// Both channels active at distinct frequencies -> both appear at 0.5x amplitude
	for (size_t i = 0; i < N; ++i) {
		interleaved[i * 2] = left[i];
		interleaved[i * 2 + 1] = right[i];
	}
	manager.consumeAudioData(interleaved.data(), interleaved.size() * sizeof(float));
	manager.updateFft();
	QCOMPARE(manager.m_pa_samples_read, size_t(0));
	const float *fft = manager.fft();
	QVERIFY2(std::abs(fft[46] - 0.5f) < 0.005f,
		qPrintable(QStringLiteral("Expected stereo downmix fft[46] ~ 0.5, got %1").arg(fft[46])));
	QVERIFY2(std::abs(fft[200] - 0.5f) < 0.005f,
		qPrintable(QStringLiteral("Expected stereo downmix fft[200] ~ 0.5, got %1").arg(fft[200])));
	for (size_t i = 0; i < nFft; ++i) {
		const size_t dist46 = (i > 46) ? (i - 46) : (46 - i);
		const size_t dist200 = (i > 200) ? (i - 200) : (200 - i);
		if (dist46 >= 10 && dist200 >= 10) {
			QVERIFY2(fft[i] < 0.002f,
				qPrintable(QStringLiteral("Expected far bin fft[%1] < 0.002, got %2").arg(i).arg(fft[i])));
		}
	}

	// Identical signal on both channels preserves unit amplitude
	for (size_t i = 0; i < N; ++i) {
		interleaved[i * 2] = left[i];
		interleaved[i * 2 + 1] = left[i];
	}
	manager.consumeAudioData(interleaved.data(), interleaved.size() * sizeof(float));
	manager.updateFft();
	QCOMPARE(manager.m_pa_samples_read, size_t(0));
	verifyIntegerBinSineSpectrum(manager.fft(), nFft, 46, 1.0f);
}

void PulseAudioSoundManagerTest::testMultiChannelDownmix()
{
	PulseAudioSoundManager manager;
	manager.m_ss.channels = 4;
	QVERIFY(manager.init_buffers());

	const size_t N = manager.m_buffer_samples;
	const std::vector<float> ch3 = makeSineWave(N, 100.0, 1.0f, N);

	std::vector<float> interleaved(N * 4, 0.0f);
	for (size_t i = 0; i < N; ++i) {
		interleaved[i * 4 + 3] = ch3[i];
	}

	manager.consumeAudioData(interleaved.data(), interleaved.size() * sizeof(float));
	manager.updateFft();
	QCOMPARE(manager.m_pa_samples_read, size_t(0));
	verifyIntegerBinSineSpectrum(manager.fft(), manager.fftSize(), 100, 0.25f);
}

void PulseAudioSoundManagerTest::testVisualizerRespondsToLowAndMidFrequencies()
{
	constexpr int kNumLeds = 10;
	const QList<bool> prevEnabled = enableLedsForTest(kNumLeds);
	const auto restoreLeds = qScopeGuard([&prevEnabled]() { restoreLedStates(prevEnabled); });

	std::unique_ptr<SoundVisualizerBase> visualizer(SoundVisualizerBase::createWithID(0));
	QVERIFY(visualizer != nullptr);
	visualizer->setMinColor(Qt::black);
	visualizer->setMaxColor(Qt::white);
	visualizer->setLiquidMode(false);
	visualizer->clear(kNumLeds);

	PulseAudioSoundManager manager;
	QVERIFY(manager.init_buffers());
	QList<QRgb> colors = makeZeroColors(kNumLeds);

	// Low frequency (bin 2 maps to LED index 1)
	manager.m_pa_buf = makeSineWave(manager.m_buffer_samples, 2.0, 1.0f, manager.m_buffer_samples);
	manager.process_fft();
	manager.updateFft();
	QVERIFY(visualizer->visualize(manager.fft(), manager.fftSize(), colors));
	QVERIFY2(qRed(colors[1]) > 240 && qGreen(colors[1]) > 240 && qBlue(colors[1]) > 240,
		qPrintable(QStringLiteral("Expected low-frequency LED[1] bright, got rgb(%1,%2,%3)")
			.arg(qRed(colors[1])).arg(qGreen(colors[1])).arg(qBlue(colors[1]))));

	// Mid frequency (bin 46 maps to LED index 6)
	visualizer->clear(kNumLeds);
	std::fill(colors.begin(), colors.end(), 0);
	manager.m_pa_buf = makeSineWave(manager.m_buffer_samples, 46.0, 1.0f, manager.m_buffer_samples);
	manager.process_fft();
	manager.updateFft();
	QVERIFY(visualizer->visualize(manager.fft(), manager.fftSize(), colors));
	QVERIFY2(qRed(colors[6]) > 240 && qGreen(colors[6]) > 240 && qBlue(colors[6]) > 240,
		qPrintable(QStringLiteral("Expected mid-frequency LED[6] bright, got rgb(%1,%2,%3)")
			.arg(qRed(colors[6])).arg(qGreen(colors[6])).arg(qBlue(colors[6]))));
}

void PulseAudioSoundManagerTest::testSetVisualizerClearsStaleColors()
{
	constexpr int kNumLeds = 13;
	const QList<bool> prevEnabled = enableLedsForTest(kNumLeds);
	const auto restoreLeds = qScopeGuard([&prevEnabled]() { restoreLedStates(prevEnabled); });

	PulseAudioSoundManager manager;
	QVERIFY(manager.init_buffers());
	manager.setNumberOfLeds(kNumLeds);
	manager.setVisualizer(0);
	manager.setSendDataOnlyIfColorsChanged(true);

	QCOMPARE(manager.m_colors.size(), kNumLeds);
	manager.m_colors[6] = qRgb(0, 255, 0);
	manager.m_colors[12] = qRgb(0, 128, 255);

	QSignalSpy colorsSpy(&manager, &SoundManagerBase::updateLedsColors);

	// Switching to Twin Peaks must clear any colors left by the previous visualizer
	manager.setVisualizer(1);
	QCOMPARE(manager.m_colors.size(), kNumLeds);
	for (int i = 0; i < kNumLeds; ++i) {
		QCOMPARE(manager.m_colors[i], QRgb(0));
	}

	manager.setLiquidMode(false);
	manager.setMinColor(Qt::red);
	manager.setMaxColor(Qt::blue);

	// Even during silence with SendDataOnlyIfColorsChanges=true, the first update emits the cleared frame
	const std::vector<float> silence(manager.m_buffer_samples, 0.0f);
	manager.consumeAudioData(silence.data(), silence.size() * sizeof(float));
	manager.updateColors();
	QCOMPARE(colorsSpy.count(), 1);
	for (int i = 0; i < kNumLeds; ++i) {
		QCOMPARE(manager.m_colors[i], QRgb(0));
	}

	const std::vector<float> loudSine = makeSineWave(manager.m_buffer_samples, 100.0, 1.0f, manager.m_buffer_samples);
	manager.consumeAudioData(loudSine.data(), loudSine.size() * sizeof(float));
	manager.updateColors();
	QVERIFY(qBlue(manager.m_colors[6]) > 0 && qGreen(manager.m_colors[6]) == 0);
	for (int i = 0; i < 6; ++i) {
		QCOMPARE(manager.m_colors[i], manager.m_colors[kNumLeds - 1 - i]);
	}

	for (int frame = 0; frame < 120; ++frame) {
		manager.consumeAudioData(silence.data(), silence.size() * sizeof(float));
		manager.updateColors();
		if (std::all_of(manager.m_colors.cbegin(), manager.m_colors.cend(), [](QRgb c) { return c == 0; })) {
			break;
		}
	}
	for (int i = 0; i < kNumLeds; ++i) {
		QCOMPARE(manager.m_colors[i], QRgb(0));
	}
}

void PulseAudioSoundManagerTest::testSampleRateUpdateAndReset()
{
	constexpr int kNumLeds = 10;
	const QList<bool> prevEnabled = enableLedsForTest(kNumLeds);
	const auto restoreLeds = qScopeGuard([&prevEnabled]() { restoreLedStates(prevEnabled); });

	PulseAudioSoundManager manager;
	QVERIFY(manager.init_buffers());
	manager.setNumberOfLeds(kNumLeds);
	manager.setVisualizer(1); // Twin Peaks
	manager.setLiquidMode(false);
	manager.setMinColor(Qt::red);
	manager.setMaxColor(Qt::blue);

	QCOMPARE(manager.sampleRate(), SoundVisualizerBase::kDefaultSampleRateHz);

	// Establish a high peak at 44.1 kHz
	const std::vector<float> loudSine = makeSineWave(manager.m_buffer_samples, 100.0, 1.0f, manager.m_buffer_samples);
	manager.consumeAudioData(loudSine.data(), loudSine.size() * sizeof(float));
	manager.updateColors();
	QVERIFY(manager.m_colors[0] != QRgb(0));

	// Changing sample rate must clear Twin Peaks state so silence immediately produces zero instead of slow decay
	manager.setSampleRate(192000u);
	QCOMPARE(manager.sampleRate(), 192000u);

	const std::vector<float> silence(manager.m_buffer_samples, 0.0f);
	manager.consumeAudioData(silence.data(), silence.size() * sizeof(float));
	manager.updateColors();
	for (int i = 0; i < kNumLeds; ++i) {
		QCOMPARE(manager.m_colors[i], QRgb(0));
	}

	manager.setSampleRate(0u);
	QCOMPARE(manager.sampleRate(), SoundVisualizerBase::kDefaultSampleRateHz);
}

void PulseAudioSoundManagerTest::testFftStagingIsolationAndConcurrentReadWrite()
{
	constexpr int kNumLeds = 10;
	const QList<bool> prevEnabled = enableLedsForTest(kNumLeds);
	const auto restoreLeds = qScopeGuard([&prevEnabled]() { restoreLedStates(prevEnabled); });

	PulseAudioSoundManager manager;
	QVERIFY(manager.init_buffers());
	manager.setNumberOfLeds(kNumLeds);
	manager.setVisualizer(0);

	// 1. process_fft() writes only to m_fftStaging; m_fft remains untouched until updateFft() runs
	manager.m_pa_buf = makeSineWave(manager.m_buffer_samples, 46.0, 1.0f, manager.m_buffer_samples);
	manager.process_fft();
	QCOMPARE(manager.fft()[46], 0.0f);

	manager.updateFft();
	verifyIntegerBinSineSpectrum(manager.fft(), manager.fftSize(), 46);

	// 2. clearFftStaging() (stream hole path) does not touch m_fft directly until updateFft() copies it
	manager.clearFftStaging();
	QVERIFY(manager.fft()[46] > 0.9f);
	manager.updateFft();
	QCOMPARE(manager.fft()[46], 0.0f);

	// 3. Concurrent producer thread (consumeAudioData) + main-thread updateColors()
	const std::vector<float> toneA = makeSineWave(manager.m_buffer_samples, 46.0, 1.0f, manager.m_buffer_samples);
	const std::vector<float> toneB = makeSineWave(manager.m_buffer_samples, 200.0, 0.5f, manager.m_buffer_samples);
	std::atomic<bool> producerDone{ false };
	std::atomic<bool> stopProducer{ false };

	std::unique_ptr<QThread> producer(QThread::create([&]() {
		const auto markDone = qScopeGuard([&]() { producerDone.store(true, std::memory_order_release); });
		for (int i = 0; i < 120 && !stopProducer.load(std::memory_order_relaxed); ++i) {
			const auto &wave = (i % 2 == 0) ? toneA : toneB;
			manager.consumeAudioData(wave.data(), wave.size() * sizeof(float));
			if (i % 15 == 0)
				manager.clearFftStaging();
		}
	}));
	QVERIFY(producer != nullptr);
	const auto joinProducer = qScopeGuard([&]() {
		stopProducer.store(true, std::memory_order_relaxed);
		if (producer && producer->isRunning())
			producer->wait();
	});

	producer->start();
	QElapsedTimer deadline;
	deadline.start();
	while (!producerDone.load(std::memory_order_acquire) && deadline.elapsed() < 15000) {
		manager.updateColors();
		for (size_t i = 0; i < manager.fftSize(); ++i) {
			QVERIFY(std::isfinite(manager.fft()[i]));
			QVERIFY(manager.fft()[i] >= 0.0f);
		}
	}
	const bool timedOut = !producerDone.load(std::memory_order_acquire);
	stopProducer.store(true, std::memory_order_relaxed);
	QVERIFY(producer->wait(15000));
	QVERIFY2(!timedOut, "Concurrent FFT producer timed out");

	// clearFftBuffers() wipes both staging and published m_fft
	manager.clearFftBuffers();
	for (size_t i = 0; i < manager.fftSize(); ++i) {
		QCOMPARE(manager.fft()[i], 0.0f);
	}
}

void PulseAudioSoundManagerTest::testNonFiniteAudioSamplesSanitized()
{
	PulseAudioSoundManager manager;
	QVERIFY(manager.init_buffers());

	std::vector<float> corrupt = makeSineWave(manager.m_buffer_samples, 46.0, 1.0f, manager.m_buffer_samples);
	corrupt[0] = std::numeric_limits<float>::quiet_NaN();
	corrupt[17] = std::numeric_limits<float>::infinity();
	corrupt[512] = -std::numeric_limits<float>::infinity();

	manager.consumeAudioData(corrupt.data(), corrupt.size() * sizeof(float));
	manager.updateFft();

	for (size_t i = 0; i < manager.fftSize(); ++i) {
		QVERIFY2(std::isfinite(manager.fft()[i]) && manager.fft()[i] >= 0.0f,
			qPrintable(QStringLiteral("Expected finite non-negative fft[%1], got %2").arg(i).arg(manager.fft()[i])));
	}
	// Remaining clean sine energy around bin 46 is still intact
	QVERIFY(manager.fft()[46] > 0.9f);
}

void PulseAudioSoundManagerTest::testBuildConnectCandidatesForPipeWireAndSavedDevices()
{
	const QList<PulseAudioSoundManager::PulseDevice> devices = {
		{ QStringLiteral("HDMI Audio Monitor"), QStringLiteral("alsa_output.hdmi.monitor"), SoundManagerDeviceInfo::Loopback },
		{ QStringLiteral("USB DAC Monitor"), QStringLiteral("alsa_output.usb.monitor"), SoundManagerDeviceInfo::Loopback },
		{ QStringLiteral("USB Mic"), QStringLiteral("alsa_input.usb.mono"), SoundManagerDeviceInfo::Input },
	};
	const QByteArray resolvedMonitor = QByteArrayLiteral("alsa_output.usb.monitor");

	// 1. Default output prefers introspected default sink monitor over @DEFAULT_MONITOR@ (PipeWire < 0.3.72 safe)
	{
		const QList<QByteArray> c = PulseAudioSoundManager::buildConnectCandidates(
			SoundManagerDeviceInfo::DefaultOutputId, devices, resolvedMonitor);
		QCOMPARE(c.size(), 3);
		QCOMPARE(c[0], resolvedMonitor);
		QCOMPARE(c[1], QByteArrayLiteral("alsa_output.hdmi.monitor"));
		QCOMPARE(c[2], QByteArrayLiteral("@DEFAULT_MONITOR@"));
	}

	// 2. Default output when server_info introspection returns empty falls back to first loopback before @DEFAULT_MONITOR@
	{
		const QList<QByteArray> c = PulseAudioSoundManager::buildConnectCandidates(
			SoundManagerDeviceInfo::DefaultOutputId, devices, QByteArray());
		QCOMPARE(c.size(), 2);
		QCOMPARE(c[0], QByteArrayLiteral("alsa_output.hdmi.monitor"));
		QCOMPARE(c[1], QByteArrayLiteral("@DEFAULT_MONITOR@"));
	}

	// 3. Default input uses empty target (nullptr) rather than @DEFAULT_SOURCE@ (PipeWire < 0.3.72 safe)
	{
		const QList<QByteArray> c = PulseAudioSoundManager::buildConnectCandidates(
			SoundManagerDeviceInfo::DefaultInputId, devices, resolvedMonitor);
		QCOMPARE(c.size(), 1);
		QVERIFY(c[0].isEmpty());
	}

	// 4. Valid saved device tries saved source first, then deduplicated resolved monitor & fallbacks
	{
		const QList<QByteArray> c = PulseAudioSoundManager::buildConnectCandidates(
			3, devices, resolvedMonitor);
		QCOMPARE(c.size(), 4);
		QCOMPARE(c[0], QByteArrayLiteral("alsa_input.usb.mono"));
		QCOMPARE(c[1], resolvedMonitor);
		QCOMPARE(c[2], QByteArrayLiteral("alsa_output.hdmi.monitor"));
		QCOMPARE(c[3], QByteArrayLiteral("@DEFAULT_MONITOR@"));
	}

	// 5. Saved device matching resolvedMonitor is deduplicated
	{
		const QList<QByteArray> c = PulseAudioSoundManager::buildConnectCandidates(
			2, devices, resolvedMonitor);
		QCOMPARE(c.size(), 3);
		QCOMPARE(c[0], resolvedMonitor);
		QCOMPARE(c[1], QByteArrayLiteral("alsa_output.hdmi.monitor"));
		QCOMPARE(c[2], QByteArrayLiteral("@DEFAULT_MONITOR@"));
	}

	// 6. Out-of-range saved device falls back to default monitor chain
	{
		const QList<QByteArray> c = PulseAudioSoundManager::buildConnectCandidates(
			99, devices, resolvedMonitor);
		QCOMPARE(c.size(), 3);
		QCOMPARE(c[0], resolvedMonitor);
		QCOMPARE(c[1], QByteArrayLiteral("alsa_output.hdmi.monitor"));
		QCOMPARE(c[2], QByteArrayLiteral("@DEFAULT_MONITOR@"));
	}
}

void PulseAudioSoundManagerTest::testDeviceListGroupingSortingAndSetDeviceRecovery()
{
	FakeSoundManagerForPolicyTest mgr;
	QSignalSpy listSpy(&mgr, &SoundManagerBase::deviceList);
	mgr.requestDeviceList();

	QCOMPARE(listSpy.count(), 1);
	const QList<SoundManagerDeviceInfo> list = listSpy.takeFirst().at(0).value<QList<SoundManagerDeviceInfo>>();
	QCOMPARE(list.size(), 6);
	// Default entries stay in insertion order (Default output before Default input)
	QCOMPARE(list[0].id, SoundManagerDeviceInfo::DefaultOutputId);
	QCOMPARE(list[1].id, SoundManagerDeviceInfo::DefaultInputId);
	// Loopback entries naturally sorted ("Speaker 2" before "Speaker 10")
	QCOMPARE(list[2].name, QStringLiteral("Speaker 2"));
	QCOMPARE(list[3].name, QStringLiteral("Speaker 10"));
	// Input entries naturally sorted ("Mic 2" before "Mic 10")
	QCOMPARE(list[4].name, QStringLiteral("Mic 2"));
	QCOMPARE(list[5].name, QStringLiteral("Mic 10"));

	// Failed device open preserves m_isRequested so switching back to a working device restarts capture
	mgr.setDevice(SoundManagerDeviceInfo::DefaultInputId);
	mgr.startCalls.clear();
	mgr.start(true);
	QCOMPARE(mgr.startCalls.size(), 1);
	QCOMPARE(mgr.startCalls[0], qMakePair(true, SoundManagerDeviceInfo::DefaultInputId));

	mgr.startCalls.clear();
	mgr.setDevice(SoundManagerDeviceInfo::DefaultOutputId);
	QCOMPARE(mgr.startCalls.size(), 1);
	QCOMPARE(mgr.startCalls[0], qMakePair(true, SoundManagerDeviceInfo::DefaultOutputId));
}

void PulseAudioSoundManagerTest::testReconnectBackoffAndStartFalseStopsTimer()
{
	// Bounded exponential backoff: 1s, 1s, 2s, 4s, 8s, 16s, 30s, 30s...
	QCOMPARE(PulseAudioSoundManager::nextReconnectDelayMs(0), 1000);
	QCOMPARE(PulseAudioSoundManager::nextReconnectDelayMs(1), 1000);
	QCOMPARE(PulseAudioSoundManager::nextReconnectDelayMs(2), 2000);
	QCOMPARE(PulseAudioSoundManager::nextReconnectDelayMs(3), 4000);
	QCOMPARE(PulseAudioSoundManager::nextReconnectDelayMs(4), 8000);
	QCOMPARE(PulseAudioSoundManager::nextReconnectDelayMs(5), 16000);
	QCOMPARE(PulseAudioSoundManager::nextReconnectDelayMs(6), 30000);
	QCOMPARE(PulseAudioSoundManager::nextReconnectDelayMs(20), 30000);

	// start(false) from a failed-retry state (m_isEnabled == false, m_isRequested == true)
	// must stop m_pa_alive_timer and reset retry state
	PulseAudioSoundManager manager;
	manager.m_isRequested = true;
	manager.m_isEnabled = false;
	manager.m_reconnectFailures = 4;
	manager.m_reconnectFailureStage = PulseAudioSoundManager::ReconnectFailureStage::StreamFailed;
	manager.m_devices.append({ QStringLiteral("Stale Monitor"), QStringLiteral("stale.monitor"), SoundManagerDeviceInfo::Loopback });
	manager.scheduleReconnectTimer();
	QVERIFY(manager.m_pa_alive_timer.isActive());
	QCOMPARE(manager.m_pa_alive_timer.interval(), 8000);

	manager.start(false);
	QVERIFY(!manager.m_pa_alive_timer.isActive());
	QCOMPARE(manager.m_isRequested, false);
	QCOMPARE(manager.m_reconnectFailures, 0);
	QCOMPARE(manager.m_reconnectFailureStage, PulseAudioSoundManager::ReconnectFailureStage::None);

	// Uninit() must clear cached devices from a dead daemon session
	QVERIFY(!manager.m_devices.isEmpty());
	manager.Uninit();
	QVERIFY(manager.m_devices.isEmpty());
}

void PulseAudioSoundManagerTest::testSettingsProfileChangedLeavingSoundVizDoesNotRestartCapture()
{
	const Lightpack::Mode prevMode = Settings::getLightpackMode();
	const int prevDevice = Settings::getSoundVisualizerDevice();
	const auto restore = qScopeGuard([prevMode, prevDevice]() {
		Settings::setLightpackMode(prevMode);
		Settings::setSoundVisualizerDevice(prevDevice);
	});

	FakeSoundManagerForPolicyTest mgr;
	Settings::setLightpackMode(Lightpack::SoundVisualizeMode);
	Settings::setSoundVisualizerDevice(1);
	mgr.setDevice(1);
	mgr.start(true);
	QCOMPARE(mgr.m_isEnabled, true);
	QCOMPARE(mgr.m_isRequested, true);

	// 1. Switching away from SoundVisualizeMode to AmbilightMode with a different device
	// must stop capture and must NOT spuriously start(true) on the new profile's device
	Settings::setLightpackMode(Lightpack::AmbilightMode);
	Settings::setSoundVisualizerDevice(2);
	mgr.startCalls.clear();
	mgr.settingsProfileChanged(QStringLiteral("AmbilightProfile"));
	QCOMPARE(mgr.startCalls.size(), 1);
	QCOMPARE(mgr.startCalls[0], qMakePair(false, 1));
	QCOMPARE(mgr.m_isEnabled, false);
	QCOMPARE(mgr.m_isRequested, false);

	// 2. Staying in SoundVisualizeMode while switching devices stops old and starts new once
	Settings::setLightpackMode(Lightpack::SoundVisualizeMode);
	mgr.start(true);
	Settings::setSoundVisualizerDevice(3);
	mgr.startCalls.clear();
	mgr.settingsProfileChanged(QStringLiteral("SoundVizProfile2"));
	QCOMPARE(mgr.startCalls.size(), 2);
	QCOMPARE(mgr.startCalls[0], qMakePair(false, 2));
	QCOMPARE(mgr.startCalls[1], qMakePair(true, 3));
	QCOMPARE(mgr.m_isEnabled, true);
}
