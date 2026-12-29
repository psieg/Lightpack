/*
 * PulseAudioSoundManager.cpp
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


#include "PulseAudioSoundManager.hpp"
#include "debug.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

namespace {

void weights_init(float *dest, int samples, enum w_type w)
{
	switch(w) {
		case WINDOW_TRIANGLE:
			for (int i = 0; i < samples; i++)
				dest[i] = 1 - 2 * std::fabs((i - ((samples - 1) / 2.0f)) / (samples - 1));
			break;
		case WINDOW_HANNING:
			for (int i = 0; i < samples; i++)
				dest[i] = 0.5f * (1.0f - static_cast<float>(std::cos((2.0 * M_PI * i) / (samples - 1))));
			break;
		case WINDOW_HAMMING:
			for (int i = 0; i < samples; i++)
				dest[i] = static_cast<float>(0.54 - 0.46 * std::cos((2.0 * M_PI * i) / (samples - 1)));
			break;
		case WINDOW_BLACKMAN:
			for (int i = 0; i < samples; i++) {
				const double c1 = std::cos((2.0 * M_PI * i) / (samples - 1));
				const double c2 = std::cos((4.0 * M_PI * i) / (samples - 1));
				dest[i] = static_cast<float>(0.42659 - 0.49656 * c1 + 0.076849 * c2);
			}
			break;
		case WINDOW_BLACKMAN_HARRIS:
			for (int i = 0; i < samples; i++) {
				const double c1 = std::cos((2.0 * M_PI * i) / (samples - 1));
				const double c2 = std::cos((4.0 * M_PI * i) / (samples - 1));
				const double c3 = std::cos((6.0 * M_PI * i) / (samples - 1));
				dest[i] = static_cast<float>(0.35875 - 0.48829 * c1 + 0.14128 * c2 - 0.001168 * c3);
			}
			break;
		case WINDOW_FLAT:
			for (int i = 0; i < samples; i++)
				dest[i] = 1.0f;
			break;
		case WINDOW_WELCH:
			for (int i = 0; i < samples; i++)
				dest[i] = 1.0f - static_cast<float>(std::pow((i - ((samples - 1) / 2.0)) / ((samples - 1) / 2.0), 2.0));
			break;
		default:
			for (int i = 0; i < samples; i++)
				dest[i] = 0.0f;
			break;
	}
	float sum = 0.0f;
	for (int i = 0; i < samples; i++)
		sum += dest[i];
	if (sum > 0.0f) {
		for (int i = 0; i < samples; i++)
			dest[i] /= sum;
	}
}

void cleanupStream(pa_stream *&stream)
{
	if (!stream)
		return;
	pa_stream_set_state_callback(stream, nullptr, nullptr);
	pa_stream_set_read_callback(stream, nullptr, nullptr);
	pa_stream_disconnect(stream);
	pa_stream_unref(stream);
	stream = nullptr;
}

const char *pulseContextErrorString(pa_context *context)
{
	return context ? pa_strerror(pa_context_errno(context)) : "no PulseAudio context";
}

struct ServerInfoQuery {
	pa_threaded_mainloop *mainLoop{ nullptr };
	QByteArray defaultSinkName;
};

struct SinkInfoQuery {
	pa_threaded_mainloop *mainLoop{ nullptr };
	QByteArray monitorSourceName;
};

void pa_server_info_cb(pa_context *c, const pa_server_info *i, void *userdata)
{
	Q_UNUSED(c);
	auto *query = static_cast<ServerInfoQuery *>(userdata);
	if (i && i->default_sink_name && i->default_sink_name[0] != '\0')
		query->defaultSinkName = QByteArray(i->default_sink_name);
	pa_threaded_mainloop_signal(query->mainLoop, 0);
}

void pa_sink_info_cb(pa_context *c, const pa_sink_info *i, int eol, void *userdata)
{
	Q_UNUSED(c);
	auto *query = static_cast<SinkInfoQuery *>(userdata);
	if (eol == 0 && i && i->monitor_source_name && i->monitor_source_name[0] != '\0')
		query->monitorSourceName = QByteArray(i->monitor_source_name);
	if (eol != 0 || !i)
		pa_threaded_mainloop_signal(query->mainLoop, 0);
}

void pa_devicelist_cb(pa_context *c, const pa_source_info *l, int eol, void *userdata)
{
	Q_UNUSED(c);
	auto *pa = static_cast<PulseAudioSoundManager *>(userdata);
	pa->addDevice(l, eol);
}

void appendUniqueCandidate(QList<QByteArray> &candidates, const QByteArray &source)
{
	if (!candidates.contains(source))
		candidates.append(source);
}

} // namespace

PulseAudioSoundManager::PulseAudioSoundManager(QObject *parent) : SoundManagerBase(parent)
{
	m_fftStaging.assign(fftSize(), 0.0f);

	m_timer.setTimerType(Qt::PreciseTimer);
	connect(&m_timer, &QTimer::timeout, this, &PulseAudioSoundManager::updateColors);

	connect(&m_pa_alive_timer, &QTimer::timeout, this, &PulseAudioSoundManager::checkPulse);
}

PulseAudioSoundManager::~PulseAudioSoundManager()
{
	m_timer.stop();
	m_pa_alive_timer.stop();
	m_isEnabled = false;
	m_isRequested = false;
	Uninit();
}

void PulseAudioSoundManager::clearFftStaging()
{
	std::lock_guard<std::mutex> lock(m_mutex);
	std::fill(m_fftStaging.begin(), m_fftStaging.end(), 0.0f);
}

void PulseAudioSoundManager::clearFftBuffers()
{
	clearFftStaging();
	if (m_fft)
		std::fill_n(m_fft, fftSize(), 0.0f);
}

void PulseAudioSoundManager::Uninit()
{
	m_cont.store(false, std::memory_order_release);

	// Never hold m_mutex while acquiring m_main_loop or stopping the PA thread (avoids AB-BA deadlock).
	if (m_main_loop) {
		pa_threaded_mainloop_lock(m_main_loop);
		cleanupStream(m_stream);
		if (m_context) {
			pa_context_set_state_callback(m_context, nullptr, nullptr);
			pa_context_disconnect(m_context);
			pa_context_unref(m_context);
			m_context = nullptr;
		}
		pa_threaded_mainloop_signal(m_main_loop, 0);
		pa_threaded_mainloop_unlock(m_main_loop);

		pa_threaded_mainloop_stop(m_main_loop);
		pa_threaded_mainloop_free(m_main_loop);
		m_main_loop = nullptr;
	} else {
		cleanupStream(m_stream);
		if (m_context) {
			pa_context_set_state_callback(m_context, nullptr, nullptr);
			pa_context_disconnect(m_context);
			pa_context_unref(m_context);
			m_context = nullptr;
		}
	}

	if (m_plan) {
		fftwf_destroy_plan(m_plan);
		m_plan = nullptr;
	}

	if (m_output) {
		fftwf_free(m_output);
		m_output = nullptr;
	}

	m_devices.clear();
	m_pa_samples_read = 0;
	m_pa_ready.store(0, std::memory_order_release);
	clearFftBuffers();
	m_isInited = false;
}

bool PulseAudioSoundManager::init()
{
	return initInternal(/*logErrors=*/true);
}

