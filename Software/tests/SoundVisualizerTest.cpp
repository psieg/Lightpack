/*
 * SoundVisualizerTest.cpp
 *
 *	Project: Prismatik
 *
 *	Prismatik is a free, open-source software: you can redistribute it and/or
 *	modify it under the terms of the GNU General Public License as published
 *	by the Free Software Foundation, either version 2 of the License, or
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

#include "SoundVisualizerTest.hpp"

#include <QtTest>
#include <QElapsedTimer>
#include <QMutex>
#include <QMutexLocker>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QThread>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <vector>

#include "../src/Settings.hpp"
#include "../src/SoundVisualizer.hpp"
#include "../src/WindowsSoundManagerPolicy.hpp"
#include "../src/MacOSSoundManagerPolicy.hpp"
#if defined(PULSEAUDIO_SUPPORT) || defined(WASAPI_SOUND_SUPPORT)
#include "../src/SoundManagerBase.hpp"
#endif

using namespace SettingsScope;

namespace {

constexpr size_t kFftSize = 1024;
constexpr size_t kPeakBin = 100;
constexpr int kMaxFadeFrames = 120;

QList<QRgb> makeZeroColors(int count)
{
	QList<QRgb> colors;
	colors.reserve(count);
	for (int i = 0; i < count; ++i)
		colors.append(0);
	return colors;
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

std::unique_ptr<SoundVisualizerBase> createVisualizer(int id,
	bool liquidMode,
	const QColor &minColor = Qt::red,
	const QColor &maxColor = Qt::blue)
{
	std::unique_ptr<SoundVisualizerBase> visualizer(SoundVisualizerBase::createWithID(id));
	if (visualizer) {
		visualizer->setMinColor(minColor);
		visualizer->setMaxColor(maxColor);
		visualizer->setLiquidMode(liquidMode);
	}
	return visualizer;
}

std::unique_ptr<SoundVisualizerBase> createTwinPeaksVisualizer(bool liquidMode,
	const QColor &minColor = Qt::red,
	const QColor &maxColor = Qt::blue)
{
	return createVisualizer(1, liquidMode, minColor, maxColor);
}

std::unique_ptr<SoundVisualizerBase> createPrismatikVisualizer(
	const QColor &minColor = Qt::black,
	const QColor &maxColor = Qt::white)
{
	return createVisualizer(0, false, minColor, maxColor);
}

void fadeOutOnSilence(SoundVisualizerBase &visualizer, const std::vector<float> &silence, QList<QRgb> &colors)
{
	for (int frame = 0; frame < kMaxFadeFrames; ++frame) {
		visualizer.visualize(silence.data(), silence.size(), colors);
		if (std::all_of(colors.cbegin(), colors.cend(), [](QRgb c) { return c == 0; })) {
			break;
		}
	}
}

class ScopedWarningCapture
{
public:
	ScopedWarningCapture()
	{
		QMutexLocker locker(&s_mutex);
		s_captured = &m_warnings;
		s_prevHandler = qInstallMessageHandler(&ScopedWarningCapture::handler);
	}

	~ScopedWarningCapture()
	{
		QMutexLocker locker(&s_mutex);
		qInstallMessageHandler(s_prevHandler);
		s_captured = nullptr;
		s_prevHandler = nullptr;
	}

	ScopedWarningCapture(const ScopedWarningCapture &) = delete;
	ScopedWarningCapture &operator=(const ScopedWarningCapture &) = delete;

	QStringList takeWarnings()
	{
		QMutexLocker locker(&s_mutex);
		QStringList out = m_warnings;
		m_warnings.clear();
		return out;
	}

private:
	static void handler(QtMsgType type, const QMessageLogContext &ctx, const QString &msg)
	{
		QtMessageHandler prev = nullptr;
		{
			QMutexLocker locker(&s_mutex);
			if (type == QtWarningMsg && s_captured) {
				s_captured->append(msg);
				return;
			}
			prev = s_prevHandler;
		}
		if (prev) {
			prev(type, ctx, msg);
		} else if (type == QtCriticalMsg || type == QtFatalMsg) {
			const QByteArray formatted = qFormatLogMessage(type, ctx, msg).toLocal8Bit();
			std::fwrite(formatted.constData(), 1, static_cast<std::size_t>(formatted.size()), stderr);
			std::fputc('\n', stderr);
		}
	}

	QStringList m_warnings;
	static inline QMutex s_mutex;
	static inline QStringList *s_captured = nullptr;
	static inline QtMessageHandler s_prevHandler = nullptr;
};

} // namespace

void SoundVisualizerTest::initTestCase()
{
	static QTemporaryDir s_configDir;
	QVERIFY(s_configDir.isValid());
	Settings::Initialize(s_configDir.path(), false);
}

void SoundVisualizerTest::testTwinPeaksOddLedCountUpdatesMiddlePixel()
{
	constexpr int kNumLeds = 13;
	const QList<bool> prevEnabled = enableLedsForTest(kNumLeds);
	const auto restore = qScopeGuard([&prevEnabled]() { restoreLedStates(prevEnabled); });

	auto visualizer = createTwinPeaksVisualizer(false, Qt::red, Qt::blue);
	QVERIFY(visualizer != nullptr);
	visualizer->clear(kNumLeds);

	// Seed stale green color on middle LED (index 6) as if left over from another visualizer
	const QRgb staleGreen = qRgb(0, 255, 0);
	QList<QRgb> colors = makeZeroColors(kNumLeds);
	colors[6] = staleGreen;

	std::vector<float> loudFft(kFftSize, 0.0f);
	loudFft[kPeakBin] = 1.0f;
	QVERIFY(visualizer->visualize(loudFft.data(), loudFft.size(), colors));

	// Center pixel must update to peak gradient (red -> blue), not remain stale green
	QVERIFY(colors[6] != staleGreen);
	QCOMPARE(qGreen(colors[6]), 0);
	QVERIFY2(qBlue(colors[6]) > qBlue(colors[5]),
		qPrintable(QStringLiteral("Expected center LED[6] blue (%1) > LED[5] blue (%2)")
			.arg(qBlue(colors[6])).arg(qBlue(colors[5]))));
	for (int i = 0; i < 6; ++i) {
		QCOMPARE(colors[i], colors[kNumLeds - 1 - i]);
	}

	// Lower amplitude keeps outer LEDs lit while middle LED starts fading
	const int peakMiddleBlue = qBlue(colors[6]);
	std::vector<float> mediumFft(kFftSize, 0.0f);
	mediumFft[kPeakBin] = 0.5f;
	QVERIFY(visualizer->visualize(mediumFft.data(), mediumFft.size(), colors));
	QVERIFY(colors[0] != 0);
	QVERIFY(colors[kNumLeds - 1] != 0);
	QVERIFY2(qBlue(colors[6]) < peakMiddleBlue,
		qPrintable(QStringLiteral("Expected middle LED[6] blue (%1) to fade below peak (%2)")
			.arg(qBlue(colors[6])).arg(peakMiddleBlue)));

	// Silence fades all 13 LEDs including the middle LED down to 0
	const std::vector<float> silence(kFftSize, 0.0f);
	fadeOutOnSilence(*visualizer, silence, colors);
	for (int i = 0; i < kNumLeds; ++i) {
		QCOMPARE(colors[i], QRgb(0));
	}
}

void SoundVisualizerTest::testTwinPeaksSingleLed()
{
	constexpr int kNumLeds = 1;
	const QList<bool> prevEnabled = enableLedsForTest(kNumLeds);
	const auto restore = qScopeGuard([&prevEnabled]() { restoreLedStates(prevEnabled); });

	auto visualizer = createTwinPeaksVisualizer(false, Qt::red, Qt::blue);
	QVERIFY(visualizer != nullptr);
	visualizer->clear(kNumLeds);

	QList<QRgb> colors = makeZeroColors(kNumLeds);
	std::vector<float> loudFft(kFftSize, 0.0f);
	loudFft[kPeakBin] = 1.0f;

	QVERIFY(visualizer->visualize(loudFft.data(), loudFft.size(), colors));
	QVERIFY(colors[0] != QRgb(0));

	const std::vector<float> silence(kFftSize, 0.0f);
	fadeOutOnSilence(*visualizer, silence, colors);
	QCOMPARE(colors[0], QRgb(0));
}

void SoundVisualizerTest::testTwinPeaksEvenLedCountPreservesSymmetry()
{
	constexpr int kNumLeds = 12;
	const QList<bool> prevEnabled = enableLedsForTest(kNumLeds);
	const auto restore = qScopeGuard([&prevEnabled]() { restoreLedStates(prevEnabled); });

	auto visualizer = createTwinPeaksVisualizer(false, Qt::red, Qt::blue);
	QVERIFY(visualizer != nullptr);
	visualizer->clear(kNumLeds);

	QList<QRgb> colors = makeZeroColors(kNumLeds);
	std::vector<float> loudFft(kFftSize, 0.0f);
	loudFft[kPeakBin] = 1.0f;

	QVERIFY(visualizer->visualize(loudFft.data(), loudFft.size(), colors));
	for (int i = 0; i < kNumLeds / 2; ++i) {
		QVERIFY(colors[i] != QRgb(0));
		QCOMPARE(colors[i], colors[kNumLeds - 1 - i]);
	}

	const std::vector<float> silence(kFftSize, 0.0f);
	fadeOutOnSilence(*visualizer, silence, colors);
	for (int i = 0; i < kNumLeds; ++i) {
		QCOMPARE(colors[i], QRgb(0));
	}
}

void SoundVisualizerTest::testTwinPeaksDisabledMiddleLedStaysOff()
{
	constexpr int kNumLeds = 13;
	const QList<bool> prevEnabled = enableLedsForTest(kNumLeds);
	const auto restore = qScopeGuard([&prevEnabled]() { restoreLedStates(prevEnabled); });

	Settings::setLedEnabled(6, false);

	auto visualizer = createTwinPeaksVisualizer(false, Qt::red, Qt::blue);
	QVERIFY(visualizer != nullptr);
	visualizer->clear(kNumLeds);

	QList<QRgb> colors = makeZeroColors(kNumLeds);
	colors[6] = qRgb(0, 255, 0);

	std::vector<float> loudFft(kFftSize, 0.0f);
	loudFft[kPeakBin] = 1.0f;

	QVERIFY(visualizer->visualize(loudFft.data(), loudFft.size(), colors));
	QCOMPARE(colors[6], QRgb(0));
	QVERIFY(colors[0] != QRgb(0));
	QVERIFY(colors[5] != QRgb(0));
	QVERIFY(colors[7] != QRgb(0));
	QVERIFY(colors[12] != QRgb(0));
}

void SoundVisualizerTest::testTwinPeaksLiquidModeDoesNotFailOnHighHue()
{
	constexpr int kNumLeds = 13;
	const QList<bool> prevEnabled = enableLedsForTest(kNumLeds);
	const auto restore = qScopeGuard([&prevEnabled]() { restoreLedStates(prevEnabled); });

	auto visualizer = createTwinPeaksVisualizer(true);
	QVERIFY(visualizer != nullptr);
	visualizer->clear(kNumLeds);

	ScopedWarningCapture warningCapture;
	visualizer->setSpeed(50);
	visualizer->start();

	const QRgb staleGreen = qRgb(0, 255, 0);
	QList<QRgb> colors = makeZeroColors(kNumLeds);
	colors[6] = staleGreen;

	std::vector<float> loudFft(kFftSize, 0.0f);
	loudFft[kPeakBin] = 1.0f;

	QVERIFY(visualizer->visualize(loudFft.data(), loudFft.size(), colors));
	QVERIFY(colors[6] != staleGreen);
	QVERIFY(colors[6] != QRgb(0));
	QVERIFY2(warningCapture.takeWarnings().isEmpty(), "Unexpected Qt warnings during liquid-mode startup");

	// Stop background timer so deterministic RGB test states are not mutated mid-check
	visualizer->m_generator.stop();

	// 1. High-hue blue (hslHue == 240 >= 180): complementary hue wraps to 60 (yellow)
	visualizer->m_generator.m_red = 0;
	visualizer->m_generator.m_green = 0;
	visualizer->m_generator.m_blue = 255;
	std::fill(colors.begin(), colors.end(), 0);
	colors[6] = staleGreen;
	QVERIFY(visualizer->visualize(loudFft.data(), loudFft.size(), colors));
	QVERIFY2(warningCapture.takeWarnings().isEmpty(), "Unexpected Qt warnings for hue 240");
	QCOMPARE(qRed(colors[0]), 0);
	QCOMPARE(qGreen(colors[0]), 0);
	QVERIFY(qBlue(colors[0]) > 200);
	QVERIFY(colors[6] != staleGreen);
	QVERIFY2(qRed(colors[6]) > 180 && qGreen(colors[6]) > 180 && qBlue(colors[6]) < 50,
		qPrintable(QStringLiteral("Expected center LED[6] yellow complement for hue 240, got rgb(%1,%2,%3)")
			.arg(qRed(colors[6])).arg(qGreen(colors[6])).arg(qBlue(colors[6]))));

	// 2. High-hue purple (hslHue == 270 >= 180): complementary hue wraps to 90 (chartreuse)
	visualizer->m_generator.m_red = 128;
	visualizer->m_generator.m_green = 0;
	visualizer->m_generator.m_blue = 255;
	std::fill(colors.begin(), colors.end(), 0);
	QVERIFY(visualizer->visualize(loudFft.data(), loudFft.size(), colors));
	QVERIFY2(warningCapture.takeWarnings().isEmpty(), "Unexpected Qt warnings for hue 270");
	QVERIFY2(qGreen(colors[6]) > 180 && qBlue(colors[6]) < 50,
		qPrintable(QStringLiteral("Expected center LED[6] chartreuse complement for hue 270, got rgb(%1,%2,%3)")
			.arg(qRed(colors[6])).arg(qGreen(colors[6])).arg(qBlue(colors[6]))));

	// 3. Achromatic gray (hslHue == -1): preserves neutral lightness without warnings
	visualizer->m_generator.m_red = 128;
	visualizer->m_generator.m_green = 128;
	visualizer->m_generator.m_blue = 128;
	std::fill(colors.begin(), colors.end(), 0);
	QVERIFY(visualizer->visualize(loudFft.data(), loudFft.size(), colors));
	QVERIFY2(warningCapture.takeWarnings().isEmpty(), "Unexpected Qt warnings for achromatic gray");
	QCOMPARE(colors[6], qRgb(120, 120, 120));

	const std::vector<float> silence(kFftSize, 0.0f);
	fadeOutOnSilence(*visualizer, silence, colors);
	QVERIFY2(warningCapture.takeWarnings().isEmpty(), "Unexpected Qt warnings during liquid-mode fade-out");
	for (int i = 0; i < kNumLeds; ++i) {
		QCOMPARE(colors[i], QRgb(0));
	}
}

void SoundVisualizerTest::testPrismatikFillsFullArrayAtHighSampleRates()
{
	const QList<int> ledCounts = { 60, 120 };
	const QList<unsigned int> sampleRates = { 48000u, 96000u, 192000u, 384000u };

	for (const int numLeds : ledCounts) {
		const QList<bool> prevEnabled = enableLedsForTest(numLeds);
		const auto restore = qScopeGuard([&prevEnabled]() { restoreLedStates(prevEnabled); });

		for (const unsigned int sr : sampleRates) {
			const double binHz = static_cast<double>(sr) / (2.0 * static_cast<double>(kFftSize));
			const size_t maxAudibleBin = std::min(kFftSize - 1, static_cast<size_t>(std::round(11025.0 / binHz)));

			auto visualizer = createPrismatikVisualizer();
			QVERIFY(visualizer != nullptr);
			visualizer->clear(numLeds);

			// Energy across all audible bins up to ~11 kHz (and zero above) must light the entire LED array
			std::vector<float> audibleFft(kFftSize, 0.0f);
			for (size_t bin = 1; bin <= maxAudibleBin; ++bin) {
				audibleFft[bin] = 1.0f;
			}

			QList<QRgb> colors = makeZeroColors(numLeds);
			QVERIFY(visualizer->visualize(audibleFft.data(), audibleFft.size(), colors, sr));
			for (int i = 0; i < numLeds; ++i) {
				QVERIFY2(qRed(colors[i]) > 240 && qGreen(colors[i]) > 240 && qBlue(colors[i]) > 240,
					qPrintable(QStringLiteral("Expected LED[%1/%2] bright at %3 Hz, got rgb(%4,%5,%6)")
						.arg(i).arg(numLeds).arg(sr)
						.arg(qRed(colors[i])).arg(qGreen(colors[i])).arg(qBlue(colors[i]))));
			}

			// Ultrasonic-only energy (>15 kHz) must not light upper LEDs
			auto ultrasonicVisualizer = createPrismatikVisualizer();
			QVERIFY(ultrasonicVisualizer != nullptr);
			ultrasonicVisualizer->clear(numLeds);

			std::vector<float> ultrasonicFft(kFftSize, 0.0f);
			const size_t ultrasonicStart = static_cast<size_t>(std::ceil(15000.0 / binHz));
			for (size_t bin = ultrasonicStart; bin < kFftSize; ++bin) {
				ultrasonicFft[bin] = 1.0f;
			}
			QList<QRgb> ultrasonicColors = makeZeroColors(numLeds);
			ultrasonicVisualizer->visualize(ultrasonicFft.data(), ultrasonicFft.size(), ultrasonicColors, sr);
			for (int i = 0; i < numLeds; ++i) {
				QCOMPARE(ultrasonicColors[i], qRgb(0, 0, 0));
			}
		}
	}
}

void SoundVisualizerTest::testPrismatikSingleLedAndLowSampleRate()
{
	// Single-LED strip at 44.1 kHz must respond across the whole audible spectrum (e.g. ~1 kHz bin 46)
	{
		constexpr int kNumLeds = 1;
		const QList<bool> prevEnabled = enableLedsForTest(kNumLeds);
		const auto restore = qScopeGuard([&prevEnabled]() { restoreLedStates(prevEnabled); });

		auto visualizer = createPrismatikVisualizer();
		QVERIFY(visualizer != nullptr);
		visualizer->clear(kNumLeds);

		std::vector<float> tone1kFft(kFftSize, 0.0f);
		tone1kFft[46] = 1.0f;
		QList<QRgb> colors = makeZeroColors(kNumLeds);
		QVERIFY(visualizer->visualize(tone1kFft.data(), tone1kFft.size(), colors, 44100u));
		QVERIFY(qRed(colors[0]) > 240);
	}

	// Low sample rate (16 kHz -> Nyquist 8 kHz < 11.025 kHz) clamps to max valid bin without OOB reads
	{
		constexpr int kNumLeds = 30;
		const QList<bool> prevEnabled = enableLedsForTest(kNumLeds);
		const auto restore = qScopeGuard([&prevEnabled]() { restoreLedStates(prevEnabled); });

		auto visualizer = createPrismatikVisualizer();
		QVERIFY(visualizer != nullptr);
		visualizer->clear(kNumLeds);

		std::vector<float> nyquistFft(kFftSize, 0.0f);
		nyquistFft[kFftSize - 1] = 1.0f;
		QList<QRgb> colors = makeZeroColors(kNumLeds);
		QVERIFY(visualizer->visualize(nyquistFft.data(), nyquistFft.size(), colors, 16000u));
		QVERIFY(qRed(colors[kNumLeds - 1]) > 240);
	}
}

void SoundVisualizerTest::testPrismatikZeroSampleRateFallsBackToDefault()
{
	constexpr int kNumLeds = 60;
	const QList<bool> prevEnabled = enableLedsForTest(kNumLeds);
	const auto restore = qScopeGuard([&prevEnabled]() { restoreLedStates(prevEnabled); });

	auto visZero = createPrismatikVisualizer();
	auto visDefault = createPrismatikVisualizer();
	QVERIFY(visZero != nullptr && visDefault != nullptr);
	visZero->clear(kNumLeds);
	visDefault->clear(kNumLeds);

	std::vector<float> fft(kFftSize, 0.0f);
	fft[5] = 0.8f;
	fft[50] = 0.8f;
	fft[250] = 0.8f;
	fft[512] = 0.8f;

	QList<QRgb> colorsZero = makeZeroColors(kNumLeds);
	QList<QRgb> colorsDefault = makeZeroColors(kNumLeds);
	QVERIFY(visZero->visualize(fft.data(), fft.size(), colorsZero, 0u));
	QVERIFY(visDefault->visualize(fft.data(), fft.size(), colorsDefault, SoundVisualizerBase::kDefaultSampleRateHz));
	QCOMPARE(colorsZero, colorsDefault);
}

void SoundVisualizerTest::testTwinPeaksScalesSensitiveRangeBySampleRate()
{
	constexpr int kNumLeds = 20;
	constexpr int kHalfLeds = kNumLeds / 2;
	constexpr unsigned int kHighSampleRate = 192000u;
	const QList<bool> prevEnabled = enableLedsForTest(kNumLeds);
	const auto restore = qScopeGuard([&prevEnabled]() { restoreLedStates(prevEnabled); });

	// At 192 kHz / 2048-point FFT, binHz = 93.75 Hz:
	// - bin 10 (~938 Hz) is outside the 1950..5050 Hz boost band
	// - bin 32 (~3000 Hz) is inside the 1950..5050 Hz boost band (6x amplified)
	// - bin 128 (~12000 Hz) is outside the boost band (previously fell inside hardcoded 44.1 kHz bins 92..240)
	std::vector<float> baselineFft(kFftSize, 0.0f);
	baselineFft[10] = 100.0f;

	std::vector<float> inBandFft(kFftSize, 0.0f);
	inBandFft[32] = 10.0f;

	std::vector<float> outOfBandFft(kFftSize, 0.0f);
	outOfBandFft[128] = 10.0f;

	auto visInBand = createTwinPeaksVisualizer(false, Qt::red, Qt::blue);
	auto visOutOfBand = createTwinPeaksVisualizer(false, Qt::red, Qt::blue);
	QVERIFY(visInBand != nullptr && visOutOfBand != nullptr);

	QList<QRgb> colorsIn = makeZeroColors(kNumLeds);
	QList<QRgb> colorsOut = makeZeroColors(kNumLeds);

	// Seed identical m_previousPeak = 100.0f in both visualizers, then clear colors before probing
	visInBand->visualize(baselineFft.data(), baselineFft.size(), colorsIn, kHighSampleRate);
	visOutOfBand->visualize(baselineFft.data(), baselineFft.size(), colorsOut, kHighSampleRate);
	std::fill(colorsIn.begin(), colorsIn.end(), 0);
	std::fill(colorsOut.begin(), colorsOut.end(), 0);

	QVERIFY(visInBand->visualize(inBandFft.data(), inBandFft.size(), colorsIn, kHighSampleRate));
	QVERIFY(visOutOfBand->visualize(outOfBandFft.data(), outOfBandFft.size(), colorsOut, kHighSampleRate));

	int litInBand = 0;
	int litOutOfBand = 0;
	for (int i = 0; i < kHalfLeds; ++i) {
		if (colorsIn[i] != 0)
			++litInBand;
		if (colorsOut[i] != 0)
			++litOutOfBand;
	}

	QCOMPARE(litInBand, 6);
	QCOMPARE(litOutOfBand, 1);
	QVERIFY(litInBand > litOutOfBand);
}

void SoundVisualizerTest::testPrismatikBoundaryBinsAreDisjoint()
{
	constexpr int kNumLeds = 60;
	const QList<bool> prevEnabled = enableLedsForTest(kNumLeds);
	const auto restore = qScopeGuard([&prevEnabled]() { restoreLedStates(prevEnabled); });

	// Test bins well above the sub-bass floor where LEDs span multiple bins each:
	// a single-bin impulse must light at most ONE LED (no boundary double-counting).
	for (const unsigned int sr : { 44100u, 192000u }) {
		const double binHz = static_cast<double>(sr) / (2.0 * static_cast<double>(kFftSize));
		const size_t maxTargetBin = std::min(kFftSize - 1, static_cast<size_t>(std::round(11025.0 / binHz)));
		const size_t binSpanStart = std::max(size_t{20}, maxTargetBin / 6);

		for (size_t probeBin = binSpanStart; probeBin <= maxTargetBin; ++probeBin) {
			auto visualizer = createPrismatikVisualizer();
			QVERIFY(visualizer != nullptr);
			visualizer->clear(kNumLeds);

			std::vector<float> impulse(kFftSize, 0.0f);
			impulse[probeBin] = 1.0f;
			QList<QRgb> colors = makeZeroColors(kNumLeds);
			visualizer->visualize(impulse.data(), impulse.size(), colors, sr);

			int litCount = 0;
			for (int i = 0; i < kNumLeds; ++i) {
				if (colors[i] != qRgb(0, 0, 0))
					++litCount;
			}
			QCOMPARE(litCount, 1);
		}
	}
}

void SoundVisualizerTest::testTwinPeaksClearResetsPeakStateAndSanitizesNonFinite()
{
	constexpr int kNumLeds = 12;
	constexpr int kHalfLeds = kNumLeds / 2;
	const QList<bool> prevEnabled = enableLedsForTest(kNumLeds);
	const auto restore = qScopeGuard([&prevEnabled]() { restoreLedStates(prevEnabled); });

	auto visualizer = createTwinPeaksVisualizer(false, Qt::red, Qt::blue);
	QVERIFY(visualizer != nullptr);

	QList<QRgb> colors = makeZeroColors(kNumLeds);
	std::vector<float> loudFft(kFftSize, 0.0f);
	loudFft[10] = 100.0f;
	QVERIFY(visualizer->visualize(loudFft.data(), loudFft.size(), colors, 44100u));

	// Without clear(), a 1.0f impulse against m_previousPeak=100.0f lights 0 LEDs.
	// Calling clear() must reset m_previousPeak so the 1.0f impulse lights all halfLeds.
	visualizer->clear(kNumLeds);
	std::fill(colors.begin(), colors.end(), 0);
	std::vector<float> quietFft(kFftSize, 0.0f);
	quietFft[10] = 1.0f;
	QVERIFY(visualizer->visualize(quietFft.data(), quietFft.size(), colors, 192000u));
	for (int i = 0; i < kNumLeds; ++i) {
		QVERIFY(colors[i] != QRgb(0));
	}

	// Non-finite and negative FFT entries must be ignored without poisoning m_previousPeak
	visualizer->clear(kNumLeds);
	std::fill(colors.begin(), colors.end(), 0);
	std::vector<float> hostileFft(kFftSize, 0.0f);
	hostileFft[5] = std::numeric_limits<float>::quiet_NaN();
	hostileFft[10] = std::numeric_limits<float>::infinity();
	hostileFft[15] = -std::numeric_limits<float>::infinity();
	hostileFft[20] = -5.0f;
	visualizer->visualize(hostileFft.data(), hostileFft.size(), colors, 44100u);
	for (int i = 0; i < kNumLeds; ++i) {
		QCOMPARE(colors[i], QRgb(0));
	}

	// Normal signal immediately after hostile frame still lights the full strip cleanly
	QVERIFY(visualizer->visualize(quietFft.data(), quietFft.size(), colors, 44100u));
	for (int i = 0; i < kHalfLeds; ++i) {
		QVERIFY(colors[i] != QRgb(0));
	}

	// PrismatikSoundVisualizer must clamp huge finite magnitudes without float->int overflow UB
	// and ignore NaN / Inf bins cleanly.
	{
		auto prismatik = createPrismatikVisualizer();
		QVERIFY(prismatik != nullptr);
		prismatik->clear(kNumLeds);
		std::vector<float> hugeFft(kFftSize, 0.0f);
		hugeFft[10] = 1e30f;
		hugeFft[50] = std::numeric_limits<float>::quiet_NaN();
		hugeFft[100] = std::numeric_limits<float>::infinity();
		QList<QRgb> pColors = makeZeroColors(kNumLeds);
		QVERIFY(prismatik->visualize(hugeFft.data(), hugeFft.size(), pColors, 44100u));
		int brightCount = 0;
		for (QRgb px : pColors) {
			if (px == qRgb(255, 255, 255))
				++brightCount;
			else
				QCOMPARE(px, qRgb(0, 0, 0));
		}
		QCOMPARE(brightCount, 1);
	}

	// Decay step must never push m_previousPeak below currentPeak
	visualizer->clear(kNumLeds);
	std::fill(colors.begin(), colors.end(), 0);
	std::vector<float> tinyPeakA(kFftSize, 0.0f);
	tinyPeakA[10] = 0.002f;
	std::vector<float> tinyPeakB(kFftSize, 0.0f);
	tinyPeakB[10] = 0.0019f;
	QVERIFY(visualizer->visualize(tinyPeakA.data(), tinyPeakA.size(), colors, 44100u));
	std::fill(colors.begin(), colors.end(), 0);
	QVERIFY(visualizer->visualize(tinyPeakB.data(), tinyPeakB.size(), colors, 44100u));
	for (int i = 0; i < kNumLeds; ++i) {
		QVERIFY(colors[i] != QRgb(0));
	}
}

void SoundVisualizerTest::testWindowsSoundManagerPolicy()
{
	using namespace WindowsSoundManagerPolicy;

	// 1. Valid formats (IEEE float, PCM 16/24/32, EXTENSIBLE PCM & Float)
	{
		WaveFormatDescriptor f32{ kWaveFormatIeeeFloat, 2, 32, 8, 0, false, false };
		QCOMPARE(detectSampleFormat(f32), SampleFormat::Float32);

		WaveFormatDescriptor i16{ kWaveFormatPcm, 2, 16, 4, 0, false, false };
		QCOMPARE(detectSampleFormat(i16), SampleFormat::Int16);

		WaveFormatDescriptor i24{ kWaveFormatPcm, 2, 24, 6, 0, false, false };
		QCOMPARE(detectSampleFormat(i24), SampleFormat::Int24);

		WaveFormatDescriptor i32{ kWaveFormatPcm, 6, 32, 24, 0, false, false };
		QCOMPARE(detectSampleFormat(i32), SampleFormat::Int32);

		WaveFormatDescriptor extFloat{ kWaveFormatExtensible, 2, 32, 8, kMinExtensibleCbSize, false, true };
		QCOMPARE(detectSampleFormat(extFloat), SampleFormat::Float32);

		WaveFormatDescriptor extPcm24{ kWaveFormatExtensible, 2, 24, 6, kMinExtensibleCbSize, true, false };
		QCOMPARE(detectSampleFormat(extPcm24), SampleFormat::Int24);

		// Truncated cbSize on EXTENSIBLE must be rejected
		WaveFormatDescriptor extShortCb{ kWaveFormatExtensible, 2, 32, 8, 10, false, true };
		QCOMPARE(detectSampleFormat(extShortCb), SampleFormat::Unknown);
	}

	// 2. Malformed WORD-truncation header: 16385 * 4 = 65540 == 4 (mod 65536) must be REJECTED
	{
		WaveFormatDescriptor truncated{ kWaveFormatIeeeFloat, 16385, 32, 4, 0, false, false };
		QCOMPARE(detectSampleFormat(truncated), SampleFormat::Unknown);

		WaveFormatDescriptor zeroCh{ kWaveFormatIeeeFloat, 0, 32, 0, 0, false, false };
		QCOMPARE(detectSampleFormat(zeroCh), SampleFormat::Unknown);

		WaveFormatDescriptor badBits{ kWaveFormatPcm, 2, 12, 3, 0, false, false };
		QCOMPARE(detectSampleFormat(badBits), SampleFormat::Unknown);
	}

	// 3. DeviceId parsing
	{
		const auto empty = parseWasapiDeviceId(QString());
		QVERIFY(empty.useDefault && empty.isLoopback && empty.recognized);

		const auto defOut = parseWasapiDeviceId(QStringLiteral("  default_output  "));
		QVERIFY(defOut.useDefault && defOut.isLoopback && defOut.recognized);

		const auto defIn = parseWasapiDeviceId(QStringLiteral("default_input"));
		QVERIFY(defIn.useDefault && !defIn.isLoopback && defIn.recognized);

		const auto lb = parseWasapiDeviceId(QStringLiteral("loopback:{0.0.0.0}.{abc}"));
		QVERIFY(!lb.useDefault && lb.isLoopback && lb.recognized);
		QCOMPARE(lb.endpointId, QStringLiteral("{0.0.0.0}.{abc}"));

		const auto inp = parseWasapiDeviceId(QStringLiteral("input:{0.0.1.0}.{def}"));
		QVERIFY(!inp.useDefault && !inp.isLoopback && inp.recognized);
		QCOMPARE(inp.endpointId, QStringLiteral("{0.0.1.0}.{def}"));

		const auto barePrefix = parseWasapiDeviceId(QStringLiteral("loopback:"));
		QVERIFY(barePrefix.useDefault && barePrefix.isLoopback && !barePrefix.recognized);

		const auto unknown = parseWasapiDeviceId(QStringLiteral("garbage_id"));
		QVERIFY(unknown.useDefault && unknown.isLoopback && !unknown.recognized);
	}

	// 4. Error classification and bounded backoff schedule
	{
		QCOMPARE(classifyWasapiError(kAudclntEDeviceInvalidated), ErrorAction::ReopenImmediately);
		QCOMPARE(classifyWasapiError(kAudclntEResourcesInvalidated), ErrorAction::ReopenImmediately);
		QCOMPARE(classifyWasapiError(kAudclntEServiceNotRunning), ErrorAction::ReopenWithBackoff);
		QCOMPARE(classifyWasapiError(kAudclntEDeviceInUse), ErrorAction::ReopenWithBackoff);
		QCOMPARE(classifyWasapiError(kWinErrorNotFoundHr), ErrorAction::ReopenWithBackoff);

		QCOMPARE(reopenBackoffMs(0), 0u);
		QCOMPARE(reopenBackoffMs(1), 100u);
		QCOMPARE(reopenBackoffMs(2), 250u);
		QCOMPARE(reopenBackoffMs(3), 500u);
		QCOMPARE(reopenBackoffMs(4), 1000u);
		QCOMPARE(reopenBackoffMs(5), 2000u);
		QCOMPARE(reopenBackoffMs(50), 2000u);

		QVERIFY(!shouldResetFailureCount(0u));
		QVERIFY(!shouldResetFailureCount(kHealthyStreamResetMs - 1u));
		QVERIFY(shouldResetFailureCount(kHealthyStreamResetMs));
		QVERIFY(shouldResetFailureCount(kHealthyStreamResetMs + 5000u));
	}
}

#if defined(PULSEAUDIO_SUPPORT) || defined(WASAPI_SOUND_SUPPORT)
namespace {

class TestSoundManager : public SoundManagerBase
{
public:
	explicit TestSoundManager(bool stableId, QObject* parent = nullptr)
		: SoundManagerBase(parent)
		, m_stableId(stableId)
	{
	}

	~TestSoundManager() override = default;

	bool m_stableId{ false };
	QString m_failDeviceId;
	int m_failDeviceIndex{ -999 };
	int m_startTrueCalls{ 0 };
	int m_startFalseCalls{ 0 };
	QList<SoundManagerDeviceInfo> m_stubDevices;

	void start(bool isEnabled) override
	{
		m_isRequested = isEnabled;
		if (m_isEnabled == isEnabled)
			return;
		m_isEnabled = isEnabled;
		if (isEnabled) {
			++m_startTrueCalls;
			const bool shouldFail = m_stableId
				? (!m_failDeviceId.isEmpty() && m_deviceId == m_failDeviceId)
				: (m_device == m_failDeviceIndex);
			if (shouldFail) {
				m_isEnabled = false;
				return;
			}
			if (m_visualizer)
				m_visualizer->start();
		} else {
			++m_startFalseCalls;
			if (m_visualizer)
				m_visualizer->stop();
		}
	}

	bool isEnabledForTest() const { return m_isEnabled; }
	bool isRequestedForTest() const { return m_isRequested; }
	QList<QRgb>& colorsForTest() { return m_colors; }

protected:
	bool init() override { m_isInited = true; return true; }
	bool usesStableDeviceId() const override { return m_stableId; }
	void populateDeviceList(QList<SoundManagerDeviceInfo>& devices, int& recommended) override
	{
		devices = m_stubDevices;
		recommended = SoundManagerDeviceInfo::DefaultOutputId;
	}
};

} // namespace

void SoundVisualizerTest::testSoundManagerBaseRecoveryAndForceColorUpdate()
{
	constexpr int kNumLeds = 12;
	const QList<bool> prevEnabled = enableLedsForTest(kNumLeds);
	const auto restore = qScopeGuard([&prevEnabled]() { restoreLedStates(prevEnabled); });

	// 1. Stable-ID mode (Windows WASAPI): failed start(true) on default_input still recovers on switch back
	{
		TestSoundManager mgr(true);
		mgr.m_failDeviceId = SoundManagerDeviceInfo::defaultInputKey();
		mgr.setDeviceId(SoundManagerDeviceInfo::defaultOutputKey());
		mgr.start(true);
		QVERIFY(mgr.isEnabledForTest());
		QVERIFY(mgr.isRequestedForTest());

		mgr.setDeviceId(SoundManagerDeviceInfo::defaultInputKey());
		QVERIFY(!mgr.isEnabledForTest());
		QVERIFY(mgr.isRequestedForTest());

		mgr.setDeviceId(SoundManagerDeviceInfo::defaultOutputKey());
		QVERIFY(mgr.isEnabledForTest());
		QVERIFY(mgr.isRequestedForTest());

		// Explicit start(false) while failed clears m_isRequested so later device change does NOT restart
		mgr.setDeviceId(SoundManagerDeviceInfo::defaultInputKey());
		QVERIFY(!mgr.isEnabledForTest());
		mgr.start(false);
		QVERIFY(!mgr.isRequestedForTest());
		mgr.setDeviceId(SoundManagerDeviceInfo::defaultOutputKey());
		QVERIFY(!mgr.isEnabledForTest());
	}

	// 2. Index mode (PulseAudio/macOS): same recovery across failed device index
	{
		TestSoundManager mgr(false);
		mgr.m_failDeviceIndex = SoundManagerDeviceInfo::DefaultInputId;
		mgr.setDevice(SoundManagerDeviceInfo::DefaultOutputId);
		mgr.start(true);
		QVERIFY(mgr.isEnabledForTest());

		mgr.setDevice(SoundManagerDeviceInfo::DefaultInputId);
		QVERIFY(!mgr.isEnabledForTest());
		QVERIFY(mgr.isRequestedForTest());

		mgr.setDevice(SoundManagerDeviceInfo::DefaultOutputId);
		QVERIFY(mgr.isEnabledForTest());
		// Deliberately leave mgr.isEnabledForTest() == true to verify ~SoundManagerBase() does not assert!
	}

	// 3. setVisualizer() forces one updateLedsColors emission during silence even when SendDataOnlyIfColorsChanged is true
	{
		TestSoundManager mgr(true);
		mgr.setNumberOfLeds(kNumLeds);
		mgr.setSendDataOnlyIfColorsChanged(true);
		mgr.setVisualizer(0);
		std::fill(mgr.colorsForTest().begin(), mgr.colorsForTest().end(), qRgb(255, 0, 0));

		QList<QList<QRgb>> emittedFrames;
		QObject::connect(&mgr, &SoundManagerBase::updateLedsColors, &mgr, [&emittedFrames](const QList<QRgb>& c) {
			emittedFrames.append(c);
		});

		// Switch to Twin Peaks during silence (m_fft is all zeros)
		mgr.setVisualizer(1);
		mgr.updateColors();
		QCOMPARE(emittedFrames.size(), 1);
		for (QRgb px : emittedFrames.first())
			QCOMPARE(px, QRgb(0));

		// Subsequent silent update must be suppressed while SendDataOnlyIfColorsChanged is enabled
		mgr.updateColors();
		QCOMPARE(emittedFrames.size(), 1);

		// setSampleRate() resets Twin Peaks peak state via clear()
		mgr.setMinColor(Qt::red);
		mgr.setMaxColor(Qt::blue);
		mgr.setLiquidMode(false);
		mgr.fft()[10] = 100.0f;
		mgr.updateColors();
		mgr.setSampleRate(192000u);
		std::fill(mgr.colorsForTest().begin(), mgr.colorsForTest().end(), QRgb(0));
		mgr.fft()[10] = 1.0f;
		mgr.updateColors();
		for (QRgb px : mgr.colorsForTest())
			QVERIFY(px != QRgb(0));
	}

	// 4. requestDeviceList() groups Default -> Loopback -> Input and naturally sorts numeric suffixes
	{
		TestSoundManager mgr(true);
		mgr.m_stubDevices = {
			SoundManagerDeviceInfo(QStringLiteral("Mic 10"), 10, SoundManagerDeviceInfo::Input),
			SoundManagerDeviceInfo(QStringLiteral("Speakers 10 (loopback)"), 20, SoundManagerDeviceInfo::Loopback),
			SoundManagerDeviceInfo(QStringLiteral("Default output (loopback)"), SoundManagerDeviceInfo::DefaultOutputId, SoundManagerDeviceInfo::Default),
			SoundManagerDeviceInfo(QStringLiteral("Default input"), SoundManagerDeviceInfo::DefaultInputId, SoundManagerDeviceInfo::Default),
			SoundManagerDeviceInfo(QStringLiteral("Mic 2"), 2, SoundManagerDeviceInfo::Input),
			SoundManagerDeviceInfo(QStringLiteral("Speakers 2 (loopback)"), 19, SoundManagerDeviceInfo::Loopback),
		};
		QList<SoundManagerDeviceInfo> sorted;
		QObject::connect(&mgr, &SoundManagerBase::deviceList, &mgr, [&sorted](const QList<SoundManagerDeviceInfo>& list, int) {
			sorted = list;
		});
		mgr.requestDeviceList();
		QCOMPARE(sorted.size(), 6);
		QCOMPARE(sorted[0].id, SoundManagerDeviceInfo::DefaultOutputId);
		QCOMPARE(sorted[1].id, SoundManagerDeviceInfo::DefaultInputId);
		QCOMPARE(sorted[2].name, QStringLiteral("Speakers 2 (loopback)"));
		QCOMPARE(sorted[3].name, QStringLiteral("Speakers 10 (loopback)"));
		QCOMPARE(sorted[4].name, QStringLiteral("Mic 2"));
		QCOMPARE(sorted[5].name, QStringLiteral("Mic 10"));
	}
}
#endif

void SoundVisualizerTest::testMacOSSoundManagerPolicy()
{
	using namespace MacOSSoundManagerPolicy;

	// 1. sanitizeSampleRate handles valid, fractional, non-positive, non-finite, and huge Float64 values
	QCOMPARE(sanitizeSampleRate(44100.0), 44100u);
	QCOMPARE(sanitizeSampleRate(48000.0), 48000u);
	QCOMPARE(sanitizeSampleRate(192000.0), 192000u);
	QCOMPARE(sanitizeSampleRate(44099.6), 44100u);
	QCOMPARE(sanitizeSampleRate(0.4), 1u);
	QCOMPARE(sanitizeSampleRate(1000000.0), 1000000u);
	QCOMPARE(sanitizeSampleRate(1000000.6), kDefaultSampleRateHz);
	QCOMPARE(sanitizeSampleRate(0.0), kDefaultSampleRateHz);
	QCOMPARE(sanitizeSampleRate(-48000.0), kDefaultSampleRateHz);
	QCOMPARE(sanitizeSampleRate(std::numeric_limits<double>::quiet_NaN()), kDefaultSampleRateHz);
	QCOMPARE(sanitizeSampleRate(std::numeric_limits<double>::infinity()), kDefaultSampleRateHz);
	QCOMPARE(sanitizeSampleRate(-std::numeric_limits<double>::infinity()), kDefaultSampleRateHz);
	QCOMPARE(sanitizeSampleRate(1e20), kDefaultSampleRateHz);

	// 2. scoreAudioFormat prioritizes 16-bit 44.1 kHz LPCM audio and rejects unsupported encodings
	QCOMPARE(scoreAudioFormat(false, true, true, false, 16u, 44100.0), size_t(0));
	QCOMPARE(scoreAudioFormat(true, false, true, false, 16u, 44100.0), size_t(0));
	QCOMPARE(scoreAudioFormat(true, true, true, false, 8u, 44100.0), size_t(0));
	QCOMPARE(scoreAudioFormat(true, true, false, false, 16u, 44100.0), size_t(0));
	QCOMPARE(scoreAudioFormat(true, true, true, false, 64u, 44100.0), size_t(0));
	QCOMPARE(scoreAudioFormat(true, true, false, true, 16u, 44100.0), size_t(0));
	QCOMPARE(scoreAudioFormat(true, true, true, false, 24u, 32000.0), size_t(2));
	QCOMPARE(scoreAudioFormat(true, true, true, false, 32u, 96000.0), size_t(1));
	QCOMPARE(scoreAudioFormat(true, true, false, true, 64u, 44100.0), size_t(4));
	QCOMPARE(scoreAudioFormat(true, true, true, false, 16u, 44100.0), size_t(6));
	QCOMPARE(scoreAudioFormat(true, true, false, true, 32u, 48000.0), size_t(2));
	QVERIFY(scoreAudioFormat(true, true, true, false, 16u, 44100.0) > scoreAudioFormat(true, true, false, true, 32u, 48000.0));

	// 3. validateAudioBufferLayout validates bounds, alignment, CoreAudio planar bytesPerFrame, and overflows
	{
		AudioBufferLayout layout;
		// Mono 16-bit, 512 samples = 1024 bytes
		QVERIFY(validateAudioBufferLayout(1024, 512, 16, 1, 2, true, false, layout));
		QCOMPARE(layout.bytesPerSample, size_t(2));
		QCOMPARE(layout.stride, size_t(1));
		QCOMPARE(layout.hasRightChannel, false);

		// Interleaved stereo 32-bit float, 256 samples = 2048 bytes
		QVERIFY(validateAudioBufferLayout(2048, 256, 32, 2, 8, true, false, layout));
		QCOMPARE(layout.bytesPerSample, size_t(4));
		QCOMPARE(layout.stride, size_t(2));
		QCOMPARE(layout.hasRightChannel, true);
		QCOMPARE(layout.rightChannelOffset, size_t(4));

		// Non-interleaved stereo 16-bit, 256 samples = 1024 bytes (512 per channel)
		QVERIFY(validateAudioBufferLayout(1024, 256, 16, 2, 2, true, true, layout));
		QCOMPARE(layout.bytesPerSample, size_t(2));
		QCOMPARE(layout.stride, size_t(1));
		QCOMPARE(layout.hasRightChannel, true);
		QCOMPARE(layout.rightChannelOffset, size_t(512));

		// Unpacked non-interleaved stereo 16-bit: CoreAudio sets bytesPerFrame = bytesPerSample (2, not 4)
		QVERIFY(validateAudioBufferLayout(1024, 256, 16, 2, 2, false, true, layout));
		QCOMPARE(layout.rightChannelOffset, size_t(512));

		// Unpacked interleaved stereo 16-bit: bytesPerFrame = bytesPerSample * channels (4)
		QVERIFY(validateAudioBufferLayout(1024, 256, 16, 2, 4, false, false, layout));
		QCOMPARE(layout.stride, size_t(2));

		// Rejected: misaligned non-interleaved channel size, unpacked mismatched bytesPerFrame, zero channels/BPC, truncated buffer, overflow
		QVERIFY(!validateAudioBufferLayout(1026, 256, 16, 2, 2, true, true, layout));
		QVERIFY(!validateAudioBufferLayout(1025, 256, 16, 2, 2, true, true, layout));
		QVERIFY(!validateAudioBufferLayout(1024, 256, 16, 2, 3, false, false, layout));
		QVERIFY(!validateAudioBufferLayout(1024, 256, 16, 2, 4, false, true, layout));
		QVERIFY(!validateAudioBufferLayout(1024, 256, 16, 0, 2, true, false, layout));
		QVERIFY(!validateAudioBufferLayout(1024, 256, 0, 2, 4, true, false, layout));
		QVERIFY(!validateAudioBufferLayout(1023, 256, 16, 2, 4, true, false, layout));
		QVERIFY(!validateAudioBufferLayout(1024, std::numeric_limits<size_t>::max(), 16, 2, 4, true, false, layout));
	}

	// 4. selectDeviceIndex handles DefaultInputId, legacy DefaultOutputId, and fallbacks
	{
		const std::vector<bool> compat = { false, true, true };
		// Default input (-2) and legacy default output (-1) select default device without fallback warning
		const auto defIn = selectDeviceIndex(kDefaultInputId, 2, compat);
		QCOMPARE(defIn.selectedIndex, 2);
		QCOMPARE(defIn.usedFallback, false);
		QCOMPARE(defIn.outOfRange, false);

		const auto legacyDefOut = selectDeviceIndex(kDefaultOutputId, 2, compat);
		QCOMPARE(legacyDefOut.selectedIndex, 2);
		QCOMPARE(legacyDefOut.usedFallback, false);
		QCOMPARE(legacyDefOut.outOfRange, false);

		// Valid compatible index
		const auto exact = selectDeviceIndex(1, 2, compat);
		QCOMPARE(exact.selectedIndex, 1);
		QCOMPARE(exact.usedFallback, false);

		// Incompatible saved index falls back to default
		const auto incompat = selectDeviceIndex(0, 2, compat);
		QCOMPARE(incompat.selectedIndex, 2);
		QCOMPARE(incompat.incompatibleSelected, true);
		QCOMPARE(incompat.usedFallback, true);

		// Out-of-range saved index (positive and negative < -2) falls back to default
		const auto oor = selectDeviceIndex(99, 2, compat);
		QCOMPARE(oor.selectedIndex, 2);
		QCOMPARE(oor.outOfRange, true);
		QCOMPARE(oor.usedFallback, true);

		const auto oorNeg = selectDeviceIndex(-3, 2, compat);
		QCOMPARE(oorNeg.selectedIndex, 2);
		QCOMPARE(oorNeg.outOfRange, true);
		QCOMPARE(oorNeg.usedFallback, true);

		// Incompatible default falls back to first compatible device
		const auto firstCompat = selectDeviceIndex(kDefaultInputId, 0, compat);
		QCOMPARE(firstCompat.selectedIndex, 1);

		// No compatible devices
		const auto none = selectDeviceIndex(kDefaultInputId, 0, { false, false });
		QCOMPARE(none.selectedIndex, -1);
	}

	// 5. decidePostAuthorizationAction uses live m_isRequested
	{
		const auto grantedStart = decidePostAuthorizationAction(true, true);
		QVERIFY(grantedStart.shouldInit && grantedStart.shouldRequestDeviceList && grantedStart.shouldStart);
		QVERIFY(!grantedStart.shouldClearEnabled);

		const auto grantedNoStart = decidePostAuthorizationAction(true, false);
		QVERIFY(grantedNoStart.shouldInit && grantedNoStart.shouldRequestDeviceList && !grantedNoStart.shouldStart);
		QVERIFY(!grantedNoStart.shouldClearEnabled);

		const auto deniedRequested = decidePostAuthorizationAction(false, true);
		QVERIFY(!deniedRequested.shouldInit && !deniedRequested.shouldRequestDeviceList && !deniedRequested.shouldStart);
		QVERIFY(deniedRequested.shouldClearEnabled);

		const auto deniedIdle = decidePostAuthorizationAction(false, false);
		QVERIFY(!deniedIdle.shouldInit && !deniedIdle.shouldRequestDeviceList && !deniedIdle.shouldStart);
		QVERIFY(deniedIdle.shouldClearEnabled);
	}

	// 6. SharedCaptureState staging isolation, sanitization, generation/alive defaults & transitions, and thread stress
	{
		auto state = std::make_shared<SharedCaptureState>(kFftSize);
		QCOMPARE(state->alive.load(), true);
		QCOMPARE(state->generation.load(), uint64_t(0));
		const uint64_t gen1 = state->generation.fetch_add(1) + 1;
		QCOMPARE(gen1, uint64_t(1));
		state->alive.store(false);
		QCOMPARE(state->alive.load(), false);
		state->alive.store(true);
		std::vector<float> noisy(kFftSize, 0.5f);
		noisy[0] = std::numeric_limits<float>::quiet_NaN();
		noisy[1] = std::numeric_limits<float>::infinity();
		noisy[2] = -std::numeric_limits<float>::infinity();
		noisy[3] = -2.0f;

		std::vector<float> consumer(kFftSize, 9.0f);
		unsigned int rate = 0;
		// Before publishFft, consumeFft reports hasStagedSampleRate == false
		QVERIFY(!state->consumeFft(consumer.data(), kFftSize, rate));
		QCOMPARE(consumer[4], 0.0f);

		state->publishFft(noisy.data(), kFftSize, 48000u);
		// Publishing does not mutate consumer buffer directly
		QCOMPARE(consumer[4], 0.0f);
		QVERIFY(state->consumeFft(consumer.data(), kFftSize, rate));
		QCOMPARE(rate, 48000u);
		QCOMPARE(consumer[0], 0.0f);
		QCOMPARE(consumer[1], 0.0f);
		QCOMPARE(consumer[2], 0.0f);
		QCOMPARE(consumer[3], 0.0f);
		QCOMPARE(consumer[4], 0.5f);

		state->clearFft();
		QVERIFY(!state->consumeFft(consumer.data(), kFftSize, rate));
		QCOMPARE(rate, kDefaultSampleRateHz);
		QCOMPARE(consumer[4], 0.0f);

		// frameUpdatePending coalesces until cleared
		QCOMPARE(state->frameUpdatePending.exchange(true), false);
		QCOMPARE(state->frameUpdatePending.exchange(true), true);
		state->frameUpdatePending.store(false);
		QCOMPARE(state->frameUpdatePending.exchange(true), false);

		// Concurrent producer/consumer stress test under ASan/UBSan
		std::atomic<bool> producerDone{ false };
		std::atomic<bool> stopProducer{ false };
		std::unique_ptr<QThread> producer(QThread::create([&]() {
			const auto markDone = qScopeGuard([&]() { producerDone.store(true, std::memory_order_release); });
			std::vector<float> frame(kFftSize, 0.25f);
			for (int i = 0; i < 200 && !stopProducer.load(std::memory_order_relaxed); ++i) {
				frame[0] = (i % 10 == 0) ? std::numeric_limits<float>::quiet_NaN() : static_cast<float>(i % 7);
				state->publishFft(frame.data(), kFftSize, (i % 2 == 0) ? 44100u : 96000u);
				if (i % 25 == 0)
					state->clearFft();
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
			unsigned int r = 0;
			state->consumeFft(consumer.data(), kFftSize, r);
			for (float v : consumer)
				QVERIFY(std::isfinite(v) && v >= 0.0f);
		}
		const bool timedOut = !producerDone.load(std::memory_order_acquire);
		stopProducer.store(true, std::memory_order_relaxed);
		QVERIFY(producer->wait(15000));
		QVERIFY2(!timedOut, "SharedCaptureState producer timed out");
	}
}
