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
#include <mutex>
#include <system_error>

struct WindowsSoundManager::CaptureSession
{
	CaptureSession(size_t sampleCount, uint64_t gen, WindowsSoundManager* ownerPtr)
		: ringBuffer(sampleCount)
		, generation(gen)
		, owner(ownerPtr)
	{
	}

	~CaptureSession()
	{
		if (stopEvent)
			CloseHandle(static_cast<HANDLE>(stopEvent));
		if (reopenEvent)
			CloseHandle(static_cast<HANDLE>(reopenEvent));
		if (doneEvent)
			CloseHandle(static_cast<HANDLE>(doneEvent));
	}

	CaptureSession(const CaptureSession&) = delete;
	CaptureSession& operator=(const CaptureSession&) = delete;

	std::mutex bufferMutex;
	PrismatikMath::AudioRingBuffer ringBuffer;
	void* stopEvent{ nullptr };
	void* reopenEvent{ nullptr };
	void* doneEvent{ nullptr };
	uint64_t generation{ 0 };
	std::mutex ownerMutex;
	WindowsSoundManager* owner{ nullptr };
	std::atomic<bool> detached{ false };
};

namespace
{
	using SampleFormat = WindowsSoundManagerPolicy::SampleFormat;
	std::atomic<int> g_orphanedCaptureThreads{ 0 };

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
			std::lock_guard<std::mutex> lock(m_eventMutex);
			m_reopenEvent = nullptr;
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
				std::lock_guard<std::mutex> lock(m_eventMutex);
				if (m_reopenEvent)
					SetEvent(m_reopenEvent);
			}
			return S_OK;
		}

	private:
		std::atomic<ULONG> m_refCount{1};
		EDataFlow m_targetFlow;
		std::mutex m_eventMutex;
		HANDLE m_reopenEvent{nullptr};
	};

	struct ScopedNotificationRegistration
	{
		IMMDeviceEnumerator* enumerator{nullptr};
		ComPtr<DefaultDeviceNotificationClient> client;
		EDataFlow targetFlow{eAll};
		bool registered{false};

		void reset() noexcept
		{
			if (client)
				client->detach();
			if (registered && enumerator && client)
				enumerator->UnregisterEndpointNotificationCallback(client.get());
			registered = false;
			enumerator = nullptr;
			targetFlow = eAll;
			client.reset();
		}

		void attach(IMMDeviceEnumerator* enumPtr, EDataFlow flow, HANDLE reopenEvent, bool allowLog = true)
		{
			if (registered && enumerator == enumPtr && targetFlow == flow)
				return;
			reset();
			if (!enumPtr || !reopenEvent)
				return;
			ComPtr<DefaultDeviceNotificationClient> newClient(new DefaultDeviceNotificationClient(flow, reopenEvent));
			const HRESULT hr = enumPtr->RegisterEndpointNotificationCallback(newClient.get());
			if (SUCCEEDED(hr)) {
				enumerator = enumPtr;
				targetFlow = flow;
				client = std::move(newClient);
				registered = true;
			} else if (allowLog) {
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

	ComPtr<IMMDeviceEnumerator> createEnumerator(bool allowLog = true)
	{
		IMMDeviceEnumerator* rawEnumerator = nullptr;
		const HRESULT hr = CoCreateInstance(
			__uuidof(MMDeviceEnumerator),
			nullptr,
			CLSCTX_ALL,
			__uuidof(IMMDeviceEnumerator),
			reinterpret_cast<void**>(&rawEnumerator));
		if (FAILED(hr) || !rawEnumerator) {
			if (allowLog)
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

void WindowsSoundManager::stopCapture(unsigned long joinTimeoutMs)
{
	++m_captureGeneration;
	m_timer.stop();

	std::shared_ptr<CaptureSession> session = std::move(m_session);
	if (session) {
		{
			std::lock_guard<std::mutex> lock(session->ownerMutex);
			session->owner = nullptr;
		}
		if (session->stopEvent)
			SetEvent(static_cast<HANDLE>(session->stopEvent));
	}

	if (m_captureThread.joinable()) {
		const bool exited = (session && session->doneEvent)
			? (WaitForSingleObject(static_cast<HANDLE>(session->doneEvent), static_cast<DWORD>(joinTimeoutMs)) == WAIT_OBJECT_0)
			: false;
		if (exited) {
			m_captureThread.join();
		} else {
			qWarning() << Q_FUNC_INFO << "WASAPI capture thread did not stop within"
					   << joinTimeoutMs << "ms; detaching orphaned session";
			if (session) {
				// Increment before flipping detached so DoneEventGuard cannot underflow if
				// the thread finishes concurrently with detach().
				g_orphanedCaptureThreads.fetch_add(1, std::memory_order_acq_rel);
				session->detached.store(true, std::memory_order_release);
				if (session->doneEvent
					&& WaitForSingleObject(static_cast<HANDLE>(session->doneEvent), 0) == WAIT_OBJECT_0)
				{
					// Thread exited right as we detached; try to claim the decrement if DoneEventGuard missed it.
					if (session->detached.exchange(false, std::memory_order_acq_rel))
						g_orphanedCaptureThreads.fetch_sub(1, std::memory_order_acq_rel);
				}
			}
			m_captureThread.detach();
		}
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
		m_forceColorsUpdate = false;
		emit updateLedsColors(m_colors);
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
	initColors(static_cast<int>(m_colors.size()));
	m_forceColorsUpdate = false;
	emit updateLedsColors(m_colors);
}

void WindowsSoundManager::captureThreadMain(
	std::shared_ptr<CaptureSession> session,
	std::wstring endpointId,
	bool isLoopback,
	bool useDefault,
	std::promise<CaptureStartResult> readyPromise)
{
	const HANDLE stopEvent = static_cast<HANDLE>(session->stopEvent);
	const HANDLE reopenEvent = static_cast<HANDLE>(session->reopenEvent);
	const HANDLE doneEvent = static_cast<HANDLE>(session->doneEvent);
	const HANDLE waitHandles[2] = { stopEvent, reopenEvent };

	// Runs last on thread exit (after COM uninit & callback unregistration) so
	// stopCapture() can wait with a bounded timeout before joining or detaching.
	struct DoneEventGuard
	{
		std::shared_ptr<CaptureSession>& session;
		HANDLE handle;
		~DoneEventGuard()
		{
			if (handle)
				SetEvent(handle);
			if (session && session->detached.exchange(false, std::memory_order_acq_rel))
				g_orphanedCaptureThreads.fetch_sub(1, std::memory_order_acq_rel);
		}
	} doneGuard{ session, doneEvent };

	bool signaledReady = false;
	auto signalReady = [&readyPromise, &signaledReady](bool ok, unsigned int sampleRate = 0) {
		if (!signaledReady) {
			signaledReady = true;
			readyPromise.set_value({ ok, sampleRate });
		}
	};

	auto postCaptureState = [&session](bool active, unsigned int sampleRate) {
		std::lock_guard<std::mutex> lock(session->ownerMutex);
		if (!session->owner)
			return;
		WindowsSoundManager* owner = session->owner;
		const uint64_t gen = session->generation;
		QMetaObject::invokeMethod(owner, [owner, gen, active, sampleRate]() {
			owner->onCaptureStateChanged(gen, active, sampleRate);
		}, Qt::QueuedConnection);
	};

	struct ThreadExitGuard
	{
		std::shared_ptr<CaptureSession>& session;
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
				std::lock_guard<std::mutex> lock(session->ownerMutex);
				if (session->owner) {
					WindowsSoundManager* owner = session->owner;
					const uint64_t gen = session->generation;
					QMetaObject::invokeMethod(owner, [owner, gen]() {
						owner->onCaptureThreadExited(gen);
					}, Qt::QueuedConnection);
				}
			}
		}
	} exitGuard{ session, stopEvent, signaledReady, readyPromise };

	auto isStopSignaled = [stopEvent]() -> bool {
		return !stopEvent || WaitForSingleObject(stopEvent, 0) == WAIT_OBJECT_0;
	};
	// Suppress Qt logging once stop is signaled so an orphaned detached thread
	// never races on LogWriter::g_logWriter or destroyed Qt statics during exit.
	auto canLog = [&isStopSignaled]() -> bool {
		return !isStopSignaled();
	};

	ScopedComInit com(COINIT_MULTITHREADED);
	if (!com.ok()) {
		if (canLog())
			qCritical() << Q_FUNC_INFO << "CoInitializeEx(MTA) failed:" << formatHr(com.hr);
		signalReady(false);
		return;
	}

	ComPtr<IMMDeviceEnumerator> enumerator;
	ScopedNotificationRegistration notificationReg;

	auto ensureEnumerator = [&]() -> bool {
		if (enumerator)
			return true;
		enumerator = createEnumerator(canLog());
		return enumerator != nullptr;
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

		// Attach default-device notifications BEFORE GetDefaultAudioEndpoint() so a
		// default-device switch while Activate/Initialize/Start is in flight is not missed.
		if (useDef)
			notificationReg.attach(enumerator.get(), loopback ? eRender : eCapture, reopenEvent, canLog());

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
				if (canLog())
					qWarning() << Q_FUNC_INFO << "Selected WASAPI device is not active (state:" << state << "hr:" << formatHr(hr) << ")";
				return false;
			}

			IMMEndpoint* rawEndpoint = nullptr;
			hr = device->QueryInterface(__uuidof(IMMEndpoint), reinterpret_cast<void**>(&rawEndpoint));
			if (FAILED(hr) || !rawEndpoint) {
				if (canLog())
					qWarning() << Q_FUNC_INFO << "QueryInterface(IMMEndpoint) failed:" << formatHr(hr);
				return false;
			}
			ComPtr<IMMEndpoint> endpoint(rawEndpoint);

			EDataFlow flow = eAll;
			hr = endpoint->GetDataFlow(&flow);
			const EDataFlow expectedFlow = loopback ? eRender : eCapture;
			if (FAILED(hr) || flow != expectedFlow) {
				if (canLog())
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
			if (canLog())
				qWarning() << Q_FUNC_INFO << "Unsupported WASAPI mix format tag:" << mixFormat->wFormatTag << "bits:" << mixFormat->wBitsPerSample;
			return false;
		}

		// 100 ms buffer in 100-ns units (10,000 * 100)
		constexpr REFERENCE_TIME kBufferDuration = 1000000;
		const DWORD streamFlags = loopback ? AUDCLNT_STREAMFLAGS_LOOPBACK : 0;
		hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, streamFlags, kBufferDuration, 0, mixFormat.get(), nullptr);
		if (FAILED(hr)) {
			if (canLog())
				qWarning() << Q_FUNC_INFO << "IAudioClient::Initialize failed:" << formatHr(hr);
			return false;
		}

		IAudioCaptureClient* rawCaptureClient = nullptr;
		hr = client->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void**>(&rawCaptureClient));
		if (FAILED(hr) || !rawCaptureClient) {
			if (canLog())
				qWarning() << Q_FUNC_INFO << "IAudioClient::GetService(IAudioCaptureClient) failed:" << formatHr(hr);
			return false;
		}
		ComPtr<IAudioCaptureClient> captureClient(rawCaptureClient);

		if (isStopSignaled())
			return false;

		hr = client->Start();
		if (FAILED(hr)) {
			if (canLog())
				qWarning() << Q_FUNC_INFO << "IAudioClient::Start failed:" << formatHr(hr);
			return false;
		}

		if (!useDef)
			notificationReg.reset();

		outClient = std::move(client);
		outCaptureClient = std::move(captureClient);
		outMixFormat = std::move(mixFormat);
		outFormat = sampleFormat;
		return true;
	};

	bool loggedFallbackWarning = false;
	auto openConfiguredOrFallback = [&](
		ComPtr<IAudioClient>& outClient,
		ComPtr<IAudioCaptureClient>& outCaptureClient,
		UniqueWaveFormat& outMixFormat,
		SampleFormat& outFormat) -> bool
	{
		if (openAudioClient(endpointId, isLoopback, useDefault, outClient, outCaptureClient, outMixFormat, outFormat)) {
			loggedFallbackWarning = false;
			return true;
		}
		if (!useDefault) {
			if (!loggedFallbackWarning && canLog()) {
				qWarning() << Q_FUNC_INFO << "Failed to open selected WASAPI device - falling back to default output (loopback)";
				loggedFallbackWarning = true;
			}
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

	unsigned int lastNotifiedSampleRate = static_cast<unsigned int>(mixFormat->nSamplesPerSec);
	if (canLog())
		DEBUG_LOW_LEVEL << Q_FUNC_INFO << "WASAPI sample rate:" << lastNotifiedSampleRate << "chans:" << mixFormat->nChannels;
	signalReady(true, lastNotifiedSampleRate);

	int consecutiveFailures = 0;
	bool timerPausedForRecovery = false;
	ULONGLONG lastReopenResetTick = 0;

	while (!isStopSignaled()) {
		const WORD channels = mixFormat->nChannels;
		const ULONGLONG streamStartTick = GetTickCount64();
		ULONGLONG lastAudioTick = streamStartTick;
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
				if (canLog())
					DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Default WASAPI device changed; reopening capture stream";
				reopenRequested = true;
				break;
			}
			if (waitRes == WAIT_FAILED) {
				if (canLog())
					qCritical() << Q_FUNC_INFO << "WaitForMultipleObjects failed:" << GetLastError();
				audioClient->Stop();
				captureClient.reset();
				audioClient.reset();
				mixFormat.reset();
				resetEnumerator();
				{
					std::lock_guard<std::mutex> lock(session->bufferMutex);
					session->ringBuffer.reset();
				}
				return;
			}

			UINT32 packetFrames = 0;
			HRESULT hr = captureClient->GetNextPacketSize(&packetFrames);
			if (FAILED(hr)) {
				if (canLog())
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
					if (canLog())
						qWarning() << Q_FUNC_INFO << "GetBuffer failed:" << formatHr(hr);
					captureError = true;
					lastErrorHr = static_cast<uint32_t>(hr);
					break;
				}

				if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0 || !data) {
					std::lock_guard<std::mutex> lock(session->bufferMutex);
					session->ringBuffer.pushSilence(numFrames);
				} else if (numFrames > 0) {
					{
						std::lock_guard<std::mutex> lock(session->bufferMutex);
						pushDecodedSamples(session->ringBuffer, sampleFormat, data, numFrames, channels);
					}
					lastAudioTick = GetTickCount64();
					ringHasAudio = true;
				}

				hr = captureClient->ReleaseBuffer(numFrames);
				if (FAILED(hr)) {
					if (canLog())
						qWarning() << Q_FUNC_INFO << "ReleaseBuffer failed:" << formatHr(hr);
					captureError = true;
					lastErrorHr = static_cast<uint32_t>(hr);
					break;
				}

				hr = captureClient->GetNextPacketSize(&packetFrames);
				if (FAILED(hr)) {
					if (canLog())
						qWarning() << Q_FUNC_INFO << "GetNextPacketSize failed:" << formatHr(hr);
					captureError = true;
					lastErrorHr = static_cast<uint32_t>(hr);
					break;
				}
			}

			if (captureError)
				break;

			const ULONGLONG nowTick = GetTickCount64();
			if (consecutiveFailures > 0
				&& WindowsSoundManagerPolicy::shouldResetFailureCount(static_cast<uint64_t>(nowTick - streamStartTick)))
			{
				consecutiveFailures = 0;
			}

			// Loopback endpoints stop emitting packets when playback pauses; clear stale samples.
			if (ringHasAudio && (nowTick - lastAudioTick) >= 100) {
				std::lock_guard<std::mutex> lock(session->bufferMutex);
				session->ringBuffer.reset();
				ringHasAudio = false;
			}
		}

		audioClient->Stop();
		captureClient.reset();
		audioClient.reset();
		mixFormat.reset();
		{
			std::lock_guard<std::mutex> lock(session->bufferMutex);
			session->ringBuffer.reset();
		}

		if (isStopSignaled() || (!reopenRequested && !captureError))
			break;

		// Only allow an immediate zero-delay reopen when a healthy stream was invalidated
		// or the Windows default device changed; repeated immediate failures escalate backoff.
		if (reopenRequested) {
			if (WindowsSoundManagerPolicy::shouldResetFailureCount(static_cast<uint64_t>(GetTickCount64() - streamStartTick)))
				consecutiveFailures = 0;
			else
				++consecutiveFailures;
		} else {
			const bool allowImmediate = (consecutiveFailures == 0)
				&& (WindowsSoundManagerPolicy::classifyWasapiError(lastErrorHr)
					== WindowsSoundManagerPolicy::ErrorAction::ReopenImmediately);
			if (!allowImmediate)
				++consecutiveFailures;
		}

		while (!isStopSignaled()) {
			const uint32_t delayMs = WindowsSoundManagerPolicy::reopenBackoffMs(consecutiveFailures);
			if (delayMs > 0) {
				// Defer pausing the timer and clearing LEDs until recovery takes multiple attempts
				// so a brief device switch does not cause a visible blank flash.
				if (!timerPausedForRecovery && consecutiveFailures >= 2) {
					timerPausedForRecovery = true;
					postCaptureState(false, 0);
				}
				const DWORD backoffWait = WaitForMultipleObjects(2, waitHandles, FALSE, delayMs);
				if (backoffWait == WAIT_OBJECT_0)
					break;
				if (backoffWait == WAIT_OBJECT_0 + 1) {
					const ULONGLONG nowTick = GetTickCount64();
					if (lastReopenResetTick == 0
						|| WindowsSoundManagerPolicy::shouldResetFailureCount(static_cast<uint64_t>(nowTick - lastReopenResetTick)))
					{
						consecutiveFailures = 0;
						lastReopenResetTick = nowTick;
					}
				}
				if (backoffWait == WAIT_FAILED) {
					if (canLog())
						qCritical() << Q_FUNC_INFO << "WaitForMultipleObjects(backoff) failed:" << GetLastError();
					resetEnumerator();
					return;
				}
			}

			if (openConfiguredOrFallback(audioClient, captureClient, mixFormat, sampleFormat)) {
				// Count this reopen cycle; consecutiveFailures resets once the stream stays healthy
				// for kHealthyStreamResetMs so immediate post-open failures cannot spin at 0 ms.
				if (consecutiveFailures == 0)
					consecutiveFailures = 1;
				const unsigned int newRate = static_cast<unsigned int>(mixFormat->nSamplesPerSec);
				if (timerPausedForRecovery || newRate != lastNotifiedSampleRate) {
					if (canLog())
						DEBUG_LOW_LEVEL << Q_FUNC_INFO << "WASAPI stream reopened; sample rate:" << newRate << "chans:" << mixFormat->nChannels;
					postCaptureState(true, newRate);
					lastNotifiedSampleRate = newRate;
				}
				timerPausedForRecovery = false;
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

		if (g_orphanedCaptureThreads.load(std::memory_order_acquire) > 0) {
			qWarning() << Q_FUNC_INFO << "Previous WASAPI capture thread is still exiting; deferring restart";
			m_isEnabled = false;
			return;
		}

		const WindowsSoundManagerPolicy::ParsedDeviceId parsed =
			WindowsSoundManagerPolicy::parseWasapiDeviceId(m_deviceId);
		if (!parsed.recognized) {
			qWarning() << Q_FUNC_INFO << "Unrecognized saved WASAPI device ID" << m_deviceId
					   << "- falling back to default output (loopback)";
		}

		const uint64_t generation = ++m_captureGeneration;
		auto session = std::make_shared<CaptureSession>(SoundManagerBase::fftSize() * 2, generation, this);

		session->stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
		session->reopenEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		session->doneEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
		if (!session->stopEvent || !session->reopenEvent || !session->doneEvent) {
			qCritical() << Q_FUNC_INFO << "CreateEventW failed:" << GetLastError();
			m_isEnabled = false;
			return;
		}

		m_session = session;

		std::promise<CaptureStartResult> readyPromise;
		std::future<CaptureStartResult> readyFuture = readyPromise.get_future();

		try {
			m_captureThread = std::thread(
				&WindowsSoundManager::captureThreadMain,
				session,
				parsed.endpointId.toStdWString(),
				parsed.isLoopback,
				parsed.useDefault,
				std::move(readyPromise));
		} catch (const std::system_error& e) {
			qCritical() << Q_FUNC_INFO << "Failed to start WASAPI capture thread:" << e.what();
			stopCapture();
			m_isEnabled = false;
			return;
		}

		if (readyFuture.wait_for(std::chrono::seconds(5)) != std::future_status::ready) {
			qWarning() << Q_FUNC_INFO << "Timed out waiting for WASAPI capture thread initialization";
			stopCapture(250);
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
	std::shared_ptr<CaptureSession> session = m_session;
	if (session) {
		std::lock_guard<std::mutex> lock(session->bufferMutex);
		session->ringBuffer.copyLinearized(m_timeDomain.data());
	} else {
		std::fill(m_timeDomain.begin(), m_timeDomain.end(), 0.0f);
	}
	m_fftAnalyzer.computeSpectrum(m_timeDomain.data(), m_fft);
}