bool PulseAudioSoundManager::initInternal(bool logErrors)
{
	if (m_main_loop || m_context || m_stream)
		Uninit();

	m_pa_ready.store(0, std::memory_order_release);
	m_cont.store(true, std::memory_order_release);
	m_ss.format = PA_SAMPLE_FLOAT32NE;
	m_ss.rate = SoundVisualizerBase::kDefaultSampleRateHz;
	m_ss.channels = 1;

	m_main_loop = pa_threaded_mainloop_new();
	if (!m_main_loop) {
		if (logErrors)
			qCritical() << Q_FUNC_INFO << "pa_threaded_mainloop_new failed";
		Uninit();
		return false;
	}

	m_context = pa_context_new(pa_threaded_mainloop_get_api(m_main_loop), "Prismatik");
	if (!m_context) {
		if (logErrors)
			qCritical() << Q_FUNC_INFO << "pa_context_new failed";
		pa_threaded_mainloop_free(m_main_loop);
		m_main_loop = nullptr;
		Uninit();
		return false;
	}
	pa_context_set_state_callback(m_context, context_state_cb, this);

	// Lock the mainloop so that callbacks cannot race before the context is ready
	pa_threaded_mainloop_lock(m_main_loop);
	if (pa_threaded_mainloop_start(m_main_loop) < 0) {
		if (logErrors)
			qCritical() << Q_FUNC_INFO << "pa_threaded_mainloop_start failed";
		pa_context_set_state_callback(m_context, nullptr, nullptr);
		pa_context_unref(m_context);
		m_context = nullptr;
		pa_threaded_mainloop_unlock(m_main_loop);
		pa_threaded_mainloop_free(m_main_loop);
		m_main_loop = nullptr;
		Uninit();
		return false;
	}

	const int ret = pa_context_connect(m_context, m_server, PA_CONTEXT_NOFLAGS, nullptr);
	if (ret < 0) {
		if (logErrors)
			qWarning() << "pa_context_connect failed:" << pulseContextErrorString(m_context);
		goto unlock_and_fail;
	}

	// Wait for context_state_cb
	for (;;)
	{
		const int ready = m_pa_ready.load(std::memory_order_acquire);
		if (ready == 1)
			break;
		if (ready == 2 || !m_cont.load(std::memory_order_acquire))
			goto unlock_and_fail;
		pa_threaded_mainloop_wait(m_main_loop);
	}

	pa_threaded_mainloop_unlock(m_main_loop);

	// Defer FFTW plan and Hann weight allocation until the PA context is actually ready.
	setSampleRate(m_ss.rate);
	if (!init_buffers()) {
		Uninit();
		return false;
	}

	populatePulseaudioDeviceList();

	m_isInited = true;
	return true;

unlock_and_fail:
	m_pa_ready.store(2, std::memory_order_release);
	pa_threaded_mainloop_unlock(m_main_loop);

	Uninit();
	return false;
}

