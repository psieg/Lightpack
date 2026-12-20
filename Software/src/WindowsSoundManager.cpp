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

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <propsys.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>

namespace
{
	// Define GUIDs locally instead of including <initguid.h> to avoid LNK2005 collisions.
	const PROPERTYKEY kPkeyDeviceFriendlyName = {
		{ 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } },
		14
	};
	const GUID kSubFormatPcm = {
		0x00000001, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 }
	};
	const GUID kSubFormatIeeeFloat = {
		0x00000003, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 }
	};

	bool guidEquals(const GUID& a, const GUID& b)
	{
		return std::memcmp(&a, &b, sizeof(GUID)) == 0;
	}

	template <typename T>
	struct ComDeleter
	{
		void operator()(T* ptr) const noexcept
		{
			if (ptr)
				ptr->Release();
		}
	};

	template <typename T>
	using ComPtr = std::unique_ptr<T, ComDeleter<T>>;

	struct CoTaskMemDeleter
	{
		void operator()(void* ptr) const noexcept
		{
			if (ptr)
				CoTaskMemFree(ptr);
		}
	};

	using UniqueWaveFormat = std::unique_ptr<WAVEFORMATEX, CoTaskMemDeleter>;
	using UniqueCoTaskWStr = std::unique_ptr<wchar_t, CoTaskMemDeleter>;

	struct ScopedPropVariant
	{
		PROPVARIANT value;
		ScopedPropVariant() { PropVariantInit(&value); }
		~ScopedPropVariant() { PropVariantClear(&value); }
		ScopedPropVariant(const ScopedPropVariant&) = delete;
		ScopedPropVariant& operator=(const ScopedPropVariant&) = delete;
	};

	struct ScopedComInit
	{
		HRESULT hr{E_FAIL};
		explicit ScopedComInit(DWORD coinit) : hr(CoInitializeEx(nullptr, coinit)) {}
		~ScopedComInit()
		{
			if (hr == S_OK || hr == S_FALSE)
				CoUninitialize();
		}
		bool ok() const { return SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE; }
		ScopedComInit(const ScopedComInit&) = delete;
		ScopedComInit& operator=(const ScopedComInit&) = delete;
	};

	enum class SampleFormat
	{
		Unknown,
		Float32,
		Int16,
		Int24,
		Int32
	};

	SampleFormat detectSampleFormat(const WAVEFORMATEX* wfx)
	{
		if (!wfx || wfx->nChannels == 0 || (wfx->wBitsPerSample % 8) != 0)
			return SampleFormat::Unknown;
		if (wfx->nBlockAlign != static_cast<WORD>(wfx->nChannels * (wfx->wBitsPerSample / 8)))
			return SampleFormat::Unknown;

		if (wfx->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) {
			return (wfx->wBitsPerSample == 32) ? SampleFormat::Float32 : SampleFormat::Unknown;
		}
		if (wfx->wFormatTag == WAVE_FORMAT_PCM) {
			switch (wfx->wBitsPerSample) {
			case 16: return SampleFormat::Int16;
			case 24: return SampleFormat::Int24;
			case 32: return SampleFormat::Int32;
			default: return SampleFormat::Unknown;
			}
		}
		if (wfx->wFormatTag == WAVE_FORMAT_EXTENSIBLE && wfx->cbSize >= (sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX))) {
			const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(wfx);
			if (guidEquals(ext->SubFormat, kSubFormatIeeeFloat))
				return (wfx->wBitsPerSample == 32) ? SampleFormat::Float32 : SampleFormat::Unknown;
			if (guidEquals(ext->SubFormat, kSubFormatPcm)) {
				switch (wfx->wBitsPerSample) {
				case 16: return SampleFormat::Int16;
				case 24: return SampleFormat::Int24;
				case 32: return SampleFormat::Int32;
				default: return SampleFormat::Unknown;
				}
			}
		}
		return SampleFormat::Unknown;
	}

	ComPtr<IMMDeviceEnumerator> createEnumerator()
	{
		IMMDeviceEnumerator* rawEnumerator = nullptr;
		const HRESULT hr = CoCreateInstance(
			__uuidof(MMDeviceEnumerator),
			nullptr,
			CLSCTX_ALL,
			__uuidof(IMMDeviceEnumerator),
			reinterpret_cast<void**>(&rawEnumerator));
		if (FAILED(hr) || !rawEnumerator) {
			qCritical() << Q_FUNC_INFO << "CoCreateInstance(MMDeviceEnumerator) failed:" << Qt::hex << hr;
			return nullptr;
		}
		return ComPtr<IMMDeviceEnumerator>(rawEnumerator);
	}

	void pushDecodedSamples(
		PrismatikMath::AudioRingBuffer& ringBuffer,
		SampleFormat format,
		const BYTE* data,
		UINT32 numFrames,
		WORD channels)
	{
		switch (format) {
		case SampleFormat::Float32:
			ringBuffer.pushInterleavedFloat32(reinterpret_cast<const float*>(data), numFrames, channels);
			break;
		case SampleFormat::Int16:
			ringBuffer.pushInterleavedInt16(reinterpret_cast<const int16_t*>(data), numFrames, channels);
			break;
		case SampleFormat::Int24:
			ringBuffer.pushInterleavedInt24(reinterpret_cast<const uint8_t*>(data), numFrames, channels);
			break;
		case SampleFormat::Int32:
			ringBuffer.pushInterleavedInt32(reinterpret_cast<const int32_t*>(data), numFrames, channels);
			break;
		case SampleFormat::Unknown:
			break;
		}
	}
}

