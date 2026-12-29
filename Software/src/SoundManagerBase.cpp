/*
 * SoundManagerBase.cpp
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


#include "SoundManagerBase.hpp"
#include "PrismatikMath.hpp"
#include "Settings.hpp"
#include <QCollator>
#include <QLocale>
#include <QTime>
#include <algorithm>

#if defined(Q_OS_MACOS)
#include "MacOSSoundManager.h"
#elif defined(Q_OS_WIN) && defined(WASAPI_SOUND_SUPPORT)
#include "WindowsSoundManager.hpp"
#elif defined(Q_OS_LINUX) && defined(PULSEAUDIO_SUPPORT)
#include "PulseAudioSoundManager.hpp"
#endif

using namespace SettingsScope;

SoundManagerBase* SoundManagerBase::create(int hWnd, QObject* parent)
{
#if defined(Q_OS_MACOS)
	Q_UNUSED(hWnd);
	return new MacOSSoundManager(parent);
#elif defined(Q_OS_WIN) && defined(WASAPI_SOUND_SUPPORT)
	return new WindowsSoundManager(hWnd, parent);
#elif defined(Q_OS_LINUX) && defined(PULSEAUDIO_SUPPORT)
	Q_UNUSED(hWnd);
	return new PulseAudioSoundManager(parent);
#endif
	return nullptr;
}

SoundManagerBase::SoundManagerBase(QObject *parent) : QObject(parent)
{
	m_fft = (float *)calloc(fftSize(), sizeof(*m_fft));
	initFromSettings();
}

SoundManagerBase::~SoundManagerBase()
{
	// Derived classes must stop capture and clear m_isEnabled in their own destructors;
	// calling virtual start(false) from the base destructor would dispatch to the stub.
	if (m_fft)
		free((void *)m_fft);
	if (m_visualizer)
		delete m_visualizer;
}

size_t SoundManagerBase::fftSize() const
{
	const size_t size = 1024;
	static_assert(size && !(size & (size - 1)), "FFT size has to be a power of 2");
	return size;
}

float* SoundManagerBase::fft() const
{
	return m_fft;
}

unsigned int SoundManagerBase::sampleRate() const
{
	return m_sampleRate;
}

void SoundManagerBase::setSampleRate(unsigned int sampleRate)
{
	const unsigned int effectiveRate = (sampleRate > 0) ? sampleRate : SoundVisualizerBase::kDefaultSampleRateHz;
	if (m_sampleRate == effectiveRate)
		return;

	m_sampleRate = effectiveRate;
	initColors(static_cast<int>(m_colors.size()));
}

QString SoundManagerBase::defaultOutputDeviceName()
{
	return tr("Default output (loopback)");
}

QString SoundManagerBase::defaultInputDeviceName()
{
	return tr("Default input");
}

void SoundManagerBase::requestDeviceList()
{
	if (!m_isInited)
	{
		if (!init()) {
			m_isEnabled = false;
			return;
		}
	}

	QList<SoundManagerDeviceInfo> devices;
	int recommended = -1;
	
	populateDeviceList(devices, recommended);

	// Group by role (Default -> Loopback -> Input), then sort alphabetically
	// (case-insensitive and number-aware, e.g. "In 2" < "In 10"); entries are matched by id.
	// Keep insertion order for Default entries so Default output (loopback) stays before Default input.
	// Fall back from the C/POSIX locale so numeric collation is active under LANG=C / C.UTF-8 too.
	const QLocale locale;
	QCollator collator(locale.language() == QLocale::C ? QLocale(QLocale::English) : locale);
	collator.setNumericMode(true);
	collator.setCaseSensitivity(Qt::CaseInsensitive);
	std::stable_sort(devices.begin(), devices.end(), [&collator](const SoundManagerDeviceInfo &a, const SoundManagerDeviceInfo &b) {
		if (a.kind != b.kind)
			return a.kind < b.kind;
		if (a.kind == SoundManagerDeviceInfo::Default)
			return false;
		return collator.compare(a.name, b.name) < 0;
	});

	emit deviceList(devices, recommended);
}

void SoundManagerBase::setDevice(int value)
{
	DEBUG_MID_LEVEL << Q_FUNC_INFO << value;
	if (m_device == value)
		return;

	const bool useIndex = !usesStableDeviceId();
	const bool shouldRestart = (m_isEnabled || m_isRequested) && useIndex;
	if (m_isEnabled && useIndex)
		start(false);
	m_device = value;
	if (shouldRestart)
		start(true);
}

void SoundManagerBase::setDeviceId(const QString &value)
{
	const QString normalized = value.trimmed().isEmpty() ? SoundManagerDeviceInfo::defaultOutputKey() : value.trimmed();
	DEBUG_MID_LEVEL << Q_FUNC_INFO << normalized;
	if (m_deviceId == normalized)
		return;

	const bool useId = usesStableDeviceId();
	const bool shouldRestart = (m_isEnabled || m_isRequested) && useId;
	if (m_isEnabled && useId)
		start(false);
	m_deviceId = normalized;
	if (shouldRestart)
		start(true);
}

void SoundManagerBase::setMinColor(QColor color)
{
	DEBUG_MID_LEVEL << Q_FUNC_INFO << color;

	if (m_visualizer)
		m_visualizer->setMinColor(color);
}

void SoundManagerBase::setMaxColor(QColor color)
{
	DEBUG_MID_LEVEL << Q_FUNC_INFO << color;

	if (m_visualizer)
		m_visualizer->setMaxColor(color);
}

void SoundManagerBase::setLiquidMode(bool state)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << state;

	if (m_visualizer)
		m_visualizer->setLiquidMode(state);

	if (!state && m_isEnabled)
		updateColors();
}

void SoundManagerBase::setLiquidModeSpeed(int value)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << value;
	if (m_visualizer)
		m_visualizer->setSpeed(value);
}

void SoundManagerBase::setSendDataOnlyIfColorsChanged(bool state)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << state;
	m_isSendDataOnlyIfColorsChanged = state;
}

void SoundManagerBase::setNumberOfLeds(int numberOfLeds)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << numberOfLeds;

	initColors(numberOfLeds);
}

void SoundManagerBase::settingsProfileChanged(const QString &profileName)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO;
	Q_UNUSED(profileName)
	if ((m_isEnabled || m_isRequested)
		&& Settings::getLightpackMode() != Lightpack::SoundVisualizeMode)
	{
		start(false);
	}
	initFromSettings();
}

void SoundManagerBase::initFromSettings()
{
	if (const int device = Settings::getSoundVisualizerDevice(); m_device != device)
		setDevice(device);
	if (const QString deviceId = Settings::getSoundVisualizerDeviceId(); m_deviceId != deviceId)
		setDeviceId(deviceId);

	setVisualizer(Settings::getSoundVisualizerVisualizer());

	m_isSendDataOnlyIfColorsChanged = Settings::isSendDataOnlyIfColorsChanges();

	initColors(Settings::getNumberOfLeds(Settings::getConnectedDevice()));
}

void SoundManagerBase::reset()
{
	initColors(static_cast<int>(m_colors.size()));
	if (m_visualizer)
		m_visualizer->reset();
}

void SoundManagerBase::updateColors()
{
	DEBUG_HIGH_LEVEL << Q_FUNC_INFO;

	updateFft();
	bool colorsChanged = (m_visualizer ? m_visualizer->visualize(m_fft, fftSize(), m_colors, sampleRate()) : false);
	if (colorsChanged || m_forceColorsUpdate || !m_isSendDataOnlyIfColorsChanged) {
		m_forceColorsUpdate = false;
		emit updateLedsColors(m_colors);
		if (m_elapsedTimer.hasExpired(1000)) { // 1s
			emit visualizerFrametime(m_elapsedTimer.restart() / m_frames);
			m_frames = 0;
		}
		m_frames++;
	}
}

void SoundManagerBase::initColors(int numberOfLeds)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << numberOfLeds;

	m_colors.clear();
	if (m_visualizer)
		m_visualizer->clear(numberOfLeds);

	for (int i = 0; i < numberOfLeds; i++)
		m_colors << 0;
	m_forceColorsUpdate = true;
}

void SoundManagerBase::setVisualizer(int value)
{
	bool running = false;
	if (m_visualizer) {
		running = m_visualizer->isRunning();
		delete m_visualizer;
		m_visualizer = nullptr;
	}
	m_visualizer = SoundVisualizerBase::createWithID(value);
	if (m_visualizer) {
		m_visualizer->setMinColor(Settings::getSoundVisualizerMinColor());
		m_visualizer->setMaxColor(Settings::getSoundVisualizerMaxColor());
		m_visualizer->setLiquidMode(Settings::isSoundVisualizerLiquidMode());
		m_visualizer->setSpeed(Settings::getSoundVisualizerLiquidSpeed());
	}
	initColors(static_cast<int>(m_colors.size()));
	if (m_visualizer && (running || m_isEnabled))
		m_visualizer->start();
}

void SoundManagerBase::requestVisualizerList()
{
	QList<SoundManagerVisualizerInfo> visualizers;
	int recommended = -1;

	SoundVisualizerBase::populateNameList(visualizers, recommended);

	emit visualizerList(visualizers, recommended);
}
