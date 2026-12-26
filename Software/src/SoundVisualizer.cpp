/*
 * SoundVisualizer.cpp
 *
 *	Created on: 11.12.2011
 *		Project: Lightpack
 *
 *	Copyright (c) 2011 Mike Shatohin, mikeshatohin [at] gmail.com
 *
 *	Lightpack a USB content-driving ambient lighting system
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

#include <QTime>
#include "Settings.hpp"
#include "SoundVisualizer.hpp"
#include <algorithm>
#include <cmath>

/*
	_OBJ_NAME_	: class name prefix
	_LABEL_		: name string to be displayed
	_BODY_		: class declaration body
*/
#define DECLARE_VISUALIZER(_OBJ_NAME_,_LABEL_,_BODY_) \
class _OBJ_NAME_ ## SoundVisualizer : public SoundVisualizerBase \
{\
public:\
_OBJ_NAME_ ## SoundVisualizer() = default;\
~_OBJ_NAME_ ## SoundVisualizer() = default;\
\
static const char* name() { return _LABEL_; };\
static SoundVisualizerBase* create() { return new _OBJ_NAME_ ## SoundVisualizer(); };\
\
using SoundVisualizerBase::visualize;\
bool visualize(const float* const fftData, const size_t fftSize, QList<QRgb>& colors, unsigned int sampleRate) override;\
_BODY_\
};\
struct _OBJ_NAME_ ## Register {\
_OBJ_NAME_ ## Register(){\
	visualizerMap.insert(vizID, SoundManagerVisualizerInfo(_OBJ_NAME_ ## SoundVisualizer::name(), _OBJ_NAME_ ## SoundVisualizer::create, vizID));\
	++vizID;\
}\
};\
_OBJ_NAME_ ## Register _OBJ_NAME_ ## Reg;

using namespace SettingsScope;

namespace {
	static QMap<int, SoundManagerVisualizerInfo> visualizerMap;
	static int vizID = 0;
}

SoundVisualizerBase* SoundVisualizerBase::createWithID(const int id)
{
	QMap<int, SoundManagerVisualizerInfo>::const_iterator i = visualizerMap.constFind(id);
	if (i != visualizerMap.cend())
		return i.value().factory();
	qWarning() << Q_FUNC_INFO << "failed to find visualizer ID: " << id;
	return nullptr;
}

void SoundVisualizerBase::populateNameList(QList<SoundManagerVisualizerInfo>& list, int& recommended)
{
	list = visualizerMap.values();

	if (list.size() > 0)
		recommended = list[0].id;
}

#pragma region Prismatik
DECLARE_VISUALIZER(Prismatik, "Prismatik (default)",
public:
	void clear(const int numberOfLeds) override;
private:
	QList<int> m_peaks;
	const int SpecHeight = 1000;
);

bool PrismatikSoundVisualizer::visualize(const float* const fftData, const size_t fftSize, QList<QRgb>& colors, unsigned int sampleRate)
{
	if (!fftData || fftSize < 2 || colors.isEmpty())
		return false;

	while (m_peaks.size() < colors.size())
		m_peaks << 0;

	const unsigned int effectiveRate = (sampleRate > 0) ? sampleRate : kDefaultSampleRateHz;
	const size_t maxBin = fftSize - 1; // valid non-DC bins are [1 .. maxBin]
	const double binHz = static_cast<double>(effectiveRate) / (2.0 * static_cast<double>(fftSize));
	// Preserve the original 44.1 kHz / 2048-point FFT upper bound (bin 512 = 11025 Hz),
	// clamped to [1, maxBin] so high sample rates (96/192/384 kHz) stay in the audible
	// band instead of mapping upper LEDs to ultrasonic silence, while low sample rates
	// span up to Nyquist.
	constexpr double kTargetMaxFreqHz = 11025.0;
	const double rawMaxTargetBin = std::round(kTargetMaxFreqHz / binHz);
	const size_t maxTargetBin = static_cast<size_t>(
		std::clamp(rawMaxTargetBin, 1.0, static_cast<double>(maxBin)));
	const double binSpan = static_cast<double>(maxTargetBin) + 1.0; // continuous range [1.0, maxTargetBin + 1.0)
	const double ledCount = static_cast<double>(colors.size());

	bool changed = false;
	for (int i = 0; i < colors.size(); i++)
	{
		const double lo = std::pow(binSpan, static_cast<double>(i) / ledCount);
		const double hi = (i + 1 < colors.size())
			? std::pow(binSpan, static_cast<double>(i + 1) / ledCount)
			: binSpan;
		const size_t b0 = std::clamp(static_cast<size_t>(std::floor(lo)), size_t{1}, maxTargetBin);
		const size_t b1Raw = static_cast<size_t>(std::floor(hi));
		const size_t b1 = std::clamp(b1Raw > 1 ? b1Raw - 1 : size_t{1}, b0, maxTargetBin);

		float peak = 0;
		for (size_t bin = b0; bin <= b1; ++bin)
			if (std::isfinite(fftData[bin]) && peak < fftData[bin]) peak = fftData[bin];
		const double scaled = std::sqrt(static_cast<double>(peak)) * /* 3 * */ static_cast<double>(SpecHeight) - 4.0; // scale it (sqrt to make low values more visible)
		int val = static_cast<int>(std::clamp(scaled, 0.0, static_cast<double>(SpecHeight))); // cap it

		if (m_frames % 5 == 0) m_peaks[i] -= 1;
		if (m_peaks[i] < 0) m_peaks[i] = 0;
		if (val > m_peaks[i]) m_peaks[i] = val;
		if (m_peaks[i] > 0 && val < m_peaks[i] - 5)
			val = (val * SpecHeight) / m_peaks[i]; // scale val according to peak

		QRgb color = 0;
		if (Settings::isLedEnabled(i)) {
			QColor from = m_isLiquidMode ? QColor(0, 0, 0) : m_minColor;
			QColor to = m_isLiquidMode ? m_generator.current() : m_maxColor;
			interpolateColor(color, from, to, val, SpecHeight);
		}

		changed = changed || (colors[i] != color);
		colors[i] = color;
	}
	m_frames++;
	return changed;
}

void PrismatikSoundVisualizer::clear(const int numberOfLeds) {
	m_peaks.clear();
	for (int i = 0; i < numberOfLeds; ++i)
		m_peaks << 0;
}
#pragma endregion Prismatik



#pragma region TwinPeaks
DECLARE_VISUALIZER(TwinPeaks, "Twin Peaks",
public:
	void clear(const int numberOfLeds) override;
private:
	float m_previousPeak{ 0.0f };
	unsigned int m_prevThresholdLed{ 0 };
	double m_speedCoef = 1.0;
	const uint8_t FadeOutSpeed = 12;
);

void TwinPeaksSoundVisualizer::clear(const int /*numberOfLeds*/)
{
	m_previousPeak = 0.0f;
	m_prevThresholdLed = 0;
	m_speedCoef = 1.0;
}

bool TwinPeaksSoundVisualizer::visualize(const float* const fftData, const size_t fftSize, QList<QRgb>& colors, unsigned int sampleRate)
{
	if (!fftData || fftSize == 0 || colors.isEmpty())
		return false;

	bool changed = false;
	const unsigned int halfLeds = static_cast<unsigned int>((colors.size() + 1) / 2);

	// most sensitive Hz range for humans (2 kHz - 5 kHz)
	const unsigned int effectiveRate = (sampleRate > 0) ? sampleRate : kDefaultSampleRateHz;
	const double binHz = static_cast<double>(effectiveRate) / (2.0 * static_cast<double>(fftSize));
	const double maxBinIndex = static_cast<double>(fftSize);
	const size_t optimalHzMin = static_cast<size_t>(std::clamp(std::floor(1950.0 / binHz), 0.0, maxBinIndex)); // ~2kHz
	const size_t optimalHzMax = static_cast<size_t>(std::clamp(std::floor(5050.0 / binHz), 0.0, maxBinIndex)); // ~5kHz

	float currentPeak = 0.0f;
	for (size_t i = 0; i < fftSize; ++i) {
		float mag = fftData[i];
		if (!std::isfinite(mag) || mag <= 0.0f)
			continue;
		if (i > optimalHzMin && i < optimalHzMax)// amplify sensitive range
			mag *= 6.0f;
		currentPeak += mag;
	}
	if (!std::isfinite(currentPeak))
		currentPeak = 0.0f;

	if (m_previousPeak < currentPeak)
		m_previousPeak = currentPeak;
	else
		m_previousPeak = std::max(currentPeak, m_previousPeak - (fftSize * 0.000005f)); // lower the stale peak without decaying below currentPeak

	const unsigned int thresholdLed = (m_previousPeak > 0.0f)
		? std::min(halfLeds, static_cast<unsigned int>(halfLeds * (currentPeak / m_previousPeak)))
		: 0u;

	// if leds move a lot with x% amplitude, increase fade speed
	if (std::abs(static_cast<int>(thresholdLed) - static_cast<int>(m_prevThresholdLed)) > halfLeds * 0.2)
		m_speedCoef = std::min(10.0, m_speedCoef + 2.0);
	else // reset on slow down
		m_speedCoef = 1.0;// std::max(1.0, speedCoef - 2.0);

	for (unsigned int idxA = 0; idxA < halfLeds; ++idxA) {
		const unsigned int idxB = static_cast<unsigned int>(colors.size() - 1) - idxA;
		QRgb color = 0;
		if (idxA < thresholdLed) {
			QColor from = m_isLiquidMode ? m_generator.current() : m_minColor;
			QColor to = m_isLiquidMode ? from : m_maxColor;
			if (m_isLiquidMode) {
				const int fromHue = from.hslHue();
				const int toHue = (fromHue >= 0) ? (fromHue + 180) % 360 : -1;
				from.setHsl(fromHue, from.hslSaturation(), 120);
				to.setHsl(toHue, to.hslSaturation(), 120);
			}
			interpolateColor(color, from, to, idxA, halfLeds);
		}
		else if (FadeOutSpeed > 0 && (colors[idxA] > 0 || colors[idxB] > 0)) { // fade out old peaks
			QColor oldColor(std::max(colors[idxA], colors[idxB])); // both colors are either the same or one is 0, so max() is good enough here
			const double denomIdx = (idxA > 0) ? static_cast<double>(idxA) : 1.0;
			const int luminosity = static_cast<int>(std::min(std::max(oldColor.lightness() - FadeOutSpeed * ((thresholdLed > 0 ? thresholdLed : 1) / denomIdx)* m_speedCoef, 0.0), 255.0));
			if (luminosity > 0) {
				oldColor.setHsl(oldColor.hslHue(), oldColor.hslSaturation(), luminosity);
				color = oldColor.rgb();
			}
		}

		// peak A
		QRgb colorA = Settings::isLedEnabled(idxA) ? color : 0;
		changed = changed || (colors[idxA] != colorA);
		colors[idxA] = colorA;

		// peak B (skip duplicate write on the center LED for odd LED counts)
		if (idxB != idxA) {
			QRgb colorB = Settings::isLedEnabled(idxB) ? color : 0;
			changed = changed || (colors[idxB] != colorB);
			colors[idxB] = colorB;
		}
	}
	if (currentPeak == 0.0f) // reset peak on silence
		m_previousPeak = currentPeak;

	m_prevThresholdLed = thresholdLed;
	return changed;
}
#pragma endregion TwinPeaks
