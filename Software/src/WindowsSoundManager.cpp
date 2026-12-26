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
#include "WindowsSoundManagerPolicy.hpp"
#include "debug.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <propsys.h>

#include <QMetaObject>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <memory>
#include <system_error>

namespace
{
	using SampleFormat = WindowsSoundManagerPolicy::SampleFormat;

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

	QString formatHr(HRESULT hr)
	{
		return QString::asprintf("0x%08lX", static_cast<unsigned long>(static_cast<uint32_t>(hr)));
	}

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

	class DefaultDeviceNotificationClient final : public IMMNotificationClient
	{
	public:
		DefaultDeviceNotificationClient(EDataFlow targetFlow, HANDLE reopenEvent)
			: m_targetFlow(targetFlow)
			, m_reopenEvent(reopenEvent)
		{
		}

		void detach() noexcept
		{
			m_reopenEvent.store(nullptr, std::memory_order_release);
		}

		ULONG STDMETHODCALLTYPE AddRef() override
		{
			return static_cast<ULONG>(m_refCount.fetch_add(1, std::memory_order_relaxed) + 1);
		}

		ULONG STDMETHODCALLTYPE Release() override
		{
			const ULONG count = static_cast<ULONG>(m_refCount.fetch_sub(1, std::memory_order_acq_rel) - 1);
			if (count == 0)
				delete this;
			return count;
		}

		HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override
		{
			if (!ppvObject)
				return E_POINTER;
			if (guidEquals(riid, __uuidof(IUnknown)) || guidEquals(riid, __uuidof(IMMNotificationClient))) {
				*ppvObject = static_cast<IMMNotificationClient*>(this);
				AddRef();
				return S_OK;
			}
			*ppvObject = nullptr;
			return E_NOINTERFACE;
		}

		HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
		HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
		HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }
		HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }

		HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override
		{
			if (flow == m_targetFlow && role == eConsole) {
				HANDLE eventHandle = m_reopenEvent.load(std::memory_order_acquire);
				if (eventHandle)
					SetEvent(eventHandle);
			}
			return S_OK;
		}

	private:
		std::atomic<ULONG> m_refCount{1};
		EDataFlow m_targetFlow;
		std::atomic<HANDLE> m_reopenEvent{nullptr};
	};

	struct ScopedNotificationRegistration
	{
		IMMDeviceEnumerator* enumerator{nullptr};
		ComPtr<DefaultDeviceNotificationClient> client;
		bool registered{false};

		void reset() noexcept
		{
			if (client)
				client->detach();
			if (registered && enumerator && client)
				enumerator->UnregisterEndpointNotificationCallback(client.get());
			registered = false;
			enumerator = nullptr;
			client.reset();
		}

		void attach(IMMDeviceEnumerator* enumPtr, EDataFlow targetFlow, HANDLE reopenEvent)
		{
			reset();
			if (!enumPtr || !reopenEvent)
				return;
			ComPtr<DefaultDeviceNotificationClient> newClient(new DefaultDeviceNotificationClient(targetFlow, reopenEvent));
			const HRESULT hr = enumPtr->RegisterEndpointNotificationCallback(newClient.get());
			if (SUCCEEDED(hr)) {
				enumerator = enumPtr;
				client = std::move(newClient);
				registered = true;
			} else {
				qWarning() << Q_FUNC_INFO << "RegisterEndpointNotificationCallback failed:" << formatHr(hr);
			}
		}

		~ScopedNotificationRegistration() { reset(); }
	};

	SampleFormat detectSampleFormat(const WAVEFORMATEX* wfx)
	{
		if (!wfx)
			return SampleFormat::Unknown;

		WindowsSoundManagerPolicy::WaveFormatDescriptor desc;
		desc.formatTag = wfx->wFormatTag;
		desc.channels = wfx->nChannels;
		desc.bitsPerSample = wfx->wBitsPerSample;
		desc.blockAlign = wfx->nBlockAlign;
		desc.cbSize = wfx->cbSize;

		if (wfx->wFormatTag == WAVE_FORMAT_EXTENSIBLE
			&& wfx->cbSize >= (sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX)))
		{
			const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(wfx);
			desc.isSubFormatIeeeFloat = guidEquals(ext->SubFormat, kSubFormatIeeeFloat);
			desc.isSubFormatPcm = guidEquals(ext->SubFormat, kSubFormatPcm);
		}

		return WindowsSoundManagerPolicy::detectSampleFormat(desc);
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
			qCritical() << Q_FUNC_INFO << "CoCreateInstance(MMDeviceEnumerator) failed:" << formatHr(hr);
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
	m_isRequested = false;
}