WindowsSoundManager::WindowsSoundManager(int hWnd, QObject *parent)
	: SoundManagerBase(parent)
	, m_fftAnalyzer(SoundManagerBase::fftSize() * 2)
	, m_ringBuffer(SoundManagerBase::fftSize() * 2)
	, m_timeDomain(SoundManagerBase::fftSize() * 2, 0.0f)
{
	Q_UNUSED(hWnd);

	m_timer.setTimerType(Qt::PreciseTimer);
	connect(&m_timer, &QTimer::timeout, this, &WindowsSoundManager::updateColors);
}

WindowsSoundManager::~WindowsSoundManager()
{
	stopCapture();
	m_isEnabled = false;
}

std::vector<WindowsSoundManager::WasapiDevice> WindowsSoundManager::enumerateDevices() const
{
	std::vector<WasapiDevice> devices;

	ScopedComInit com(COINIT_APARTMENTTHREADED);
	if (!com.ok()) {
		qCritical() << Q_FUNC_INFO << "CoInitializeEx failed:" << Qt::hex << com.hr;
		return devices;
	}

	ComPtr<IMMDeviceEnumerator> enumerator = createEnumerator();
	if (!enumerator)
		return devices;

	auto collectFlow = [&devices, &enumerator](EDataFlow flow, bool isLoopback) {
		IMMDeviceCollection* rawCollection = nullptr;
		HRESULT hr = enumerator->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &rawCollection);
		if (FAILED(hr) || !rawCollection) {
			qWarning() << Q_FUNC_INFO << "EnumAudioEndpoints failed:" << Qt::hex << hr;
			return;
		}
		ComPtr<IMMDeviceCollection> collection(rawCollection);

		UINT count = 0;
		hr = collection->GetCount(&count);
		if (FAILED(hr))
			return;

		for (UINT i = 0; i < count; ++i) {
			IMMDevice* rawDevice = nullptr;
			if (FAILED(collection->Item(i, &rawDevice)) || !rawDevice)
				continue;
			ComPtr<IMMDevice> device(rawDevice);

			LPWSTR rawId = nullptr;
			if (FAILED(device->GetId(&rawId)) || !rawId)
				continue;
			UniqueCoTaskWStr id(rawId);

			IPropertyStore* rawProps = nullptr;
			if (FAILED(device->OpenPropertyStore(STGM_READ, &rawProps)) || !rawProps)
				continue;
			ComPtr<IPropertyStore> props(rawProps);

			ScopedPropVariant friendly;
			if (FAILED(props->GetValue(kPkeyDeviceFriendlyName, &friendly.value)))
				continue;
			if (friendly.value.vt != VT_LPWSTR || !friendly.value.pwszVal)
				continue;

			QString name = QString::fromWCharArray(friendly.value.pwszVal);
			if (isLoopback)
				name.append(tr(" (loopback)"));

			devices.push_back({ std::wstring(id.get()), name, isLoopback });
		}
	};

	collectFlow(eRender, true);
	collectFlow(eCapture, false);
	return devices;
}

bool WindowsSoundManager::init()
{
	m_isInited = true;
	return true;
}

