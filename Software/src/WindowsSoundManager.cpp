/*
 * WindowsSoundManager.cpp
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


#include "WindowsSoundManager.hpp"
#include "debug.h"
#include "bass.h"
#include "basswasapi.h"

namespace {
// Only inputs (microphones, line-in...) and loopback devices (what an output is playing)
// can be captured. Plain output endpoints are listed by BASSWASAPI too but are useless here.
// Note: in BASSWASAPI, loopback devices also have BASS_DEVICE_INPUT set.
bool isCaptureDevice(const BASS_WASAPI_DEVICEINFO &inf)
{
	return (inf.flags & BASS_DEVICE_ENABLED) && (inf.flags & BASS_DEVICE_INPUT);
}
} // namespace

WindowsSoundManager::WindowsSoundManager(int hWnd, QObject *parent) : SoundManagerBase(parent)
{
	m_hWnd = hWnd;

	m_timer.setTimerType(Qt::PreciseTimer);
	connect(&m_timer, &QTimer::timeout, this, &WindowsSoundManager::updateColors);
}

WindowsSoundManager::~WindowsSoundManager()
{
	if (m_isInited) BASS_Free();
}

bool WindowsSoundManager::init() {
	BASS_SetConfig(BASS_CONFIG_UNICODE, true);
	// initialize "no sound" BASS device
	if (!BASS_Init(0, 44100, 0, (HWND)IntToPtr(m_hWnd), NULL)) {
		qCritical() << Q_FUNC_INFO << "Can't initialize BASS" << BASS_ErrorGetCode();
		m_isInited = false;
		return false;
	}

	m_isInited = true;
	return true;
}

// WASAPI callback - not doing anything with the data
DWORD CALLBACK DuffRecording(void *buffer, DWORD length, void *user)
{
	Q_UNUSED(buffer);
	Q_UNUSED(length);
	Q_UNUSED(user);
	return TRUE; // continue recording
}

void WindowsSoundManager::populateDeviceList(QList<SoundManagerDeviceInfo>& devices, int& recommended)
{
	devices.append(SoundManagerDeviceInfo(defaultOutputDeviceName(), SoundManagerDeviceInfo::DefaultOutputId, SoundManagerDeviceInfo::Default));
	devices.append(SoundManagerDeviceInfo(defaultInputDeviceName(), SoundManagerDeviceInfo::DefaultInputId, SoundManagerDeviceInfo::Default));
	recommended = SoundManagerDeviceInfo::DefaultOutputId;

	// Windows retains historical/unplugged endpoints and BASSWASAPI indexes disabled ones too,
	// so there can be well over 100 entries; enumerate until BASS_WASAPI_GetDeviceInfo fails.
	BASS_WASAPI_DEVICEINFO inf;
	for (int i = 0; BASS_WASAPI_GetDeviceInfo(static_cast<DWORD>(i), &inf); i++) {
		if (!isCaptureDevice(inf))
			continue;
		const bool isLoopback = (inf.flags & BASS_DEVICE_LOOPBACK) != 0;
		QString name = QString::fromUtf8(inf.name);
		if (isLoopback)
			name.append(tr(" (loopback)"));
		devices.append(SoundManagerDeviceInfo(
			name,
			i,
			isLoopback ? SoundManagerDeviceInfo::Loopback : SoundManagerDeviceInfo::Input));
	}
}

void WindowsSoundManager::start(bool isEnabled)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << isEnabled;

	if (m_isEnabled == isEnabled)
		return;

	m_isEnabled = isEnabled;

	if (m_isEnabled)
	{
		if (!m_isInited)
		{
			if (!init()) {
				m_isEnabled = false;
				return;
			}
		}

		// BASSWASAPI virtual devices: -3 = default loopback input, -2 = default recording input
		int device = -3;
		if (m_device == SoundManagerDeviceInfo::DefaultOutputId) {
			device = -3;
		} else if (m_device == SoundManagerDeviceInfo::DefaultInputId) {
			device = -2;
		} else {
			BASS_WASAPI_DEVICEINFO inf;
			if (m_device < 0 || !BASS_WASAPI_GetDeviceInfo(static_cast<DWORD>(m_device), &inf)) {
				qWarning() << Q_FUNC_INFO << "Unable to get device info for" << m_device << "- falling back to default output (loopback)";
			} else if (!(inf.flags & BASS_DEVICE_ENABLED)) {
				qWarning() << Q_FUNC_INFO << "Selected device" << m_device << "is not enabled - falling back to default output (loopback)";
			} else if (!(inf.flags & BASS_DEVICE_INPUT)) {
				qWarning() << Q_FUNC_INFO << "Selected device" << m_device << "is an output, which can't be captured - falling back to default output (loopback)";
			} else {
				device = m_device;
			}
		}

		// initialize input WASAPI device
		const bool inited = BASS_WASAPI_Init(device, 0, 0, BASS_WASAPI_BUFFER, 1, 0.1f, &DuffRecording, NULL);
		if (inited && device < 0)
			DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Using default WASAPI capture device:" << BASS_WASAPI_GetDevice();

		if (!inited) {
			qCritical() << Q_FUNC_INFO << "Can't initialize WASAPI device" << BASS_ErrorGetCode();
			m_isEnabled = false;
			return;
		}

		BASS_WASAPI_INFO wasapiInfo{};
		if (BASS_WASAPI_GetInfo(&wasapiInfo) && wasapiInfo.freq > 0) {
			DEBUG_LOW_LEVEL << Q_FUNC_INFO << "WASAPI sample rate:" << wasapiInfo.freq << "chans:" << wasapiInfo.chans;
			setSampleRate(static_cast<unsigned int>(wasapiInfo.freq));
		} else {
			setSampleRate(SoundVisualizerBase::kDefaultSampleRateHz);
		}

		BASS_WASAPI_Start();
		// setup update timer (40hz)
		//m_timer = timeSetEvent(25, 25, (LPTIMECALLBACK)&UpdateSpectrum, 0, TIME_PERIODIC);
		m_timer.start(25);
	}
	else
	{
		m_timer.stop();
		BASS_WASAPI_Free();
		setSampleRate(SoundVisualizerBase::kDefaultSampleRateHz);
	}

	if (m_visualizer == nullptr)
		return;
	if (m_isEnabled)
		m_visualizer->start();
	else
		m_visualizer->stop();
}

void WindowsSoundManager::updateFft()
{
	// get the FFT data
	if (fftSize() == 1024)
		BASS_WASAPI_GetData(m_fft, BASS_DATA_FFT2048); 
	else if (fftSize() == 2048)
		BASS_WASAPI_GetData(m_fft, BASS_DATA_FFT4096);
}
