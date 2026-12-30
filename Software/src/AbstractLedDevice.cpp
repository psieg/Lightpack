/*
 * AbstractLedDevice.cpp
 *
 *	Created on: 05.02.2013
 *		Project: Prismatik
 *
 *	Copyright (c) 2013 Timur Sattarov, tim.helloworld [at] gmail.com
 *
 *	Lightpack is an open-source, USB content-driving ambient lighting
 *	hardware.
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

#include "AbstractLedDevice.hpp"
#include "colorspace_types.h"
#include "PrismatikMath.hpp"
#include "Settings.hpp"

void AbstractLedDevice::ack(bool ok) {
	if (m_batchDepth > 0) {
		m_batchOk = m_batchOk && ok;
		return;
	}
	emit commandCompleted(ok);
}

void AbstractLedDevice::setUsbPowerLedDisabled(bool isDisabled) {
	Q_UNUSED(isDisabled);
	ack(true);
}

void AbstractLedDevice::setGamma(double value, bool updateColors) {
	m_gamma = value;
	if (updateColors)
		setColors(m_colorsSaved);
	else
		ack(true);
}

void AbstractLedDevice::setBrightness(int value, bool updateColors) {
	m_brightness = value;
	if (updateColors)
		setColors(m_colorsSaved);
	else
		ack(true);
}

void AbstractLedDevice::setBrightnessCap(int value, bool updateColors) {
	m_brightnessCap = value;
	if (updateColors)
		setColors(m_colorsSaved);
	else
		ack(true);
}

void AbstractLedDevice::setDitheringEnabled(bool value, bool updateColors) {
	m_isDitheringEnabled = value;
	if (updateColors)
		setColors(m_colorsSaved);
	else
		ack(true);
}

void AbstractLedDevice::setLedMilliAmps(const int value, const bool updateColors) {
	m_ledMilliAmps = value;
	if (updateColors)
		setColors(m_colorsSaved);
	else
		ack(true);
}

void AbstractLedDevice::setPowerSupplyAmps(const double value, const bool updateColors) {
	m_powerSupplyAmps = value;
	if (updateColors)
		setColors(m_colorsSaved);
	else
		ack(true);
}

void AbstractLedDevice::setLuminosityThreshold(int value, bool updateColors) {
	m_luminosityThreshold = value;
	if (updateColors)
		setColors(m_colorsSaved);
	else
		ack(true);
}

void AbstractLedDevice::setMinimumLuminosityThresholdEnabled(bool value, bool updateColors) {
	m_isMinimumLuminosityEnabled = value;
	if (updateColors)
		setColors(m_colorsSaved);
	else
		ack(true);
}

void AbstractLedDevice::updateWBAdjustments() {
	updateWBAdjustments(SettingsScope::Settings::getLedCoefs());
}

void AbstractLedDevice::updateWBAdjustments(const QList<WBAdjustment> &coefs, bool updateColors) {
	m_wbAdjustments.clear();
	m_wbAdjustments.append(coefs);
	if (updateColors)
		setColors(m_colorsSaved);
	else
		ack(true);
}

void AbstractLedDevice::updateLedEnabled() {
	updateLedEnabled(SettingsScope::Settings::getLedEnabled());
}

void AbstractLedDevice::updateLedEnabled(const QList<bool> &enabled, bool updateColors) {
	m_ledEnabled = enabled;
	if (updateColors)
		setColors(m_colorsSaved);
	else
		ack(true);
}

void AbstractLedDevice::setBypassLedEnabled(bool bypass) {
	m_bypassLedEnabled = bypass;
	ack(true);
}

void AbstractLedDevice::updateDeviceSettings(bool updateColors)
{
	AckBatch batch(this);
	using namespace SettingsScope;
	setGamma(Settings::getDeviceGamma(), false);
	setBrightness(Settings::getDeviceBrightness(), false);
	setBrightnessCap(Settings::getDeviceBrightnessCap(), false);
	setLuminosityThreshold(Settings::getLuminosityThreshold(), false);
	setMinimumLuminosityThresholdEnabled(Settings::isMinimumLuminosityEnabled(), false);
	setDitheringEnabled(Settings::isDeviceDitheringEnabled(), false);
	updateWBAdjustments(Settings::getLedCoefs(), false);
	updateLedEnabled(Settings::getLedEnabled(), false);

	if (updateColors)
		setColors(m_colorsSaved);
}

/*!
	Modifies colors according to gamma, luminosity threshold, white balance and brightness settings
	All modifications are made over extended 12bit RGB, so \code outColors \endcode will contain 12bit
	RGB instead of 8bit.
*/
void AbstractLedDevice::applyColorModifications(const QList<QRgb> &inColors, QList<StructRgb> &outColors, const bool rawColors) {

	const int count = static_cast<int>(qMin(inColors.count(), outColors.count()));
	const bool isApplyWBAdjustments = static_cast<int>(m_wbAdjustments.count()) == count;
	const bool hasLedEnabled = !m_bypassLedEnabled && static_cast<int>(m_ledEnabled.count()) == count;

	for (int i = 0; i < count; i++) {
		if (hasLedEnabled && !m_ledEnabled.at(i)) {
			outColors[i].r = 0;
			outColors[i].g = 0;
			outColors[i].b = 0;
			continue;
		}

		//renormalize to 12bit
		const constexpr double k = 4095/255.0;
		outColors[i].r = qRed(inColors.at(i)) * k;
		outColors[i].g = qGreen(inColors.at(i)) * k;
		outColors[i].b = qBlue(inColors.at(i)) * k;

		if (!rawColors)
			PrismatikMath::gammaCorrection(m_gamma, outColors[i]);
	}

	// we can't completely bypass this function because of the Qrgb / StructRgb conversion above
	if (rawColors)
		return;

	StructRgb avgRgb;
	int enabledCount = 0;
	for (int i = 0; i < count; ++i) {
		if (!hasLedEnabled || m_ledEnabled.at(i)) {
			avgRgb.r += outColors[i].r;
			avgRgb.g += outColors[i].g;
			avgRgb.b += outColors[i].b;
			++enabledCount;
		}
	}
	if (enabledCount > 0) {
		avgRgb.r /= static_cast<unsigned>(enabledCount);
		avgRgb.g /= static_cast<unsigned>(enabledCount);
		avgRgb.b /= static_cast<unsigned>(enabledCount);
	}
	const StructLab avgColor = PrismatikMath::toLab(avgRgb);

	const double ampCoef = m_ledMilliAmps / (4095.0 * 3.0) / 1000.0;
	double estimatedTotalAmps = 0.0;

	for (int i = 0; i < count; ++i) {
		if (hasLedEnabled && !m_ledEnabled.at(i))
			continue;

		StructLab lab = PrismatikMath::toLab(outColors[i]);
		const int dl = m_luminosityThreshold - lab.l;
		if (dl > 0) {
			if (m_isMinimumLuminosityEnabled) { // apply minimum luminosity or dead-zone
				// Smooth quadratic cross-fade of a/b channels toward avgColor within kFadingRange:
				// 0.0 at dl == 0, rising smoothly to 1.0 at dl >= kFadingRange.
				constexpr int kFadingRange = 5;
				const double dist = static_cast<double>(kFadingRange - dl);
				const double fadingCoeff = dl < kFadingRange
					? 1.0 - (dist * dist) / static_cast<double>(kFadingRange * kFadingRange)
					: 1.0;
				const int da = static_cast<int>(avgColor.a) - static_cast<int>(lab.a);
				const int db = static_cast<int>(avgColor.b) - static_cast<int>(lab.b);
				lab.l = static_cast<unsigned char>(qBound(0, m_luminosityThreshold, 255));
				lab.a = static_cast<signed char>(qBound(-128, static_cast<int>(lab.a) + static_cast<int>(PrismatikMath::round(da * fadingCoeff)), 127));
				lab.b = static_cast<signed char>(qBound(-128, static_cast<int>(lab.b) + static_cast<int>(PrismatikMath::round(db * fadingCoeff)), 127));
				const StructRgb rgb = PrismatikMath::toRgb(lab);
				outColors[i] = rgb;
			} else {
				outColors[i].r = 0;
				outColors[i].g = 0;
				outColors[i].b = 0;
			}
		}

		PrismatikMath::brightnessCorrection(m_brightness, outColors[i]);

		if (isApplyWBAdjustments) {
			const WBAdjustment &wb = m_wbAdjustments.at(i);
			outColors[i].r *= wb.red;
			outColors[i].g *= wb.green;
			outColors[i].b *= wb.blue;
		}
		if (m_brightnessCap < SettingsScope::Profile::Device::BrightnessCapMax) {
			const double colorSum = static_cast<double>(outColors[i].r) + static_cast<double>(outColors[i].g) + static_cast<double>(outColors[i].b);
			if (colorSum > 0.0) {
				const double bcapFactor = (m_brightnessCap / 100.0 * 4095 * 3) / colorSum;
				if (bcapFactor < 1.0) {
					outColors[i].r *= bcapFactor;
					outColors[i].g *= bcapFactor;
					outColors[i].b *= bcapFactor;
				}
			}
		}

		estimatedTotalAmps += ((double)outColors[i].r + (double)outColors[i].g + (double)outColors[i].b) * ampCoef;
	}

	if (m_powerSupplyAmps > 0.0 && m_powerSupplyAmps < estimatedTotalAmps) {
		const double powerRatio = m_powerSupplyAmps / estimatedTotalAmps;
		for (int i = 0; i < count; ++i) {
			if (hasLedEnabled && !m_ledEnabled.at(i))
				continue;
			outColors[i].r *= powerRatio;
			outColors[i].g *= powerRatio;
			outColors[i].b *= powerRatio;
		}
	}
}

