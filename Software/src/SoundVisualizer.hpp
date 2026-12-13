/*
 * SoundVisualizer.hpp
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

#pragma once

#include <QColor>
#include "LiquidColorGenerator.hpp"

class SoundVisualizerBase;

typedef SoundVisualizerBase* (*VisualizerFactory)();

struct SoundManagerVisualizerInfo {
	SoundManagerVisualizerInfo() { this->name = QLatin1String(""); this->id = -1; this->factory = nullptr; }
	SoundManagerVisualizerInfo(const QString& name, VisualizerFactory factory, int id) { this->name = name; this->id = id; this->factory = factory; }
	QString name;
	VisualizerFactory factory;
	int id;
};
Q_DECLARE_METATYPE(SoundManagerVisualizerInfo);

class SoundVisualizerBase
{
public:
	static constexpr unsigned int kDefaultSampleRateHz = 44100;
	static const char* name() { return "NO_NAME"; };
	static SoundVisualizerBase* create() { Q_ASSERT_X(false, "SoundVisualizerBase::create()", "not implemented"); return nullptr; };
	static void populateNameList(QList<SoundManagerVisualizerInfo>&, int& recommended);
	static SoundVisualizerBase* createWithID(const int id);

	SoundVisualizerBase() = default;
	virtual ~SoundVisualizerBase() {
		stop();
	};

	void setMinColor(const QColor& color) {
		m_minColor = color;
	}

	void setMaxColor(const QColor& color) {
		m_maxColor = color;
	}

	void setLiquidMode(const bool liquid) {
		m_isLiquidMode = liquid;

		if (m_isLiquidMode && m_isRunning)
			m_generator.start();
		else
			m_generator.stop();
	}

	void setSpeed(const int speed) {
		m_generator.setSpeed(speed);
	}

	bool isRunning() const {
		return m_isRunning;
	}

	virtual void start() {
		m_isRunning = true;

		if (m_isLiquidMode)
			m_generator.start();
		else
			m_generator.stop();
	}

	virtual void stop() {
		m_isRunning = false;
		m_generator.stop();
	}

	virtual void reset() {
		m_generator.reset();
	}

	virtual void clear(const int /*numberOfLeds*/) {};

	virtual bool visualize(const float* const fftData, const size_t fftSize, QList<QRgb>& colors, unsigned int sampleRate) = 0;
	bool visualize(const float* const fftData, const size_t fftSize, QList<QRgb>& colors) {
		return visualize(fftData, fftSize, colors, kDefaultSampleRateHz);
	}
	void interpolateColor(QRgb& outColor, const QColor& from, const QColor& to, const double value, const double maxValue) {
		QColor rgb;
		rgb.setRed(from.red() + (to.red() - from.red()) * (value / maxValue));
		rgb.setGreen(from.green() + (to.green() - from.green()) * (value / maxValue));
		rgb.setBlue(from.blue() + (to.blue() - from.blue()) * (value / maxValue));
		outColor = rgb.rgb();
	}

protected:
	QColor 	m_minColor;
	QColor 	m_maxColor;
	LiquidColorGenerator m_generator;
	bool	m_isLiquidMode{ false };
	bool	m_isRunning{ false };
	size_t  m_frames{ 0 };

	friend class SoundVisualizerTest;
};
