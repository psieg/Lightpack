/*
 * SoundManagerBase.hpp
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

#include <QObject>
#include <QColor>
#include <QElapsedTimer>
#include "SoundVisualizer.hpp"

struct SoundManagerDeviceInfo {
	enum Kind {
		Default = 0,
		Loopback = 1,
		Input = 2
	};

	static constexpr int DefaultOutputId = -1;
	static constexpr int DefaultInputId = -2;
	static QString defaultOutputKey() { return QStringLiteral("default_output"); }
	static QString defaultInputKey() { return QStringLiteral("default_input"); }

	SoundManagerDeviceInfo()
		: name(QLatin1String("")), id(DefaultOutputId), kind(Input), supported(true) {}
	SoundManagerDeviceInfo(const QString& name, int id, Kind kind = Input, bool supported = true, const QString& deviceId = QString())
		: name(name), id(id), kind(kind), supported(supported), deviceId(deviceId) {}

	QString name;
	int id;
	Kind kind;
	bool supported;
	QString deviceId;
};
Q_DECLARE_METATYPE(SoundManagerDeviceInfo);

class SoundManagerBase : public QObject
{
	Q_OBJECT

public:
	SoundManagerBase(QObject *parent = 0);
	virtual ~SoundManagerBase();
	static SoundManagerBase* create(int hWnd = 0, QObject* parent = 0);

signals:
	void updateLedsColors(const QList<QRgb> & colors);
	void deviceList(const QList<SoundManagerDeviceInfo> & devices, int recommended);
	void visualizerList(const QList<SoundManagerVisualizerInfo>& visualizers, int recommended);
	void visualizerFrametime(const double);

public:
	virtual void start(bool isEnabled) { Q_UNUSED(isEnabled); Q_ASSERT_X(false, "SoundManagerBase::start()", "not implemented"); };

	// Common options
	void reset();
	virtual size_t fftSize() const;
	float* fft() const;
	unsigned int sampleRate() const;
	void setSampleRate(unsigned int sampleRate);

public slots:
	void initFromSettings();
	void settingsProfileChanged(const QString &profileName);
	void setNumberOfLeds(int value);
	void setDevice(int value);
	void setDeviceId(const QString &value);
	void setVisualizer(int value);
	void setMinColor(QColor color);
	void setMaxColor(QColor color);
	void setLiquidMode(bool isEnabled);
	void setLiquidModeSpeed(int value);
	void requestDeviceList();
	void requestVisualizerList();
	void updateColors();
	void setSendDataOnlyIfColorsChanged(bool state);

protected:
	static QString defaultOutputDeviceName();
	static QString defaultInputDeviceName();
	virtual bool init() = 0;
	virtual bool usesStableDeviceId() const { return false; }
	void initColors(int numberOfLeds);
	virtual void populateDeviceList(QList<SoundManagerDeviceInfo>& devices, int& recommended) = 0;
	virtual void updateFft() {};

protected:
	SoundVisualizerBase* m_visualizer{nullptr};

	QList<QRgb> m_colors;

	bool	m_isEnabled{false};
	bool	m_isRequested{false};
	bool	m_isInited{false};
	int		m_device{-1};
	QString	m_deviceId{ SoundManagerDeviceInfo::defaultOutputKey() };
	bool	m_isSendDataOnlyIfColorsChanged{false};
	bool	m_forceColorsUpdate{false};

	float*	m_fft{nullptr};
	unsigned int m_sampleRate{ SoundVisualizerBase::kDefaultSampleRateHz };

	QElapsedTimer m_elapsedTimer;
	size_t m_frames{ 1 };
};