void PulseAudioSoundManager::addDevice(const pa_source_info *l, int eol)
{
	if (eol != 0 || !l) {
		if (eol > 0)
			m_deviceListCompleted = true;
		pa_threaded_mainloop_signal(m_main_loop, 0);
		return;
	}
	if (!l->name || l->name[0] == '\0')
		return;
	const SoundManagerDeviceInfo::Kind kind = (l->monitor_of_sink != PA_INVALID_INDEX)
		? SoundManagerDeviceInfo::Loopback
		: SoundManagerDeviceInfo::Input;
	const char *desc = (l->description && l->description[0] != '\0') ? l->description : l->name;
	m_devices.push_back({QString::fromUtf8(desc), QString::fromUtf8(l->name), kind});
}

void PulseAudioSoundManager::populatePulseaudioDeviceList()
{
	m_devices.clear();
	m_deviceListCompleted = false;
	if (!m_main_loop || !m_context)
		return;

	bool aborted = false;
	pa_threaded_mainloop_lock(m_main_loop);
	if (m_pa_ready.load(std::memory_order_acquire) == 1) {
		pa_operation *pa_op = pa_context_get_source_info_list(m_context, pa_devicelist_cb, this);
		if (pa_op) {
			while (pa_operation_get_state(pa_op) == PA_OPERATION_RUNNING) {
				if (m_pa_ready.load(std::memory_order_acquire) != 1 || !m_cont.load(std::memory_order_acquire)) {
					aborted = true;
					pa_operation_cancel(pa_op);
					break;
				}
				pa_threaded_mainloop_wait(m_main_loop);
			}
			if (!m_deviceListCompleted
				|| pa_operation_get_state(pa_op) != PA_OPERATION_DONE
				|| m_pa_ready.load(std::memory_order_acquire) != 1
				|| !m_cont.load(std::memory_order_acquire))
			{
				aborted = true;
			}
			pa_operation_unref(pa_op);
		}
	}
	pa_threaded_mainloop_unlock(m_main_loop);

	if (aborted || !m_deviceListCompleted) {
		m_devices.clear();
		return;
	}

	// Keep sink monitors (id = 1..M) ahead of physical inputs (id = M+1..M+K)
	// so existing saved monitor indices stay stable across upgrades.
	std::stable_partition(m_devices.begin(), m_devices.end(), [](const PulseDevice &d) {
		return d.kind == SoundManagerDeviceInfo::Loopback;
	});
}