std::vector<WindowsSoundManager::WasapiDevice> WindowsSoundManager::enumerateDevices() const
{
	std::vector<WasapiDevice> devices;

	ScopedComInit com(COINIT_APARTMENTTHREADED);
	if (!com.ok()) {
		qCritical() << Q_FUNC_INFO << "CoInitializeEx failed:" << formatHr(com.hr);
		return devices;
	}

	ComPtr<IMMDeviceEnumerator> enumerator = createEnumerator();
	if (!enumerator)
		return devices;

	auto collectFlow = [&devices, &enumerator](EDataFlow flow, bool isLoopback) {
		IMMDeviceCollection* rawCollection = nullptr;
		HRESULT hr = enumerator->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &rawCollection);
		if (FAILED(hr) || !rawCollection) {
			qWarning() << Q_FUNC_INFO << "EnumAudioEndpoints failed:" << formatHr(hr);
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
	++m_captureGeneration;
	m_timer.stop();

	if (m_stopEvent)
		SetEvent(static_cast<HANDLE>(m_stopEvent));

	if (m_captureThread.joinable())
		m_captureThread.join();

	if (m_stopEvent) {
		CloseHandle(static_cast<HANDLE>(m_stopEvent));
		m_stopEvent = nullptr;
	}
	if (m_reopenEvent) {
		CloseHandle(static_cast<HANDLE>(m_reopenEvent));
		m_reopenEvent = nullptr;
	}

	{
		std::lock_guard<std::mutex> lock(m_bufferMutex);
		m_ringBuffer.reset();
	}
	if (m_fft)
		std::fill_n(m_fft, fftSize(), 0.0f);
}

void WindowsSoundManager::onCaptureStateChanged(uint64_t generation, bool active, unsigned int sampleRate)
{
	if (generation != m_captureGeneration || !m_isEnabled)
		return;

	if (active) {
		setSampleRate(sampleRate);
		if (!m_timer.isActive())
			m_timer.start(25);
	} else {
		m_timer.stop();
		if (m_fft)
			std::fill_n(m_fft, fftSize(), 0.0f);
		initColors(static_cast<int>(m_colors.size()));
		updateColors();
	}
}

void WindowsSoundManager::onCaptureThreadExited(uint64_t generation)
{
	if (generation != m_captureGeneration || !m_isEnabled)
		return;

	stopCapture();
	setSampleRate(SoundVisualizerBase::kDefaultSampleRateHz);
	m_isEnabled = false;
	if (m_visualizer)
		m_visualizer->stop();
}

void WindowsSoundManager::captureThreadMain(
	std::wstring endpointId,
	bool isLoopback,
	bool useDefault,
	uint64_t generation,
	std::promise<CaptureStartResult> readyPromise)
{
	const HANDLE stopEvent = static_cast<HANDLE>(m_stopEvent);
	const HANDLE reopenEvent = static_cast<HANDLE>(m_reopenEvent);
	const HANDLE waitHandles[2] = { stopEvent, reopenEvent };

	bool signaledReady = false;
	auto signalReady = [&readyPromise, &signaledReady](bool ok, unsigned int sampleRate = 0) {
		if (!signaledReady) {
			signaledReady = true;
			readyPromise.set_value({ ok, sampleRate });
		}
	};

	auto postCaptureState = [this, generation](bool active, unsigned int sampleRate) {
		QMetaObject::invokeMethod(this, [this, generation, active, sampleRate]() {
			onCaptureStateChanged(generation, active, sampleRate);
		}, Qt::QueuedConnection);
	};

	struct ThreadExitGuard
	{
		WindowsSoundManager* self;
		uint64_t generation;
		HANDLE stopEvent;
		bool& signaledReady;
		std::promise<CaptureStartResult>& readyPromise;

		~ThreadExitGuard()
		{
			if (!signaledReady) {
				signaledReady = true;
				readyPromise.set_value({ false, 0 });
				return;
			}
			if (stopEvent && WaitForSingleObject(stopEvent, 0) != WAIT_OBJECT_0) {
				QMetaObject::invokeMethod(self, [s = self, gen = generation]() {
					s->onCaptureThreadExited(gen);
				}, Qt::QueuedConnection);
			}
		}
	} exitGuard{ this, generation, stopEvent, signaledReady, readyPromise };

	auto isStopSignaled = [stopEvent]() -> bool {
		return !stopEvent || WaitForSingleObject(stopEvent, 0) == WAIT_OBJECT_0;
	};

	ScopedComInit com(COINIT_MULTITHREADED);
	if (!com.ok()) {
		qCritical() << Q_FUNC_INFO << "CoInitializeEx(MTA) failed:" << formatHr(com.hr);
		signalReady(false);
		return;
	}

	ComPtr<IMMDeviceEnumerator> enumerator;
	ScopedNotificationRegistration notificationReg;

	auto ensureEnumerator = [&]() -> bool {
		if (enumerator)
			return true;
		enumerator = createEnumerator();
		if (!enumerator)
			return false;
		if (useDefault)
			notificationReg.attach(enumerator.get(), isLoopback ? eRender : eCapture, reopenEvent);
		return true;
	};

	auto resetEnumerator = [&]() {
		notificationReg.reset();
		enumerator.reset();
	};

	auto openAudioClient = [&](
		const std::wstring& devId,
		bool loopback,
		bool useDef,
		ComPtr<IAudioClient>& outClient,
		ComPtr<IAudioCaptureClient>& outCaptureClient,
		UniqueWaveFormat& outMixFormat,
		SampleFormat& outFormat) -> bool
	{
		if (isStopSignaled() || !ensureEnumerator())
			return false;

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
				qWarning() << Q_FUNC_INFO << "Selected WASAPI device is not active (state:" << state << "hr:" << formatHr(hr) << ")";
				return false;
			}

			IMMEndpoint* rawEndpoint = nullptr;
			hr = device->QueryInterface(__uuidof(IMMEndpoint), reinterpret_cast<void**>(&rawEndpoint));
			if (FAILED(hr) || !rawEndpoint) {
				qWarning() << Q_FUNC_INFO << "QueryInterface(IMMEndpoint) failed:" << formatHr(hr);
				return false;
			}
			ComPtr<IMMEndpoint> endpoint(rawEndpoint);

			EDataFlow flow = eAll;
			hr = endpoint->GetDataFlow(&flow);
			const EDataFlow expectedFlow = loopback ? eRender : eCapture;
			if (FAILED(hr) || flow != expectedFlow) {
				qWarning() << Q_FUNC_INFO << "Selected WASAPI endpoint flow mismatch (expected:" << expectedFlow << "actual:" << flow << "hr:" << formatHr(hr) << ")";
				return false;
			}
		}

		if (isStopSignaled())
			return false;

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
			qWarning() << Q_FUNC_INFO << "IAudioClient::Initialize failed:" << formatHr(hr);
			return false;
		}

		IAudioCaptureClient* rawCaptureClient = nullptr;
		hr = client->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void**>(&rawCaptureClient));
		if (FAILED(hr) || !rawCaptureClient) {
			qWarning() << Q_FUNC_INFO << "IAudioClient::GetService(IAudioCaptureClient) failed:" << formatHr(hr);
			return false;
		}
		ComPtr<IAudioCaptureClient> captureClient(rawCaptureClient);

		if (isStopSignaled())
			return false;

		hr = client->Start();
		if (FAILED(hr)) {
			qWarning() << Q_FUNC_INFO << "IAudioClient::Start failed:" << formatHr(hr);
			return false;
		}

		outClient = std::move(client);
		outCaptureClient = std::move(captureClient);
		outMixFormat = std::move(mixFormat);
		outFormat = sampleFormat;
		return true;
	};

	auto openConfiguredOrFallback = [&](
		ComPtr<IAudioClient>& outClient,
		ComPtr<IAudioCaptureClient>& outCaptureClient,
		UniqueWaveFormat& outMixFormat,
		SampleFormat& outFormat) -> bool
	{
		if (openAudioClient(endpointId, isLoopback, useDefault, outClient, outCaptureClient, outMixFormat, outFormat))
			return true;
		if (!useDefault) {
			qWarning() << Q_FUNC_INFO << "Failed to open selected WASAPI device - falling back to default output (loopback)";
			return openAudioClient(std::wstring(), true, true, outClient, outCaptureClient, outMixFormat, outFormat);
		}
		return false;
	};

	ComPtr<IAudioClient> audioClient;
	ComPtr<IAudioCaptureClient> captureClient;
	UniqueWaveFormat mixFormat;
	SampleFormat sampleFormat = SampleFormat::Unknown;

	if (!openConfiguredOrFallback(audioClient, captureClient, mixFormat, sampleFormat)) {
		resetEnumerator();
		signalReady(false);
		return;
	}

	DEBUG_LOW_LEVEL << Q_FUNC_INFO << "WASAPI sample rate:" << mixFormat->nSamplesPerSec << "chans:" << mixFormat->nChannels;
	signalReady(true, static_cast<unsigned int>(mixFormat->nSamplesPerSec));

	int consecutiveFailures = 0;
	bool timerPausedForRecovery = false;

	while (!isStopSignaled()) {
		const WORD channels = mixFormat->nChannels;
		ULONGLONG lastAudioTick = GetTickCount64();
		bool ringHasAudio = false;
		bool reopenRequested = false;
		bool captureError = false;
		uint32_t lastErrorHr = 0;

		while (true) {
			const DWORD waitRes = WaitForMultipleObjects(2, waitHandles, FALSE, 10);
			if (waitRes == WAIT_OBJECT_0) {
				break;
			}
			if (waitRes == WAIT_OBJECT_0 + 1) {
				DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Default WASAPI device changed; reopening capture stream";
				reopenRequested = true;
				break;
			}
			if (waitRes == WAIT_FAILED) {
				qCritical() << Q_FUNC_INFO << "WaitForMultipleObjects failed:" << GetLastError();
				audioClient->Stop();
				captureClient.reset();
				audioClient.reset();
				mixFormat.reset();
				resetEnumerator();
				{
					std::lock_guard<std::mutex> lock(m_bufferMutex);
					m_ringBuffer.reset();
				}
				return;
			}

			UINT32 packetFrames = 0;
			HRESULT hr = captureClient->GetNextPacketSize(&packetFrames);
			if (FAILED(hr)) {
				qWarning() << Q_FUNC_INFO << "GetNextPacketSize failed:" << formatHr(hr);
				captureError = true;
				lastErrorHr = static_cast<uint32_t>(hr);
				break;
			}

			while (packetFrames > 0) {
				BYTE* data = nullptr;
				UINT32 numFrames = 0;
				DWORD flags = 0;
				hr = captureClient->GetBuffer(&data, &numFrames, &flags, nullptr, nullptr);
				if (hr == AUDCLNT_S_BUFFER_EMPTY)
					break;
				if (FAILED(hr)) {
					qWarning() << Q_FUNC_INFO << "GetBuffer failed:" << formatHr(hr);
					captureError = true;
					lastErrorHr = static_cast<uint32_t>(hr);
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

				hr = captureClient->ReleaseBuffer(numFrames);
				if (FAILED(hr)) {
					qWarning() << Q_FUNC_INFO << "ReleaseBuffer failed:" << formatHr(hr);
					captureError = true;
					lastErrorHr = static_cast<uint32_t>(hr);
					break;
				}

				hr = captureClient->GetNextPacketSize(&packetFrames);
				if (FAILED(hr)) {
					qWarning() << Q_FUNC_INFO << "GetNextPacketSize failed:" << formatHr(hr);
					captureError = true;
					lastErrorHr = static_cast<uint32_t>(hr);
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
		captureClient.reset();
		audioClient.reset();
		mixFormat.reset();
		{
			std::lock_guard<std::mutex> lock(m_bufferMutex);
			m_ringBuffer.reset();
		}

		if (isStopSignaled() || (!reopenRequested && !captureError))
			break;

		if (reopenRequested) {
			consecutiveFailures = 0;
		} else if (WindowsSoundManagerPolicy::classifyWasapiError(lastErrorHr)
			== WindowsSoundManagerPolicy::ErrorAction::ReopenWithBackoff)
		{
			++consecutiveFailures;
		}

		while (!isStopSignaled()) {
			const uint32_t delayMs = WindowsSoundManagerPolicy::reopenBackoffMs(consecutiveFailures);
			if (delayMs > 0) {
				if (!timerPausedForRecovery) {
					timerPausedForRecovery = true;
					postCaptureState(false, 0);
				}
				const DWORD backoffWait = WaitForMultipleObjects(2, waitHandles, FALSE, delayMs);
				if (backoffWait == WAIT_OBJECT_0)
					break;
				if (backoffWait == WAIT_OBJECT_0 + 1)
					consecutiveFailures = 0;
				if (backoffWait == WAIT_FAILED) {
					qCritical() << Q_FUNC_INFO << "WaitForMultipleObjects(backoff) failed:" << GetLastError();
					resetEnumerator();
					return;
				}
			}

			if (openConfiguredOrFallback(audioClient, captureClient, mixFormat, sampleFormat)) {
				consecutiveFailures = 0;
				timerPausedForRecovery = false;
				DEBUG_LOW_LEVEL << Q_FUNC_INFO << "WASAPI stream reopened; sample rate:" << mixFormat->nSamplesPerSec << "chans:" << mixFormat->nChannels;
				postCaptureState(true, static_cast<unsigned int>(mixFormat->nSamplesPerSec));
				break;
			}

			// Recreate enumerator on repeated failure so Audiosrv restarts recover cleanly.
			resetEnumerator();
			++consecutiveFailures;
		}
	}

	resetEnumerator();
}

void WindowsSoundManager::start(bool isEnabled)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << isEnabled;

	m_isRequested = isEnabled;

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

		const WindowsSoundManagerPolicy::ParsedDeviceId parsed =
			WindowsSoundManagerPolicy::parseWasapiDeviceId(m_deviceId);
		if (!parsed.recognized) {
			qWarning() << Q_FUNC_INFO << "Unrecognized saved WASAPI device ID" << m_deviceId
					   << "- falling back to default output (loopback)";
		}

		HANDLE stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
		if (!stopEvent) {
			qCritical() << Q_FUNC_INFO << "CreateEventW(stop) failed:" << GetLastError();
			m_isEnabled = false;
			return;
		}
		HANDLE reopenEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		if (!reopenEvent) {
			qCritical() << Q_FUNC_INFO << "CreateEventW(reopen) failed:" << GetLastError();
			CloseHandle(stopEvent);
			m_isEnabled = false;
			return;
		}
		m_stopEvent = stopEvent;
		m_reopenEvent = reopenEvent;
		const uint64_t generation = ++m_captureGeneration;

		{
			std::lock_guard<std::mutex> lock(m_bufferMutex);
			m_ringBuffer.reset();
		}

		std::promise<CaptureStartResult> readyPromise;
		std::future<CaptureStartResult> readyFuture = readyPromise.get_future();

		try {
			m_captureThread = std::thread(
				&WindowsSoundManager::captureThreadMain,
				this,
				parsed.endpointId.toStdWString(),
				parsed.isLoopback,
				parsed.useDefault,
				generation,
				std::move(readyPromise));
		} catch (const std::system_error& e) {
			qCritical() << Q_FUNC_INFO << "Failed to start WASAPI capture thread:" << e.what();
			stopCapture();
			m_isEnabled = false;
			return;
		}

		if (readyFuture.wait_for(std::chrono::seconds(5)) != std::future_status::ready) {
			qWarning() << Q_FUNC_INFO << "Timed out waiting for WASAPI capture thread initialization";
			stopCapture();
			setSampleRate(SoundVisualizerBase::kDefaultSampleRateHz);
			m_isEnabled = false;
			return;
		}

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