void AbstractLedDevice::applyDithering(QList<StructRgb>& colors, int colorDepth)
{
	const int clampedDepth = qBound(1, colorDepth, 30);
	const unsigned int maxColorValueIn = 4095;
	const unsigned int maxColorValueOut = (1u << clampedDepth) - 1u;

	const double k = static_cast<double>(maxColorValueIn) / static_cast<double>(maxColorValueOut);

	double carryR = 0;
	double carryG = 0;
	double carryB = 0;

	double meanIndR = 0;
	double meanIndG = 0;
	double meanIndB = 0;

	const int count = static_cast<int>(colors.count());
	const bool hasLedEnabled = !m_bypassLedEnabled && static_cast<int>(m_ledEnabled.count()) == count;
	QList<int> enabledIndices;
	if (hasLedEnabled)
		enabledIndices.reserve(count);

	for (int i = 0; i < count; ++i) {
		if (hasLedEnabled && !m_ledEnabled.at(i)) {
			colors[i].r = 0;
			colors[i].g = 0;
			colors[i].b = 0;
			continue;
		}

		double ditherIdx = i;
		if (hasLedEnabled) {
			ditherIdx = static_cast<double>(enabledIndices.count());
			enabledIndices.append(i);
		}

		const double tempR = qMin(static_cast<double>(colors[i].r), static_cast<double>(maxColorValueIn));
		const double tempG = qMin(static_cast<double>(colors[i].g), static_cast<double>(maxColorValueIn));
		const double tempB = qMin(static_cast<double>(colors[i].b), static_cast<double>(maxColorValueIn));

		colors[i].r = qMin(static_cast<unsigned int>(tempR / k), maxColorValueOut);
		colors[i].g = qMin(static_cast<unsigned int>(tempG / k), maxColorValueOut);
		colors[i].b = qMin(static_cast<unsigned int>(tempB / k), maxColorValueOut);

		if (m_isDitheringEnabled) {
			auto ditherChannel = [&](double temp, unsigned StructRgb::*channel, double &carry, double &meanInd) {
				const double err = temp - static_cast<double>(colors[i].*channel) * k;
				carry += err;
				meanInd += err * ditherIdx;
				if (carry >= k) {
					const int rawInd = static_cast<int>((meanInd - (carry - k) * ditherIdx) / k);
					const int target = hasLedEnabled
						? enabledIndices.at(qBound(0, rawInd, static_cast<int>(enabledIndices.count()) - 1))
						: qBound(0, rawInd, i);
					if (colors[target].*channel < maxColorValueOut) {
						(colors[target].*channel)++;
					} else if (colors[i].*channel < maxColorValueOut) {
						(colors[i].*channel)++;
					}
					carry -= k;
					meanInd = carry * ditherIdx;
				}
			};

			ditherChannel(tempR, &StructRgb::r, carryR, meanIndR);
			ditherChannel(tempG, &StructRgb::g, carryG, meanIndG);
			ditherChannel(tempB, &StructRgb::b, carryB, meanIndB);
		}
	}
}