void PulseAudioSoundManager::populateDeviceList(QList<SoundManagerDeviceInfo>& devices, int& recommended)
{
	bool freshlyInited = false;
	if (m_isInited && m_pa_ready.load(std::memory_order_acquire) != 1) {
		m_timer.stop();
		m_isEnabled = false;
		Uninit();
		const bool logInitErrors = (m_reconnectFailureStage != ReconnectFailureStage::InitFailed);
		freshlyInited = initInternal(logInitErrors);
		if (freshlyInited) {
			if (m_isRequested) {
				m_reconnectFailures = 0;
				startCaptureInternal(/*isRetry=*/true);
			}
		} else {
			if (m_visualizer)
				m_visualizer->stop();
			if (m_isRequested) {
				m_reconnectFailureStage = ReconnectFailureStage::InitFailed;
				++m_reconnectFailures;
				scheduleReconnectTimer();
			}
		}
	}
	if (!freshlyInited && m_isInited)
		populatePulseaudioDeviceList();

	devices.append(SoundManagerDeviceInfo(defaultOutputDeviceName(), SoundManagerDeviceInfo::DefaultOutputId, SoundManagerDeviceInfo::Default));
	devices.append(SoundManagerDeviceInfo(defaultInputDeviceName(), SoundManagerDeviceInfo::DefaultInputId, SoundManagerDeviceInfo::Default));
	recommended = SoundManagerDeviceInfo::DefaultOutputId;
	for (int i = 0; i < m_devices.size(); i++) {
		devices.append(SoundManagerDeviceInfo(m_devices[i].description, i + 1, m_devices[i].kind));
	}
}

QByteArray PulseAudioSoundManager::resolveDefaultMonitorSourceLocked()
{
	if (!m_main_loop || !m_context || m_pa_ready.load(std::memory_order_acquire) != 1)
		return QByteArray();

	ServerInfoQuery serverQuery{ m_main_loop, QByteArray() };
	if (pa_operation *op = pa_context_get_server_info(m_context, pa_server_info_cb, &serverQuery)) {
		while (pa_operation_get_state(op) == PA_OPERATION_RUNNING) {
			if (m_pa_ready.load(std::memory_order_acquire) != 1 || !m_cont.load(std::memory_order_acquire)) {
				pa_operation_cancel(op);
				break;
			}
			pa_threaded_mainloop_wait(m_main_loop);
		}
		pa_operation_unref(op);
	}

	if (serverQuery.defaultSinkName.isEmpty() || m_pa_ready.load(std::memory_order_acquire) != 1)
		return QByteArray();

	SinkInfoQuery sinkQuery{ m_main_loop, QByteArray() };
	if (pa_operation *op = pa_context_get_sink_info_by_name(m_context, serverQuery.defaultSinkName.constData(), pa_sink_info_cb, &sinkQuery)) {
		while (pa_operation_get_state(op) == PA_OPERATION_RUNNING) {
			if (m_pa_ready.load(std::memory_order_acquire) != 1 || !m_cont.load(std::memory_order_acquire)) {
				pa_operation_cancel(op);
				break;
			}
			pa_threaded_mainloop_wait(m_main_loop);
		}
		pa_operation_unref(op);
	}

	if (!sinkQuery.monitorSourceName.isEmpty())
		return sinkQuery.monitorSourceName;

	return serverQuery.defaultSinkName + QByteArrayLiteral(".monitor");
}

QList<QByteArray> PulseAudioSoundManager::buildConnectCandidates(
	int deviceIndex,
	const QList<PulseDevice> &devices,
	const QByteArray &resolvedDefaultMonitor)
{
	QList<QByteArray> candidates;

	// Default input passes empty sourceName -> nullptr to pa_stream_connect_record(),
	// which routes to the default recording source on both PulseAudio and PipeWire < 0.3.72.
	if (deviceIndex == SoundManagerDeviceInfo::DefaultInputId) {
		candidates.append(QByteArray());
		return candidates;
	}

	if (deviceIndex >= 1 && deviceIndex <= devices.size()) {
		const QByteArray saved = devices[deviceIndex - 1].name.toUtf8();
		if (!saved.isEmpty())
			appendUniqueCandidate(candidates, saved);
	}

	// Prefer the introspected default sink's monitor source over "@DEFAULT_MONITOR@" so
	// PipeWire < 0.3.72 (e.g. Debian 12 PipeWire 0.3.65, Ubuntu 22.04 PipeWire 0.3.48)
	// does not fail or silently misroute desktop loopback to the default microphone.
	if (!resolvedDefaultMonitor.isEmpty())
		appendUniqueCandidate(candidates, resolvedDefaultMonitor);

	for (const PulseDevice &dev : devices) {
		if (dev.kind == SoundManagerDeviceInfo::Loopback && !dev.name.isEmpty()) {
			appendUniqueCandidate(candidates, dev.name.toUtf8());
			break;
		}
	}

	appendUniqueCandidate(candidates, QByteArrayLiteral("@DEFAULT_MONITOR@"));
	return candidates;
}