void WindowsSoundManager::populateDeviceList(QList<SoundManagerDeviceInfo>& devices, int& recommended)
{
	const std::vector<WasapiDevice> enumerated = enumerateDevices();

	devices.append(SoundManagerDeviceInfo(
		defaultOutputDeviceName(),
		SoundManagerDeviceInfo::DefaultOutputId,
		SoundManagerDeviceInfo::Default,
		true,
		SoundManagerDeviceInfo::defaultOutputKey()));
	devices.append(SoundManagerDeviceInfo(
		defaultInputDeviceName(),
		SoundManagerDeviceInfo::DefaultInputId,
		SoundManagerDeviceInfo::Default,
		true,
		SoundManagerDeviceInfo::defaultInputKey()));
	recommended = SoundManagerDeviceInfo::DefaultOutputId;

	for (size_t i = 0; i < enumerated.size(); ++i) {
		const WasapiDevice& dev = enumerated[i];
		const QString prefix = dev.isLoopback ? QStringLiteral("loopback:") : QStringLiteral("input:");
		devices.append(SoundManagerDeviceInfo(
			dev.name,
			static_cast<int>(i),
			dev.isLoopback ? SoundManagerDeviceInfo::Loopback : SoundManagerDeviceInfo::Input,
			true,
			prefix + QString::fromStdWString(dev.endpointId)));
	}
}

void WindowsSoundManager::stopCapture()
{
	m_timer.stop();

	if (m_stopEvent)
		SetEvent(static_cast<HANDLE>(m_stopEvent));

	if (m_captureThread.joinable())
		m_captureThread.join();

	if (m_stopEvent) {
		CloseHandle(static_cast<HANDLE>(m_stopEvent));
		m_stopEvent = nullptr;
	}

	{
		std::lock_guard<std::mutex> lock(m_bufferMutex);
		m_ringBuffer.reset();
	}
	if (m_fft)
		std::fill_n(m_fft, fftSize(), 0.0f);
}

