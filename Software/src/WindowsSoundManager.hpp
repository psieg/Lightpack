/*
 * WindowsSoundManager.hpp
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

#include <QTimer>
#include <cstdint>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "PrismatikFft.hpp"
#include "SoundManagerBase.hpp"

class WindowsSoundManager : public SoundManagerBase
{
	Q_OBJECT
public:
	WindowsSoundManager(int hWnd, QObject *parent = 0);
	~WindowsSoundManager() override;

public:
	void start(bool isEnabled) override;

protected:
	bool init() override;
	bool usesStableDeviceId() const override { return true; }
	void populateDeviceList(QList<SoundManagerDeviceInfo>& devices, int& recommended) override;
	void updateFft() override;

private:
	struct CaptureStartResult
	{
		bool ok{false};
		unsigned int sampleRate{0};
	};

	struct WasapiDevice
	{
		std::wstring endpointId;
		QString name;
		bool isLoopback{false};
	};

	std::vector<WasapiDevice> enumerateDevices() const;
	void stopCapture();
	void onCaptureStateChanged(uint64_t generation, bool active, unsigned int sampleRate);
	void onCaptureThreadExited(uint64_t generation);
	void captureThreadMain(
		std::wstring endpointId,
		bool isLoopback,
		bool useDefault,
		uint64_t generation,
		std::promise<CaptureStartResult> readyPromise);

	QTimer m_timer;
	std::mutex m_bufferMutex;
	PrismatikMath::RealFftAnalyzer m_fftAnalyzer;
	PrismatikMath::AudioRingBuffer m_ringBuffer;
	std::vector<float> m_timeDomain;
	std::thread m_captureThread;
	void* m_stopEvent{nullptr};
	void* m_reopenEvent{nullptr};
	uint64_t m_captureGeneration{0};
};