int PulseAudioSoundManager::nextReconnectDelayMs(int consecutiveFailures)
{
	constexpr int kBaseDelayMs = 1000;
	constexpr int kMaxDelayMs = 30000;
	if (consecutiveFailures <= 1)
		return kBaseDelayMs;
	const int shift = std::min(consecutiveFailures - 1, 5);
	return std::min(kBaseDelayMs << shift, kMaxDelayMs);
}

void PulseAudioSoundManager::scheduleReconnectTimer()
{
	if (m_isRequested)
		m_pa_alive_timer.start(nextReconnectDelayMs(m_reconnectFailures));
}

bool PulseAudioSoundManager::connectRecordStream(const QByteArray &sourceName, const pa_buffer_attr &bufferAttr, bool logWarnings)
{
	m_pa_samples_read = 0;
	clearFftStaging();

	m_stream = pa_stream_new(m_context, "Prismatik", &m_ss, nullptr);
	if (!m_stream) {
		if (logWarnings)
			qWarning() << Q_FUNC_INFO << "pa_stream_new failed:" << pulseContextErrorString(m_context);
		return false;
	}

	pa_stream_set_state_callback(m_stream, stream_state_cb, this);
	pa_stream_set_read_callback(m_stream, stream_read_cb, this);

	const char *dev = sourceName.isEmpty() ? nullptr : sourceName.constData();
	const int ret = pa_stream_connect_record(m_stream, dev, &bufferAttr, PA_STREAM_ADJUST_LATENCY);
	if (ret < 0) {
		if (logWarnings) {
			qWarning() << Q_FUNC_INFO << "Pulseaudio failed to connect to device"
					   << (sourceName.isEmpty() ? QByteArrayLiteral("<default>") : sourceName)
					   << ":" << pulseContextErrorString(m_context);
		}
	} else {
		for (;;) {
			const pa_stream_state_t stream_state = pa_stream_get_state(m_stream);
			if (stream_state == PA_STREAM_READY) {
				const pa_sample_spec *actualSpec = pa_stream_get_sample_spec(m_stream);
				setSampleRate((actualSpec && actualSpec->rate > 0) ? actualSpec->rate : m_ss.rate);
				if (pa_stream_is_corked(m_stream) > 0) {
					pa_operation *op = pa_stream_cork(m_stream, 0, stream_success_cb, this);
					if (op)
						pa_operation_unref(op);
				}
				return true;
			}
			if (!PA_STREAM_IS_GOOD(stream_state)) {
				if (logWarnings) {
					qWarning() << Q_FUNC_INFO << "Pulseaudio stream failed to connect to device"
							   << (sourceName.isEmpty() ? QByteArrayLiteral("<default>") : sourceName)
							   << "state:" << stream_state << "error:" << pulseContextErrorString(m_context);
				}
				break;
			}
			if (m_pa_ready.load(std::memory_order_acquire) != 1 || !m_cont.load(std::memory_order_acquire)) {
				if (logWarnings)
					qWarning() << Q_FUNC_INFO << "Pulseaudio context lost while connecting to device" << sourceName;
				break;
			}
			pa_threaded_mainloop_wait(m_main_loop);
		}
	}

	cleanupStream(m_stream);
	return false;
}

void PulseAudioSoundManager::stream_state_cb(pa_stream *s, void *userdata)
{
	Q_UNUSED(s);
	PulseAudioSoundManager *pa = reinterpret_cast<PulseAudioSoundManager *>(userdata);
	pa_threaded_mainloop_signal(pa->m_main_loop, 0);
}

void PulseAudioSoundManager::context_state_cb(pa_context *c, void *userdata)
{
	PulseAudioSoundManager *pa = reinterpret_cast<PulseAudioSoundManager *>(userdata);

	const pa_context_state_t state = pa_context_get_state(c);
	switch (state) {
		case PA_CONTEXT_UNCONNECTED:
			pa->m_pa_ready.store(3, std::memory_order_release);
			break;
		case PA_CONTEXT_CONNECTING:
		case PA_CONTEXT_AUTHORIZING:
		case PA_CONTEXT_SETTING_NAME:
		default:
			break;
		case PA_CONTEXT_FAILED:
		case PA_CONTEXT_TERMINATED:
			pa->m_pa_ready.store(2, std::memory_order_release);
			break;
		case PA_CONTEXT_READY:
			pa->m_pa_ready.store(1, std::memory_order_release);
			break;
	}
	pa_threaded_mainloop_signal(pa->m_main_loop, 0);
}