void WindowsSoundManager::captureThreadMain(std::wstring endpointId, bool isLoopback, bool useDefault, std::promise<CaptureStartResult> readyPromise)
{
	bool signaledReady = false;
	auto signalReady = [&readyPromise, &signaledReady](bool ok, unsigned int sampleRate = 0) {
		if (!signaledReady) {
			signaledReady = true;
			readyPromise.set_value({ ok, sampleRate });
		}
	};

	ScopedComInit com(COINIT_MULTITHREADED);
	if (!com.ok()) {
		qCritical() << Q_FUNC_INFO << "CoInitializeEx(MTA) failed:" << Qt::hex << com.hr;
		signalReady(false);
		return;
	}

	ComPtr<IMMDeviceEnumerator> enumerator = createEnumerator();
	if (!enumerator) {
		signalReady(false);
		return;
	}

	auto openAudioClient = [&](const std::wstring& devId, bool loopback, bool useDef, ComPtr<IAudioClient>& outClient, UniqueWaveFormat& outMixFormat, SampleFormat& outFormat) -> bool {
		IMMDevice* rawDevice = nullptr;
		HRESULT hr = E_FAIL;
		if (useDef) {
			hr = enumerator->GetDefaultAudioEndpoint(loopback ? eRender : eCapture, eConsole, &rawDevice);
		} else {
			hr = enumerator->GetDevice(devId.c_str(), &rawDevice);
		}
		if (FAILED(hr) || !rawDevice)
			return false;
		ComPtr<IMMDevice> device(rawDevice);

		if (!useDef) {
			DWORD state = 0;
			hr = device->GetState(&state);
			if (FAILED(hr) || state != DEVICE_STATE_ACTIVE) {
				qWarning() << Q_FUNC_INFO << "Selected WASAPI device is not active (state:" << Qt::hex << state << "hr:" << hr << ")";
				return false;
			}

			IMMEndpoint* rawEndpoint = nullptr;
			hr = device->QueryInterface(__uuidof(IMMEndpoint), reinterpret_cast<void**>(&rawEndpoint));
			if (FAILED(hr) || !rawEndpoint) {
				qWarning() << Q_FUNC_INFO << "QueryInterface(IMMEndpoint) failed:" << Qt::hex << hr;
				return false;
			}
			ComPtr<IMMEndpoint> endpoint(rawEndpoint);

			EDataFlow flow = eAll;
			hr = endpoint->GetDataFlow(&flow);
			const EDataFlow expectedFlow = loopback ? eRender : eCapture;
			if (FAILED(hr) || flow != expectedFlow) {
				qWarning() << Q_FUNC_INFO << "Selected WASAPI endpoint flow mismatch (expected:" << expectedFlow << "actual:" << flow << "hr:" << Qt::hex << hr << ")";
				return false;
			}
		}

		IAudioClient* rawClient = nullptr;
		hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&rawClient));
		if (FAILED(hr) || !rawClient)
			return false;
		ComPtr<IAudioClient> client(rawClient);

		WAVEFORMATEX* rawWfx = nullptr;
		hr = client->GetMixFormat(&rawWfx);
		if (FAILED(hr) || !rawWfx)
			return false;
		UniqueWaveFormat mixFormat(rawWfx);

		const SampleFormat sampleFormat = detectSampleFormat(mixFormat.get());
		if (sampleFormat == SampleFormat::Unknown) {
			qWarning() << Q_FUNC_INFO << "Unsupported WASAPI mix format tag:" << mixFormat->wFormatTag << "bits:" << mixFormat->wBitsPerSample;
			return false;
		}

		// 100 ms buffer in 100-ns units (10,000 * 100)
		constexpr REFERENCE_TIME kBufferDuration = 1000000;
		const DWORD streamFlags = loopback ? AUDCLNT_STREAMFLAGS_LOOPBACK : 0;
		hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, streamFlags, kBufferDuration, 0, mixFormat.get(), nullptr);
		if (FAILED(hr)) {
			qWarning() << Q_FUNC_INFO << "IAudioClient::Initialize failed:" << Qt::hex << hr;
			return false;
		}

		outClient = std::move(client);
		outMixFormat = std::move(mixFormat);
		outFormat = sampleFormat;
		return true;
	};

	ComPtr<IAudioClient> audioClient;
	UniqueWaveFormat mixFormat;
	SampleFormat sampleFormat = SampleFormat::Unknown;

	if (!openAudioClient(endpointId, isLoopback, useDefault, audioClient, mixFormat, sampleFormat)) {
		if (!useDefault) {
			qWarning() << Q_FUNC_INFO << "Failed to open selected WASAPI device - falling back to default output (loopback)";
			if (!openAudioClient(std::wstring(), true, true, audioClient, mixFormat, sampleFormat)) {
				signalReady(false);
				return;
			}
		} else {
			signalReady(false);
			return;
		}
	}

	IAudioCaptureClient* rawCaptureClient = nullptr;
	HRESULT hr = audioClient->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void**>(&rawCaptureClient));
	if (FAILED(hr) || !rawCaptureClient) {
		qCritical() << Q_FUNC_INFO << "IAudioClient::GetService(IAudioCaptureClient) failed:" << Qt::hex << hr;
		signalReady(false);
		return;
	}
	ComPtr<IAudioCaptureClient> captureClient(rawCaptureClient);

	hr = audioClient->Start();
	if (FAILED(hr)) {
		qCritical() << Q_FUNC_INFO << "IAudioClient::Start failed:" << Qt::hex << hr;
		signalReady(false);
		return;
	}

	DEBUG_LOW_LEVEL << Q_FUNC_INFO << "WASAPI sample rate:" << mixFormat->nSamplesPerSec << "chans:" << mixFormat->nChannels;
	signalReady(true, static_cast<unsigned int>(mixFormat->nSamplesPerSec));

	const WORD channels = mixFormat->nChannels;
	const HANDLE stopEvent = static_cast<HANDLE>(m_stopEvent);
	ULONGLONG lastAudioTick = GetTickCount64();
	bool ringHasAudio = false;

	while (WaitForSingleObject(stopEvent, 10) == WAIT_TIMEOUT) {
		UINT32 packetFrames = 0;
		hr = captureClient->GetNextPacketSize(&packetFrames);
		if (FAILED(hr)) {
			qWarning() << Q_FUNC_INFO << "GetNextPacketSize failed:" << Qt::hex << hr;
			break;
		}

		bool captureError = false;
		while (packetFrames > 0) {
			BYTE* data = nullptr;
			UINT32 numFrames = 0;
			DWORD flags = 0;
			hr = captureClient->GetBuffer(&data, &numFrames, &flags, nullptr, nullptr);
			if (hr == AUDCLNT_S_BUFFER_EMPTY)
				break;
			if (FAILED(hr)) {
				qWarning() << Q_FUNC_INFO << "GetBuffer failed:" << Qt::hex << hr;
				captureError = true;
				break;
			}

			if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0 || !data) {
				std::lock_guard<std::mutex> lock(m_bufferMutex);
				m_ringBuffer.pushSilence(numFrames);
			} else if (numFrames > 0) {
				{
					std::lock_guard<std::mutex> lock(m_bufferMutex);
					pushDecodedSamples(m_ringBuffer, sampleFormat, data, numFrames, channels);
				}
				lastAudioTick = GetTickCount64();
				ringHasAudio = true;
			}

			captureClient->ReleaseBuffer(numFrames);

			hr = captureClient->GetNextPacketSize(&packetFrames);
			if (FAILED(hr)) {
				qWarning() << Q_FUNC_INFO << "GetNextPacketSize failed:" << Qt::hex << hr;
				captureError = true;
				break;
			}
		}

		if (captureError)
			break;

		// Loopback endpoints stop emitting packets when playback pauses; clear stale samples.
		if (ringHasAudio && (GetTickCount64() - lastAudioTick) >= 100) {
			std::lock_guard<std::mutex> lock(m_bufferMutex);
			m_ringBuffer.reset();
			ringHasAudio = false;
		}
	}

	audioClient->Stop();

	{
		std::lock_guard<std::mutex> lock(m_bufferMutex);
		m_ringBuffer.reset();
	}
}

