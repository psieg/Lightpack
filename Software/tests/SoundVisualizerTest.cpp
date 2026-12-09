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
#include <QScopeGuard>
#include <QTemporaryDir>
#include <algorithm>
#include <memory>
#include <vector>

#include "../src/Settings.hpp"
#include "../src/SoundVisualizer.hpp"

using namespace SettingsScope;

namespace {

constexpr size_t kFftSize = 1024;
constexpr size_t kPeakBin = 100;
constexpr int kMaxFadeFrames = 120;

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

std::unique_ptr<SoundVisualizerBase> createTwinPeaksVisualizer(bool liquidMode,
	const QColor &minColor = Qt::red,
	const QColor &maxColor = Qt::blue)
{
	std::unique_ptr<SoundVisualizerBase> visualizer(SoundVisualizerBase::createWithID(1));
	if (visualizer) {
		visualizer->setMinColor(minColor);
		visualizer->setMaxColor(maxColor);
		visualizer->setLiquidMode(liquidMode);
	}
	return visualizer;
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
	QList<QRgb> colors(kNumLeds, 0);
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

	QList<QRgb> colors(kNumLeds, 0);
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

	QList<QRgb> colors(kNumLeds, 0);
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

	QList<QRgb> colors(kNumLeds, 0);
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
	visualizer->start();

	const QRgb staleGreen = qRgb(0, 255, 0);
	QList<QRgb> colors(kNumLeds, 0);
	colors[6] = staleGreen;

	std::vector<float> loudFft(kFftSize, 0.0f);
	loudFft[kPeakBin] = 1.0f;

	QVERIFY(visualizer->visualize(loudFft.data(), loudFft.size(), colors));
	QVERIFY(colors[6] != staleGreen);
	QVERIFY(colors[6] != QRgb(0));
	QVERIFY(QColor(colors[6]).isValid());

	const std::vector<float> silence(kFftSize, 0.0f);
	fadeOutOnSilence(*visualizer, silence, colors);
	for (int i = 0; i < kNumLeds; ++i) {
		QCOMPARE(colors[i], QRgb(0));
	}
}