void PulseAudioSoundManager::start(bool isEnabled)
{
	m_isRequested = isEnabled;

	if (!isEnabled)
	{
		m_timer.stop();
		m_pa_alive_timer.stop();
		m_reconnectFailures = 0;
		m_reconnectFailureStage = ReconnectFailureStage::None;

		if (!m_isEnabled && !m_stream) {
			if (m_visualizer)
				m_visualizer->stop();
			return;
		}

		m_isEnabled = false;
		if (m_stream) {
			if (m_main_loop)
				pa_threaded_mainloop_lock(m_main_loop);
			cleanupStream(m_stream);
			m_pa_samples_read = 0;
			if (m_main_loop)
				pa_threaded_mainloop_unlock(m_main_loop);
		}
		clearFftBuffers();
		setSampleRate(SoundVisualizerBase::kDefaultSampleRateHz);
		if (m_visualizer)
			m_visualizer->stop();
		return;
	}

	if (m_isEnabled)
		return;

	m_reconnectFailures = 0;
	m_reconnectFailureStage = ReconnectFailureStage::None;
	startCaptureInternal(/*isRetry=*/false);
}

void PulseAudioSoundManager::startCaptureInternal(bool isRetry)
{
	using namespace std::chrono_literals;

	if (m_isInited && m_pa_ready.load(std::memory_order_acquire) != 1)
		Uninit();

	if (!m_isInited)
	{
		const bool logInitErrors = (m_reconnectFailureStage != ReconnectFailureStage::InitFailed);
		if (!initInternal(logInitErrors)) {
			m_isEnabled = false;
			m_reconnectFailureStage = ReconnectFailureStage::InitFailed;
			++m_reconnectFailures;
			scheduleReconnectTimer();
			if (m_visualizer)
				m_visualizer->stop();
			return;
		}
	}

	if (!m_stream)
	{
		const bool logStreamErrors = (m_reconnectFailureStage != ReconnectFailureStage::StreamFailed);
		clearFftBuffers();

		// Sets individual read callback fragsize but recording itself
		// still "lags" ~1sec (read_cb is called in bursts) without
		// PA_STREAM_ADJUST_LATENCY
		pa_buffer_attr buffer_attr;
		buffer_attr.maxlength = static_cast<uint32_t>(-1);
		buffer_attr.tlength = static_cast<uint32_t>(-1);
		buffer_attr.prebuf = static_cast<uint32_t>(-1);
		buffer_attr.minreq = static_cast<uint32_t>(-1);
		buffer_attr.fragsize = pa_usec_to_bytes(static_cast<pa_usec_t>(m_buffering) * 1000, &m_ss);

		if (logStreamErrors) {
			if (m_device == SoundManagerDeviceInfo::DefaultOutputId || m_device == 0) {
				qInfo() << "Pulseaudio device: Default output (loopback)";
			} else if (m_device == SoundManagerDeviceInfo::DefaultInputId) {
				qInfo() << "Pulseaudio device: Default input";
			} else if (m_device >= 1 && m_device <= m_devices.size()) {
				qInfo() << "Pulseaudio device:" << m_devices[m_device - 1].description;
			} else {
				qWarning() << Q_FUNC_INFO << "Saved device index" << m_device
						   << "out of range - falling back to default output (loopback)";
			}
		}

		pa_threaded_mainloop_lock(m_main_loop);
		if (m_pa_ready.load(std::memory_order_acquire) != 1) {
			pa_threaded_mainloop_unlock(m_main_loop);
			Uninit();
			m_isEnabled = false;
			m_reconnectFailureStage = ReconnectFailureStage::InitFailed;
			++m_reconnectFailures;
			scheduleReconnectTimer();
			if (m_visualizer)
				m_visualizer->stop();
			return;
		}

		const QByteArray resolvedMonitor = (m_device != SoundManagerDeviceInfo::DefaultInputId)
			? resolveDefaultMonitorSourceLocked()
			: QByteArray();
		const QList<QByteArray> candidates = buildConnectCandidates(m_device, m_devices, resolvedMonitor);

		bool connected = false;
		for (const QByteArray &candidate : candidates) {
			if (connectRecordStream(candidate, buffer_attr, logStreamErrors)) {
				connected = true;
				break;
			}
			if (m_pa_ready.load(std::memory_order_acquire) != 1)
				break;
		}
		const bool contextStillReady = (m_pa_ready.load(std::memory_order_acquire) == 1);
		pa_threaded_mainloop_unlock(m_main_loop);

		if (!connected) {
			if (logStreamErrors)
				qCritical() << Q_FUNC_INFO << "Pulseaudio failed to connect to stream";
			clearFftBuffers();
			m_isEnabled = false;
			m_reconnectFailureStage = contextStillReady
				? ReconnectFailureStage::StreamFailed
				: ReconnectFailureStage::InitFailed;
			++m_reconnectFailures;
			if (!contextStillReady)
				Uninit();
			scheduleReconnectTimer();
			if (m_visualizer)
				m_visualizer->stop();
			return;
		}
	}

	if (isRetry && m_reconnectFailureStage != ReconnectFailureStage::None)
		qInfo() << Q_FUNC_INFO << "PulseAudio stream reconnected";

	m_isEnabled = true;
	m_reconnectFailures = 0;
	m_reconnectFailureStage = ReconnectFailureStage::None;

	// setup update timer (40hz)
	m_timer.start(25ms);
	m_pa_alive_timer.start(1s);

	if (m_visualizer)
		m_visualizer->start();
}