void WindowsSoundManager::start(bool isEnabled)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << isEnabled;

	if (m_isEnabled == isEnabled)
		return;

	m_isEnabled = isEnabled;

	if (m_isEnabled) {
		if (!m_isInited) {
			if (!init()) {
				m_isEnabled = false;
				return;
			}
		}

		std::wstring endpointId;
		bool isLoopback = true;
		bool useDefault = true;

		const QString loopbackPrefix = QStringLiteral("loopback:");
		const QString inputPrefix = QStringLiteral("input:");
		if (m_deviceId.isEmpty() || m_deviceId == SoundManagerDeviceInfo::defaultOutputKey()) {
			useDefault = true;
			isLoopback = true;
		} else if (m_deviceId == SoundManagerDeviceInfo::defaultInputKey()) {
			useDefault = true;
			isLoopback = false;
		} else if (m_deviceId.startsWith(loopbackPrefix) && m_deviceId.size() > loopbackPrefix.size()) {
			endpointId = m_deviceId.mid(loopbackPrefix.size()).toStdWString();
			isLoopback = true;
			useDefault = false;
		} else if (m_deviceId.startsWith(inputPrefix) && m_deviceId.size() > inputPrefix.size()) {
			endpointId = m_deviceId.mid(inputPrefix.size()).toStdWString();
			isLoopback = false;
			useDefault = false;
		} else {
			qWarning() << Q_FUNC_INFO << "Unrecognized saved WASAPI device ID" << m_deviceId << "- falling back to default output (loopback)";
			useDefault = true;
			isLoopback = true;
		}

		HANDLE stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
		if (!stopEvent) {
			qCritical() << Q_FUNC_INFO << "CreateEventW failed:" << GetLastError();
			m_isEnabled = false;
			return;
		}
		m_stopEvent = stopEvent;

		{
			std::lock_guard<std::mutex> lock(m_bufferMutex);
			m_ringBuffer.reset();
		}

		std::promise<CaptureStartResult> readyPromise;
		std::future<CaptureStartResult> readyFuture = readyPromise.get_future();

		m_captureThread = std::thread(
			&WindowsSoundManager::captureThreadMain,
			this,
			std::move(endpointId),
			isLoopback,
			useDefault,
			std::move(readyPromise));

		const CaptureStartResult startResult = readyFuture.get();
		if (!startResult.ok) {
			stopCapture();
			setSampleRate(SoundVisualizerBase::kDefaultSampleRateHz);
			m_isEnabled = false;
			return;
		}

		setSampleRate(startResult.sampleRate);

		// setup update timer (40hz)
		m_timer.start(25);
	} else {
		stopCapture();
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
	{
		std::lock_guard<std::mutex> lock(m_bufferMutex);
		m_ringBuffer.copyLinearized(m_timeDomain.data());
	}
	m_fftAnalyzer.computeSpectrum(m_timeDomain.data(), m_fft);
}
