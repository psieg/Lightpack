/*
 * PulseAudioSoundManager.hpp
 *
 *	Created on: 25.12.2019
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
#include "SoundManagerBase.hpp"
#include <pulse/pulseaudio.h>
#include <atomic>
#include <cmath>
#include <mutex>
#include <vector>

#include <fftw3.h>

enum w_type
{
	WINDOW_TRIANGLE,
	WINDOW_HANNING,
	WINDOW_HAMMING,
	WINDOW_BLACKMAN,
	WINDOW_BLACKMAN_HARRIS,
	WINDOW_FLAT,
	WINDOW_WELCH,
};

class PulseAudioSoundManager : public SoundManagerBase
{
	Q_OBJECT
public:
	PulseAudioSoundManager(QObject *parent = 0);
	virtual ~PulseAudioSoundManager();

public:
	void start(bool isEnabled) override;
	void addDevice(const pa_source_info *l, int eol);

protected:
	bool init() override;
	void populateDeviceList(QList<SoundManagerDeviceInfo>& devices, int& recommended) override;
	void updateFft() override;
	void checkPulse();

private:
	struct PulseDevice {
		QString description;
		QString name;
		SoundManagerDeviceInfo::Kind kind;
	};

	static QList<QByteArray> buildConnectCandidates(
		int deviceIndex,
		const QList<PulseDevice> &devices,
		const QByteArray &resolvedDefaultMonitor);
	static int nextReconnectDelayMs(int consecutiveFailures);

	void Uninit();
	bool initInternal(bool logErrors);
	void startCaptureInternal(bool isRetry);
	void scheduleReconnectTimer();
	bool init_buffers();
	void clearFftStaging();
	void clearFftBuffers();
	void process_fft();
	void consumeAudioData(const void *padata, size_t nbytes);
	void populatePulseaudioDeviceList();
	QByteArray resolveDefaultMonitorSourceLocked();
	bool connectRecordStream(const QByteArray &sourceName, const pa_buffer_attr &bufferAttr, bool logWarnings);

	friend class PulseAudioSoundManagerTest;

	static void context_state_cb(pa_context *c, void *userdata);
	static void stream_state_cb(pa_stream *s, void *userdata);
	static void stream_read_cb (pa_stream *p, size_t nbytes, void *userdata);
	static void stream_success_cb (pa_stream *p, int success, void *userdata)
	{
		Q_UNUSED(p);
		Q_UNUSED(success);
		Q_UNUSED(userdata);
	}

	QTimer m_timer;
	QTimer m_pa_alive_timer;
	// Leaf mutex (never held across any libpulse/pa_threaded_mainloop call) protecting m_fftStaging.
	std::mutex m_mutex;
	std::atomic<bool> m_cont{ false };

	/* Pulse */
	enum class ReconnectFailureStage {
		None,
		InitFailed,
		StreamFailed,
	};
	std::atomic<int> m_pa_ready{ 0 };
	int m_reconnectFailures = 0;
	ReconnectFailureStage m_reconnectFailureStage = ReconnectFailureStage::None;
	pa_threaded_mainloop *m_main_loop = nullptr;
	pa_context *m_context = nullptr;
	pa_stream *m_stream = nullptr;
	char *m_server = nullptr; // TODO: add server selector?
	pa_sample_spec m_ss{ PA_SAMPLE_FLOAT32NE, 44100, 1 };
	int m_buffering = 50;
	QList<PulseDevice> m_devices; // buffer devices for index-to-name mapping purposes
	bool m_deviceListCompleted = false;

	/* Buffer */
	std::vector<float> m_pa_buf;
	size_t m_pa_samples_read = 0;
	size_t m_buffer_samples = 0;

	/* FFT */
	fftwf_complex *m_output = nullptr; // special buffer with proper SIMD alignments
	std::vector<float> m_input;
	fftwf_plan m_plan = nullptr;
	std::vector<float> m_weights;
	std::vector<float> m_fftStaging;
};