void PulseAudioSoundManager::updateFft()
{
	if (!m_fft)
		return;
	std::lock_guard<std::mutex> lock(m_mutex);
	const size_t n = std::min(fftSize(), m_fftStaging.size());
	std::copy_n(m_fftStaging.data(), n, m_fft);
}

void PulseAudioSoundManager::checkPulse()
{
	if (!m_isRequested) {
		m_pa_alive_timer.stop();
		return;
	}

	const bool contextLost = !m_isInited || m_pa_ready.load(std::memory_order_acquire) != 1;
	if (contextLost) {
		if (m_reconnectFailureStage != ReconnectFailureStage::InitFailed)
			qInfo() << Q_FUNC_INFO << "PulseAudio context disconnected; reinitializing";
		m_timer.stop();
		Uninit();
		m_isEnabled = false;
		startCaptureInternal(/*isRetry=*/true);
		return;
	}

	bool streamLost = false;
	if (m_main_loop) {
		pa_threaded_mainloop_lock(m_main_loop);
		streamLost = (m_stream == nullptr) || !PA_STREAM_IS_GOOD(pa_stream_get_state(m_stream));
		if (streamLost && m_stream) {
			cleanupStream(m_stream);
			m_pa_samples_read = 0;
		}
		pa_threaded_mainloop_unlock(m_main_loop);
	}

	if (streamLost) {
		if (m_reconnectFailureStage != ReconnectFailureStage::StreamFailed)
			qInfo() << Q_FUNC_INFO << "PulseAudio stream disconnected; reconnecting";
		m_timer.stop();
		clearFftBuffers();
		populatePulseaudioDeviceList();
		m_isEnabled = false;
		startCaptureInternal(/*isRetry=*/true);
	}
}

bool PulseAudioSoundManager::init_buffers()
{
	// just in case, free old stuff
	if (m_plan) {
		fftwf_destroy_plan(m_plan);
		m_plan = nullptr;
	}

	if (m_output) {
		fftwf_free(m_output);
		m_output = nullptr;
	}

	m_buffer_samples = fftSize() * 2;
	const size_t channels = std::max<size_t>(1, m_ss.channels);

	/* Pulse buffer */
	m_pa_samples_read = 0;
	m_pa_buf.assign(m_buffer_samples * channels, 0.0f);

	/* FFTW buffer */
	m_output = fftwf_alloc_complex(fftSize() + 1);
	if (!m_output) {
		qCritical() << Q_FUNC_INFO << "fftwf_alloc_complex failed";
		return false;
	}

	m_input.assign(m_buffer_samples, 0.0f);
	m_plan = fftwf_plan_dft_r2c_1d(static_cast<int>(m_input.size()), m_input.data(), m_output, FFTW_ESTIMATE);
	if (!m_plan) {
		qCritical() << Q_FUNC_INFO << "fftwf_plan_dft_r2c_1d failed";
		fftwf_free(m_output);
		m_output = nullptr;
		return false;
	}

	m_weights.resize(m_buffer_samples);
	weights_init(m_weights.data(), static_cast<int>(m_weights.size()), WINDOW_HANNING);

	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_fftStaging.assign(fftSize(), 0.0f);
	}
	if (m_fft)
		std::fill_n(m_fft, fftSize(), 0.0f);

	return true;
}

void PulseAudioSoundManager::process_fft()
{
	const size_t channels = std::max<size_t>(1, m_ss.channels);
	if (!m_plan || !m_output
		|| m_input.size() < m_buffer_samples
		|| m_weights.size() < m_buffer_samples
		|| m_pa_buf.size() < m_buffer_samples * channels)
		return;

	if (channels == 1) {
		for (size_t i = 0; i < m_buffer_samples; i++) {
			const float sample = m_pa_buf[i];
			m_input[i] = (std::isfinite(sample) ? sample : 0.0f) * m_weights[i];
		}
	} else {
		const float invChannels = 1.0f / static_cast<float>(channels);
		for (size_t i = 0; i < m_buffer_samples; i++) {
			float sum = 0.0f;
			const size_t base = i * channels;
			for (size_t ch = 0; ch < channels; ch++) {
				const float sample = m_pa_buf[base + ch];
				if (std::isfinite(sample))
					sum += sample * invChannels;
			}
			m_input[i] = sum * m_weights[i];
		}
	}

	fftwf_execute(m_plan);

	const size_t nFft = fftSize();
	std::lock_guard<std::mutex> lock(m_mutex);
	if (m_fftStaging.size() < nFft)
		m_fftStaging.resize(nFft, 0.0f);
	for (size_t i = 0; i < nFft; i++) {
		const float scale = (i == 0) ? 1.0f : 2.0f;
		const float mag = std::hypotf(m_output[i][0], m_output[i][1]) * scale;
		m_fftStaging[i] = std::isfinite(mag) ? mag : 0.0f;
	}
}

void PulseAudioSoundManager::consumeAudioData(const void *padata, size_t nbytes)
{
	constexpr size_t sizeof_sample = sizeof(decltype(m_pa_buf)::value_type);
	const size_t channels = std::max<size_t>(1, m_ss.channels);
	const size_t frame_bytes = sizeof_sample * channels;

	if (!padata || m_buffer_samples == 0 || m_pa_buf.size() < m_buffer_samples * channels)
		return;

	if (m_pa_samples_read >= m_buffer_samples)
		m_pa_samples_read = 0;

	const uint8_t *src = static_cast<const uint8_t *>(padata);
	size_t remaining_frames = nbytes / frame_bytes;
	while (remaining_frames > 0) {
		const size_t frames_to_copy = std::min(remaining_frames, m_buffer_samples - m_pa_samples_read);
		const size_t bytes_to_copy = frames_to_copy * frame_bytes;
		memcpy(&m_pa_buf[m_pa_samples_read * channels], src, bytes_to_copy);
		src += bytes_to_copy;
		remaining_frames -= frames_to_copy;
		m_pa_samples_read += frames_to_copy;

		if (m_pa_samples_read >= m_buffer_samples) {
			process_fft();
			m_pa_samples_read = 0;
		}
	}
}

void PulseAudioSoundManager::stream_read_cb (pa_stream *p, size_t nbytes, void *userdata)
{
	PulseAudioSoundManager *pa = reinterpret_cast<PulseAudioSoundManager *>(userdata);
	const void *padata = nullptr;

	if (!pa->m_cont.load(std::memory_order_acquire))
		return;

	int ret = pa_stream_peek(p, &padata, &nbytes);
	if (ret < 0)
		return;

	if (!padata) {
		if (nbytes > 0) { // hole in recording stream
			pa->m_pa_samples_read = 0;
			pa->clearFftStaging();
			ret = pa_stream_drop(p);
			if (ret < 0)
				qCritical() << Q_FUNC_INFO << "pa_stream_drop:" << pulseContextErrorString(pa_stream_get_context(p));
		}
		return;
	}

	pa->consumeAudioData(padata, nbytes);

	// if copy succeeded, drop samples at pulse's side
	ret = pa_stream_drop(p);
	if (ret < 0)
		qCritical() << Q_FUNC_INFO << "pa_stream_drop:" << pulseContextErrorString(pa_stream_get_context(p));
}
