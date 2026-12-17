/*
* DDGrabber.cpp
*
*	Created on: 21.12.2018
*		Project: Lightpack
*
*	Copyright (c) 2014 Patrick Siegler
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

#include "DDuplGrabber.hpp"
#include "SystemSession.hpp"
#include "debug.h"

#ifdef DDUPL_GRAB_SUPPORT
#include <comdef.h>
#include <dxgi1_2.h>
#include <d3d11.h>
#include <algorithm>
_COM_SMARTPTR_TYPEDEF(IDXGIOutput, __uuidof(IDXGIOutput));
_COM_SMARTPTR_TYPEDEF(IDXGIOutput1, __uuidof(IDXGIOutput1));
_COM_SMARTPTR_TYPEDEF(IDXGIOutputDuplication, __uuidof(IDXGIOutputDuplication));
_COM_SMARTPTR_TYPEDEF(IDXGIResource, __uuidof(IDXGIResource));
_COM_SMARTPTR_TYPEDEF(IDXGISurface1, __uuidof(IDXGISurface1));
_COM_SMARTPTR_TYPEDEF(ID3D11Device, __uuidof(ID3D11Device));
_COM_SMARTPTR_TYPEDEF(ID3D11DeviceContext, __uuidof(ID3D11DeviceContext));
_COM_SMARTPTR_TYPEDEF(ID3D11Texture2D, __uuidof(ID3D11Texture2D));
_COM_SMARTPTR_TYPEDEF(ID3D11ShaderResourceView, __uuidof(ID3D11ShaderResourceView));


typedef HRESULT(WINAPI *CreateDXGIFactory1Func)(REFIID riid, _Out_ void **ppFactory);
typedef HRESULT(WINAPI *D3D11CreateDeviceFunc)(
	_In_opt_ IDXGIAdapter* pAdapter,
	D3D_DRIVER_TYPE DriverType,
	HMODULE Software,
	UINT Flags,
	_In_reads_opt_(FeatureLevels) CONST D3D_FEATURE_LEVEL* pFeatureLevels,
	UINT FeatureLevels,
	UINT SDKVersion,
	_Out_opt_ ID3D11Device** ppDevice,
	_Out_opt_ D3D_FEATURE_LEVEL* pFeatureLevel,
	_Out_opt_ ID3D11DeviceContext** ppImmediateContext);

#define ACQUIRE_TIMEOUT_INTERVAL 0 // timing is done via the timer freqency, so we don't wait again
#define THREAD_DESTRUCTION_WAIT_TIMEOUT 3000
#define THREAD_REALLOCATE_WAIT_TIMEOUT 5000

namespace {
	// 0 = /1 (no scaling)
	// 1 = /2
	// 2 = /4
	// 3 = /8 (best value for now)
	// 4+ seems to be counter-productive
	static const uint8_t DownscaleMipLevel = 3;

	struct ScopedFrameRelease
	{
		explicit ScopedFrameRelease(IDXGIOutputDuplication* dup = nullptr)
			: duplication(dup)
		{}

		~ScopedFrameRelease()
		{
			releaseNow();
		}

		void attach(IDXGIOutputDuplication* dup)
		{
			duplication = dup;
		}

		void releaseNow()
		{
			if (duplication) {
				duplication->ReleaseFrame();
				duplication = nullptr;
			}
		}

		IDXGIOutputDuplication* duplication{nullptr};
	};
}

struct DDuplScreenData
{
	DDuplScreenData(IDXGIOutputPtr _output, IDXGIOutputDuplicationPtr _duplication, ID3D11DevicePtr _device, ID3D11DeviceContextPtr _context)
		: output(_output), duplication(_duplication), device(_device), context(_context)
	{}

	IDXGIOutputPtr output{nullptr};
	IDXGIOutputDuplicationPtr duplication{nullptr};
	ID3D11DevicePtr device{nullptr};
	ID3D11DeviceContextPtr context{nullptr};

	ID3D11Texture2DPtr textureCopy{nullptr};
	DXGI_MAPPED_RECT surfaceMap;
};

DWORD WINAPI DDuplGrabberThreadProc(LPVOID arg) {
	DDuplGrabber* _this = (DDuplGrabber*)arg;
	DWORD errorcode;

	while (true) {
		if (WAIT_OBJECT_0 == (errorcode = WaitForSingleObject(_this->m_threadEvent, INFINITE))) {
			switch (_this->m_threadCommand) {
			case Exit:
				SetEvent(_this->m_threadReturnEvent);
				return 0;
			case Reallocate:
				_this->m_threadReallocateResult = _this->_reallocate(_this->m_threadReallocateArg);
				break;
			}
			SetEvent(_this->m_threadReturnEvent);
		}
	}
}

DDuplGrabber::DDuplGrabber(QObject * parent, GrabberContext *context)
	: GrabberBase(parent, context),
	m_factory(nullptr),
	m_adapters(),
	m_cachedScreensWithWidgets(),
	m_state(Uninitialized),
	m_lastRetryCheck(0),
	m_lastEmptyOutputCheck(0),
	m_adaptersDirty(false),
	m_dllsInitialized(false),
	m_threadCommandPending(false),
	m_pendingDisplayReset(false),
	m_createDXGIFactory1Func(NULL),
	m_D3D11CreateDeviceFunc(NULL),
	m_dxgiDll(NULL),
	m_d3d11Dll(NULL),
	m_thread(NULL),
	m_threadEvent(NULL),
	m_threadReturnEvent(NULL),
	m_threadCommand(Exit),
	m_threadReallocateArg(),
	m_threadReallocateResult(false),
	m_isSessionLocked(false)
{
}

DDuplGrabber::~DDuplGrabber()
{
	bool threadExitedCleanly = (m_thread == NULL);
	if (m_thread) {
		if (m_threadCommandPending) {
			if (WAIT_OBJECT_0 == WaitForSingleObject(m_threadReturnEvent, THREAD_DESTRUCTION_WAIT_TIMEOUT)) {
				m_threadCommandPending = false;
			}
		}
		if (!m_threadCommandPending) {
			m_threadCommand = Exit;
			if (runThreadCommand(THREAD_DESTRUCTION_WAIT_TIMEOUT)) {
				if (WAIT_OBJECT_0 == WaitForSingleObject(m_thread, THREAD_DESTRUCTION_WAIT_TIMEOUT)) {
					threadExitedCleanly = true;
				}
			}
		} else {
			qWarning(Q_FUNC_INFO " worker thread still busy during destruction");
		}
		CloseHandle(m_thread);
		m_thread = NULL;
	}

	if (threadExitedCleanly) {
		freeScreens();

		// release adapters and factory before unloading libraries
		m_adapters.clear();
		m_factory = nullptr;

		if (m_threadEvent)
			CloseHandle(m_threadEvent);
		if (m_threadReturnEvent)
			CloseHandle(m_threadReturnEvent);

		if (m_dxgiDll)
			FreeLibrary(m_dxgiDll);
		if (m_d3d11Dll)
			FreeLibrary(m_d3d11Dll);
	} else {
		qWarning(Q_FUNC_INFO " detaching stuck worker thread resources cleanly on shutdown");
	}
}

bool DDuplGrabber::init()
{
	if (m_state == Unavailable)
		return false;

	if (!m_dllsInitialized) {
		const ULONGLONG nowMs = GetTickCount64();
		if (m_state == TransientError && !DDuplRecovery::shouldRetryAllocation(m_state, nowMs, m_lastRetryCheck))
			return false;

#ifndef LOAD_LIBRARY_SEARCH_SYSTEM32
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x00000800
#endif
		if (!m_dxgiDll)
			m_dxgiDll = LoadLibraryExW(L"dxgi.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
		if (!m_d3d11Dll)
			m_d3d11Dll = LoadLibraryExW(L"d3d11.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
		if (!m_dxgiDll || !m_d3d11Dll) {
			m_state = Unavailable;
			return false;
		}

		m_createDXGIFactory1Func = GetProcAddress(m_dxgiDll, "CreateDXGIFactory1");
		m_D3D11CreateDeviceFunc = GetProcAddress(m_d3d11Dll, "D3D11CreateDevice");
		if (!m_createDXGIFactory1Func || !m_D3D11CreateDeviceFunc) {
			m_state = Unavailable;
			return false;
		}

		if (NULL == (m_threadEvent = CreateEventW(NULL, FALSE, FALSE, NULL))) {
			qCritical(Q_FUNC_INFO " unable to create threadEvent");
			m_state = TransientError;
			m_lastRetryCheck = nowMs;
			return false;
		}

		if (NULL == (m_threadReturnEvent = CreateEventW(NULL, FALSE, FALSE, NULL))) {
			qCritical(Q_FUNC_INFO " unable to create threadReturnEvent");
			CloseHandle(m_threadEvent);
			m_threadEvent = NULL;
			m_state = TransientError;
			m_lastRetryCheck = nowMs;
			return false;
		}

		if (NULL == (m_thread = CreateThread(NULL, 0, DDuplGrabberThreadProc, this, 0, NULL))) {
			qCritical(Q_FUNC_INFO " unable to create thread");
			CloseHandle(m_threadEvent);
			m_threadEvent = NULL;
			CloseHandle(m_threadReturnEvent);
			m_threadReturnEvent = NULL;
			m_state = TransientError;
			m_lastRetryCheck = nowMs;
			return false;
		}

		m_dllsInitialized = true;
	}

	if (!recreateAdapters()) {
		m_state = TransientError;
		m_lastRetryCheck = GetTickCount64();
		return false;
	}

	m_state = Ready;
	m_lastRetryCheck = 0;
	return true;
}

bool DDuplGrabber::ensureInitialized()
{
	if (m_state == Unavailable)
		return false;

	const ULONGLONG nowMs = GetTickCount64();
	if (!m_dllsInitialized)
		return init();

	if (m_state == TransientError && m_adapters.isEmpty() && !DDuplRecovery::shouldRetryAllocation(m_state, nowMs, m_lastRetryCheck))
		return false;

	if (!ensureAdaptersCurrent()) {
		freeScreens();
		if (m_state != AccessDeniedDesktop && m_state != AccessDeniedDuplication)
			m_state = TransientError;
		m_lastRetryCheck = nowMs;
		return false;
	}

	if (m_state == Uninitialized)
		m_state = Ready;

	return true;
}

bool DDuplGrabber::ensureAdaptersCurrent()
{
	const ULONGLONG nowMs = GetTickCount64();
	const bool factoryCurrent = (m_factory && m_factory->IsCurrent() == TRUE);
	if (!DDuplRecovery::shouldRefreshAdapters(m_state, m_adaptersDirty, factoryCurrent, m_adapters.isEmpty(), nowMs, m_lastRetryCheck))
		return !m_adapters.isEmpty();

	return recreateAdapters();
}

bool DDuplGrabber::recreateAdapters() {
	m_adapters.clear();
	m_factory = nullptr;

	if (!m_createDXGIFactory1Func) {
		m_adaptersDirty = true;
		return false;
	}

	IDXGIFactory1Ptr factory;
	HRESULT hr = ((CreateDXGIFactory1Func)m_createDXGIFactory1Func)(__uuidof(IDXGIFactory1), (void**)&factory);
	if (FAILED(hr) || !factory)
	{
		qCritical(Q_FUNC_INFO " Failed to CreateDXGIFactory1: 0x%X", hr);
		m_adaptersDirty = true;
		return false;
	}

	IDXGIAdapter1Ptr adapter;
	HRESULT enumHr = S_OK;
	for (int i = 0; SUCCEEDED(enumHr = factory->EnumAdapters1(i, &adapter)); i++)
	{
		DXGI_ADAPTER_DESC1 desc;
		if (FAILED(adapter->GetDesc1(&desc)))
			continue;
		DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Found Adapter: " << QString::fromWCharArray(desc.Description);
		m_adapters.push_back(adapter);
	}
	if (enumHr != DXGI_ERROR_NOT_FOUND) {
		qWarning(Q_FUNC_INFO " EnumAdapters1 stopped unexpectedly: 0x%X", enumHr);
	}

	if (m_adapters.isEmpty()) {
		qWarning(Q_FUNC_INFO " No DXGI adapters enumerated");
		m_adaptersDirty = true;
		return false;
	}

	m_factory = factory;
	m_adaptersDirty = false;
	m_state = DDuplRecovery::stateAfterAdapterRefresh(m_state);
	return true;
}

bool DDuplGrabber::pollPendingThreadCommand()
{
	if (!m_threadCommandPending)
		return false;

	if (WAIT_OBJECT_0 == WaitForSingleObject(m_threadReturnEvent, 0)) {
		m_threadCommandPending = false;
		if (m_pendingDisplayReset.exchange(false)) {
			if (m_state != Unavailable) {
				m_lastRetryCheck = 0;
				m_lastEmptyOutputCheck = 0;
				m_adaptersDirty = true;
				if (m_state == Allocated || m_state == TransientError || m_state == AccessDeniedDesktop || m_state == AccessDeniedDuplication)
					m_state = LostAccess;
			}
		}
		return false;
	}
	return true;
}

bool DDuplGrabber::runThreadCommand(DWORD timeout) {
	DWORD errorcode;
	ResetEvent(m_threadReturnEvent);
	m_threadCommandPending = true;
	SetEvent(m_threadEvent);

	if (WAIT_OBJECT_0 == (errorcode = WaitForSingleObject(m_threadReturnEvent, timeout))) {
		m_threadCommandPending = false;
		return true;
	}
	else {
		qWarning(Q_FUNC_INFO " couldn't execute thread command: %x %x", m_threadCommand, errorcode);
		return false;
	}
}

void DDuplGrabber::startGrabbing()
{
	if (pollPendingThreadCommand()) {
		m_pendingDisplayReset.store(true);
	} else {
		m_lastRetryCheck = 0;
		m_lastEmptyOutputCheck = 0;
		if (m_state == TransientError || m_state == AccessDeniedDesktop || m_state == AccessDeniedDuplication) {
			m_state = LostAccess;
			m_adaptersDirty = true;
		}
	}
	GrabberBase::startGrabbing();
}

bool anyWidgetOnThisMonitor(HMONITOR monitor, const QList<GrabWidget *> &grabWidgets)
{
	for (GrabWidget* widget : grabWidgets)
	{
		HMONITOR widgetMonitor = MonitorFromWindow(reinterpret_cast<HWND>(widget->winId()), MONITOR_DEFAULTTONULL);
		if (widgetMonitor == monitor)
		{
			return true;
		}
	}

	return false;
}

QList< ScreenInfo > * DDuplGrabber::screensWithWidgets(QList< ScreenInfo > * result, const QList<GrabWidget *> &grabWidgets)
{
	return __screensWithWidgets(result, grabWidgets);
}

QList< ScreenInfo > * DDuplGrabber::__screensWithWidgets(QList< ScreenInfo > * result, const QList<GrabWidget *> &grabWidgets, bool noRecursion)
{
	result->clear();

	if (pollPendingThreadCommand()) {
		*result = m_cachedScreensWithWidgets;
		return result;
	}

	if (m_state == Unavailable)
		return result;

	if (!ensureInitialized())
		return result;

	for (const IDXGIAdapter1Ptr& adapter : m_adapters)
	{
		IDXGIOutputPtr output;
		HRESULT outHr = S_OK;
		for (int i = 0; SUCCEEDED(outHr = adapter->EnumOutputs(i, &output)); i++)
		{
			DXGI_OUTPUT_DESC outputDesc;
			if (FAILED(output->GetDesc(&outputDesc)))
				continue;

			if (outputDesc.Monitor == NULL) {
				if (!noRecursion
					&& m_state != TransientError
					&& m_state != AccessDeniedDesktop
					&& m_state != AccessDeniedDuplication)
				{
					qWarning() << Q_FUNC_INFO << "Found a monitor with NULL handle. Recreating adapters";
					if (recreateAdapters())
						return __screensWithWidgets(result, grabWidgets, true);
					freeScreens();
					m_state = TransientError;
					m_lastRetryCheck = GetTickCount64();
					result->clear();
					return result;
				}
				qWarning() << Q_FUNC_INFO << "Found a monitor with NULL handle";
				continue;
			}

			if (anyWidgetOnThisMonitor(outputDesc.Monitor, grabWidgets))
			{
				ScreenInfo screenInfo;
				screenInfo.rect = QRect(
					outputDesc.DesktopCoordinates.left,
					outputDesc.DesktopCoordinates.top,
					outputDesc.DesktopCoordinates.right - outputDesc.DesktopCoordinates.left,
					outputDesc.DesktopCoordinates.bottom - outputDesc.DesktopCoordinates.top);
				screenInfo.handle = outputDesc.Monitor;

				result->append(screenInfo);
			}
		}
		if (outHr != DXGI_ERROR_NOT_FOUND) {
			qWarning(Q_FUNC_INFO " EnumOutputs stopped unexpectedly: 0x%X", outHr);
		}
	}

	if (result->isEmpty() && !grabWidgets.isEmpty() && !noRecursion
		&& m_state != TransientError && m_state != AccessDeniedDesktop && m_state != AccessDeniedDuplication)
	{
		const ULONGLONG nowMs = GetTickCount64();
		if (nowMs - m_lastEmptyOutputCheck >= DDuplRecovery::kTransientErrorRetryMs) {
			m_lastEmptyOutputCheck = nowMs;
			qWarning() << Q_FUNC_INFO << "No matching DXGI outputs found for widgets; recreating adapters";
			if (recreateAdapters())
				return __screensWithWidgets(result, grabWidgets, true);
			freeScreens();
			m_state = TransientError;
			m_lastRetryCheck = nowMs;
			return result;
		}
	}

	m_cachedScreensWithWidgets = *result;
	return result;
}

void DDuplGrabber::onSessionChange(SystemSession::Status change)
{
	if (change == SystemSession::Status::Locking)
	{
		m_isSessionLocked = true;
	}
	else if (change == SystemSession::Status::Unlocking)
	{
		m_isSessionLocked = false;
	}

	if (DDuplRecovery::shouldResetRecoveryBackoffOnSession(change))
	{
		if (pollPendingThreadCommand()) {
			m_pendingDisplayReset.store(true);
		} else if (m_state != Unavailable) {
			m_lastRetryCheck = 0;
			m_lastEmptyOutputCheck = 0;
			m_adaptersDirty = true;
			if (m_state == TransientError || m_state == AccessDeniedDesktop || m_state == AccessDeniedDuplication)
				m_state = LostAccess;
		}
	}
}

void DDuplGrabber::onDisplayChange()
{
	if (pollPendingThreadCommand()) {
		m_pendingDisplayReset.store(true);
		return;
	}

	if (m_state == Unavailable)
		return;

	DEBUG_LOW_LEVEL << Q_FUNC_INFO << "display change detected, invalidating DXGI adapters";
	m_lastRetryCheck = 0;
	m_lastEmptyOutputCheck = 0;
	m_adaptersDirty = true;
	if (m_state == Allocated || m_state == TransientError || m_state == AccessDeniedDesktop || m_state == AccessDeniedDuplication)
		m_state = LostAccess;
}

bool DDuplGrabber::isReallocationNeeded(const QList< ScreenInfo > &grabScreens) const
{
	if (m_threadCommandPending)
		return false;

	if (m_state != Allocated)
	{
		return DDuplRecovery::shouldRetryAllocation(m_state, GetTickCount64(), m_lastRetryCheck);
	}

	if (m_adaptersDirty || !m_factory || !m_factory->IsCurrent())
		return true;

	if (GrabberBase::isReallocationNeeded(grabScreens))
		return true;

	for (int i = 0; i < grabScreens.size(); ++i) {
		if (grabScreens[i].handle != _screensWithWidgets[i].screenInfo.handle)
			return true;
	}

	return false;
}

void DDuplGrabber::freeScreens()
{
	for (GrabbedScreen& screen : _screensWithWidgets)
	{
		if (screen.imgData != NULL)
		{
			DDuplScreenData* screenData = (DDuplScreenData*)screen.associatedData;
			if (!screenData || screenData->textureCopy == nullptr)
				free((void*)screen.imgData);// if we don't have a texture we have a manually allocated black frame
			screen.imgData = NULL;
			screen.imgDataSize = 0;
		}

		if (screen.associatedData != NULL)
		{
			delete (DDuplScreenData*)screen.associatedData;
			screen.associatedData = NULL;
		}

		screen.scale = 1.0;
		screen.bytesPerRow = 0;
	}

	_screensWithWidgets.clear();
}

bool DDuplGrabber::reallocate(const QList< ScreenInfo > &grabScreens)
{
	if (pollPendingThreadCommand()) {
		qWarning(Q_FUNC_INFO " previous worker command still running, deferring reallocation");
		return false;
	}

	// Reallocate on the dedicated thread to be able to SetThreadDesktop to the currently active input desktop
	// once the duplication is created, it seems like it can be used from the normal thread.
	m_threadCommand = Reallocate;
	m_threadReallocateArg = grabScreens;
	if (runThreadCommand(THREAD_REALLOCATE_WAIT_TIMEOUT)) {
		if (m_pendingDisplayReset.exchange(false) && m_state != Unavailable) {
			m_lastRetryCheck = 0;
			m_lastEmptyOutputCheck = 0;
			m_adaptersDirty = true;
			if (m_state == Allocated || m_state == TransientError || m_state == AccessDeniedDesktop || m_state == AccessDeniedDuplication)
				m_state = LostAccess;
		}
		return m_threadReallocateResult;
	}

	// Worker timed out and is still running _reallocate(): do NOT touch m_state or
	// m_adapters here while the worker owns them; return false until it completes.
	return false;
}

// Must be called from DDuplGrabberThreadProc !
bool DDuplGrabber::_reallocate(const QList< ScreenInfo > &grabScreens, bool noRecursion)
{
	if (!ensureInitialized())
		return false;

	freeScreens();

	HDESK screensaverDesk = OpenInputDesktop(0, true, DESKTOP_SWITCHDESKTOP);
	if (!screensaverDesk) {
		DWORD err = GetLastError();

		if (err == ERROR_ACCESS_DENIED) {
			// fake success, see grabScreens
			m_state = AccessDeniedDesktop;
			m_lastRetryCheck = GetTickCount64();
			qWarning(Q_FUNC_INFO " Access to input desktop denied, retry later");
			return true;
		} else {
			m_state = TransientError;
			m_lastRetryCheck = GetTickCount64();
			m_adaptersDirty = true;
			qCritical(Q_FUNC_INFO " Failed to open input desktop: %x", err);
			return false;
		}
	}

	BOOL success = SetThreadDesktop(screensaverDesk);
	CloseDesktop(screensaverDesk);
	if (!success) {
		m_state = TransientError;
		m_lastRetryCheck = GetTickCount64();
		qCritical(Q_FUNC_INFO " Failed to set grab desktop: %x", GetLastError());
		return false;
	}

	for (const IDXGIAdapter1Ptr& adapter : m_adapters)
	{
		ID3D11DevicePtr device;
		ID3D11DeviceContextPtr context;
		D3D_FEATURE_LEVEL featureLevel;
		HRESULT hr = ((D3D11CreateDeviceFunc)m_D3D11CreateDeviceFunc)(adapter, D3D_DRIVER_TYPE_UNKNOWN, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &device, &featureLevel, &context);
		if (FAILED(hr))
		{
			qCritical(Q_FUNC_INFO " Failed to create D3D11 device: 0x%X", hr);
			freeScreens();
			if (!noRecursion && recreateAdapters())
				return _reallocate(grabScreens, true);
			m_state = TransientError;
			m_lastRetryCheck = GetTickCount64();
			return false;
		}

		IDXGIOutputPtr output;
		HRESULT outHr = S_OK;
		for (int i = 0; SUCCEEDED(outHr = adapter->EnumOutputs(i, &output)); i++)
		{
			IDXGIOutput1Ptr output1;
			hr = output->QueryInterface(IID_IDXGIOutput1, (void**)&output1);
			if (FAILED(hr))
			{
				qCritical(Q_FUNC_INFO " Failed to cast output to IDXGIOutput1: 0x%X", hr);
				freeScreens();
				if (!noRecursion && recreateAdapters())
					return _reallocate(grabScreens, true);
				m_state = TransientError;
				m_lastRetryCheck = GetTickCount64();
				return false;
			}

			DXGI_OUTPUT_DESC outputDesc;
			if (FAILED(output->GetDesc(&outputDesc)))
				continue;

			for (const ScreenInfo& screenInfo : grabScreens)
			{
				if (screenInfo.handle == outputDesc.Monitor)
				{
					IDXGIOutputDuplicationPtr duplication;
					hr = output1->DuplicateOutput(device, &duplication);
					if (hr == E_ACCESSDENIED)
					{
						// fake success, see grabScreens
						freeScreens();
						m_state = AccessDeniedDuplication;
						m_lastRetryCheck = GetTickCount64();
						qWarning(Q_FUNC_INFO " Desktop Duplication not available, access denied, retry later");
						return true;
					}
					else if (DDuplRecovery::isPermanentDuplicateOutputError(hr))
					{
						freeScreens();
						m_state = Unavailable;
						qCritical(Q_FUNC_INFO " Desktop Duplication not supported on this OS/configuration (desktop 0x%p, 0x%X)", screenInfo.handle, hr);
						return false;
					}
					else if (FAILED(hr))
					{
						freeScreens();
						if (!noRecursion) {
							qWarning(Q_FUNC_INFO " Failed to duplicate output (0x%X). Recreating adapters", hr);
							if (recreateAdapters())
								return _reallocate(grabScreens, true);
						} else {
							qCritical(Q_FUNC_INFO " Failed to duplicate output after adapter recreation: 0x%X", hr);
						}
						m_state = TransientError;
						m_lastRetryCheck = GetTickCount64();
						return false;
					}

					GrabbedScreen grabScreen;
					grabScreen.imgData = (unsigned char *)NULL;
					grabScreen.imgFormat = BufferFormatArgb;
					grabScreen.screenInfo = screenInfo;
					grabScreen.scale = 1.0;
					switch (outputDesc.Rotation) {
					case DXGI_MODE_ROTATION_ROTATE90:
						grabScreen.rotation = 3; // If the screen is rotated 90, in the screen coordinates the image is rotated 270
						break;
					case DXGI_MODE_ROTATION_ROTATE180:
						grabScreen.rotation = 2;
						break;
					case DXGI_MODE_ROTATION_ROTATE270:
						grabScreen.rotation = 1; // If the screen is rotated 270, in the screen coordinates the image is rotated 90
						break;
					default:
						grabScreen.rotation = 0;
					}
					grabScreen.bytesPerRow = 0;
					grabScreen.associatedData = new DDuplScreenData(output, duplication, device, context);

					_screensWithWidgets.append(grabScreen);

					break;
				}
			}

		}
		if (outHr != DXGI_ERROR_NOT_FOUND) {
			qWarning(Q_FUNC_INFO " EnumOutputs stopped unexpectedly: 0x%X", outHr);
		}
	}

	if (_screensWithWidgets.size() != grabScreens.size()) {
		qWarning() << Q_FUNC_INFO << "Matched" << _screensWithWidgets.size() << "of" << grabScreens.size() << "DXGI outputs during reallocation";
		freeScreens();
		if (!noRecursion && recreateAdapters())
			return _reallocate(grabScreens, true);
		m_state = TransientError;
		m_lastRetryCheck = GetTickCount64();
		return false;
	}

	m_state = Allocated;
	m_lastRetryCheck = 0;

	return true;
}

BufferFormat mapDXGIFormatToBufferFormat(DXGI_FORMAT format)
{
	switch (format)
	{
		case DXGI_FORMAT_B8G8R8A8_UNORM:
		case DXGI_FORMAT_B8G8R8A8_TYPELESS:
			return BufferFormatArgb;
		case DXGI_FORMAT_R8G8B8A8_UINT:
		case DXGI_FORMAT_R8G8B8A8_UNORM:
		case DXGI_FORMAT_R8G8B8A8_TYPELESS:
			return BufferFormatAbgr;
		default:
			return BufferFormatUnknown;
	}
}

GrabResult DDuplGrabber::returnBlackBuffer()
{
	DEBUG_HIGH_LEVEL << Q_FUNC_INFO;
	for (GrabbedScreen& screen : _screensWithWidgets)
	{
		DDuplScreenData* screenData = (DDuplScreenData*)screen.associatedData;
		if (screenData && screenData->textureCopy) {
			// if we have a texture, imgData points to surfaceMap.pBits
			// so here we only need to free the texture and null everything
			screenData->textureCopy = nullptr;
			screen.imgData = NULL;
			screen.imgDataSize = 0;
		}
		const DDuplRecovery::BlackBufferLayout layout = DDuplRecovery::calculateBlackBufferLayout(
			screen.screenInfo.rect.width(),
			screen.screenInfo.rect.height(),
			DownscaleMipLevel,
			screen.rotation);
		screen.scale = 1.0 / (1 << DownscaleMipLevel);
		screen.imgFormat = BufferFormatArgb;
		screen.bytesPerRow = layout.bytesPerRow;
		const size_t sizeNeeded = layout.totalBytes;
		if (screen.imgData == NULL) {
			screen.imgData = (unsigned char*)malloc(sizeNeeded);
		} else if (screen.imgDataSize != sizeNeeded) {
			qWarning(Q_FUNC_INFO " Unexpected buffer size %zu where %zu is expected", screen.imgDataSize, sizeNeeded);
			unsigned char* resized = (unsigned char*)realloc((void*)screen.imgData, sizeNeeded);
			if (!resized) {
				free((void*)screen.imgData);
				screen.imgData = NULL;
				screen.imgDataSize = 0;
				qCritical(Q_FUNC_INFO " Failed to reallocate black buffer");
				return GrabResultError;
			}
			screen.imgData = resized;
		}
		if (screen.imgData == NULL) {
			qCritical(Q_FUNC_INFO " Failed to allocate black buffer");
			screen.imgDataSize = 0;
			return GrabResultError;
		}

		screen.imgDataSize = sizeNeeded;
		ZeroMemory((void*)screen.imgData, screen.imgDataSize);
	}

	return GrabResultOk;
}

GrabResult DDuplGrabber::grabScreens()
{
	if (pollPendingThreadCommand()) {
		return GrabResultFrameNotReady;
	}

	if (m_state != Allocated)
	{
		if (m_state == AccessDeniedDuplication)
		{
			// If access to Desktop Duplication is denied, as far as we know 3D application is running
			// Return black buffers and retry allocation in isReallocationNeeded
			return returnBlackBuffer();
		}
		else if (m_state == AccessDeniedDesktop)
		{
			// If access to the input desktop is denied, as far as we know a secure desktop is active
			// Retry allocation in isReallocationNeeded
			if (m_isSessionLocked)
			{
				// In case of logon screen, keeping the last image will most closely resemble what we've last seen, so GrabResultFrameNotReady is better
				return GrabResultFrameNotReady;
			}
			else
			{
				// In case of UAC prompt, that will at least be what we'll have before and after the prompt, reducing its visual impact
				return returnBlackBuffer();
			}
		}
		else
		{
			return GrabResultFrameNotReady;
		}
	}

	try
	{
		bool anyUpdate = false;
		for (GrabbedScreen& screen : _screensWithWidgets)
		{
			if (screen.associatedData == NULL)
			{
				m_state = LostAccess;
				m_adaptersDirty = true;
				return GrabResultError;
			}

			DDuplScreenData* screenData = (DDuplScreenData*)screen.associatedData;
			ScopedFrameRelease frameGuard;
			DXGI_OUTDUPL_FRAME_INFO frameInfo;
			IDXGIResourcePtr resource;
			HRESULT hr = screenData->duplication->AcquireNextFrame(ACQUIRE_TIMEOUT_INTERVAL, &frameInfo, &resource);
			if (hr == DXGI_ERROR_WAIT_TIMEOUT)
			{
				// Keep the last image for this screen (or wait for its first frame)
				// without starving updates on sibling monitors.
				continue;
			}
			else if (hr == DXGI_ERROR_ACCESS_LOST || hr == DXGI_ERROR_INVALID_CALL)
			{
				// in theory, DXGI_ERROR_INVALID_CALL is returned if the frame was not released
				// it also happens in conjunction with secure desktop (even though the frame was properly released)
				m_state = LostAccess;
				m_adaptersDirty = true;
				DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Lost Access to desktop" << screen.screenInfo.handle << ":" << IntToPtr(0xffffffff & hr) << ", requesting realloc";
				return GrabResultFrameNotReady;
			}
			else if (FAILED(hr))
			{
				m_state = LostAccess;
				m_adaptersDirty = true;
				qCritical(Q_FUNC_INFO " Failed to AcquireNextFrame: 0x%X", hr);
				return GrabResultError;
			}

			frameGuard.attach(screenData->duplication.GetInterfacePtr());

			if (frameInfo.LastPresentTime.QuadPart == 0) {
				// No update since last aquisition. Consider it done.
				resource = nullptr;
				frameGuard.releaseNow();
				continue;
			}
			ID3D11Texture2DPtr texture;
			hr = resource->QueryInterface(IID_ID3D11Texture2D, (void**)&texture);
			if (FAILED(hr))
			{
				m_state = LostAccess;
				m_adaptersDirty = true;
				qCritical(Q_FUNC_INFO " Failed to cast resource to ID3D11Texture2D: 0x%X", hr);
				return GrabResultError;
			}

			D3D11_TEXTURE2D_DESC desc;
			texture->GetDesc(&desc);

			// Expect matching or flipped rotation
			if ((screen.rotation % 2 == 0 && (desc.Width != screen.screenInfo.rect.width() || desc.Height != screen.screenInfo.rect.height()))
				|| (screen.rotation % 2 == 1 && (desc.Height != screen.screenInfo.rect.width() || desc.Width != screen.screenInfo.rect.height())))
			{
				m_state = LostAccess;
				m_adaptersDirty = true;
				qCritical(Q_FUNC_INFO " Dimension mismatch: screen %d x %d, texture %d x %d",
					screen.screenInfo.rect.width(),
					screen.screenInfo.rect.height(),
					desc.Width,
					desc.Height);
				return GrabResultError;
			}
			BufferFormat bufferFormat = mapDXGIFormatToBufferFormat(desc.Format);
			if (bufferFormat == BufferFormat::BufferFormatUnknown) {
				qWarning() << "Unsupported format " << desc.Format << " on frame " << grabScreensCount;
				texture = nullptr;
				resource = nullptr;
				frameGuard.releaseNow();
				// This is not a good format. Drop it.
				continue;
			}
			anyUpdate = true;
			D3D11_TEXTURE2D_DESC texDesc;
			ZeroMemory(&texDesc, sizeof(texDesc));
			texDesc.Width = (std::max)(1u, desc.Width >> DownscaleMipLevel);
			texDesc.Height = (std::max)(1u, desc.Height >> DownscaleMipLevel);
			texDesc.MipLevels = 1;
			texDesc.ArraySize = 1;
			texDesc.SampleDesc.Count = 1;
			texDesc.SampleDesc.Quality = 0;
			texDesc.Usage = D3D11_USAGE_STAGING;
			texDesc.Format = desc.Format;
			texDesc.BindFlags = 0;
			texDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			texDesc.MiscFlags = 0;

			// reset texture and data before getting new one
			if (screenData->textureCopy) {
				screenData->textureCopy = nullptr;
			} else if (screen.imgData) {
				free((void*)screen.imgData);
			}

			screen.imgData = NULL;
			screen.imgDataSize = 0;

			hr = screenData->device->CreateTexture2D(&texDesc, NULL, &screenData->textureCopy);
			if (FAILED(hr))
			{
				m_state = LostAccess;
				m_adaptersDirty = true;
				qCritical(Q_FUNC_INFO " Failed to CreateTexture2D: 0x%X", hr);
				return GrabResultError;
			}

			if (DownscaleMipLevel > 0) {
				D3D11_TEXTURE2D_DESC scaledTextureDesc;
				ZeroMemory(&scaledTextureDesc, sizeof(scaledTextureDesc));
				scaledTextureDesc.Width = desc.Width;
				scaledTextureDesc.Height = desc.Height;
				scaledTextureDesc.MipLevels = DownscaleMipLevel + 1;
				scaledTextureDesc.ArraySize = 1;
				scaledTextureDesc.SampleDesc.Count = 1;
				scaledTextureDesc.SampleDesc.Quality = 0;
				scaledTextureDesc.Usage = D3D11_USAGE_DEFAULT;
				scaledTextureDesc.Format = desc.Format;
				scaledTextureDesc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
				scaledTextureDesc.CPUAccessFlags = 0;
				scaledTextureDesc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;

				ID3D11Texture2DPtr scaledTexture;
				hr = screenData->device->CreateTexture2D(&scaledTextureDesc, NULL, &scaledTexture);
				if (FAILED(hr))
				{
					screenData->textureCopy = nullptr;
					m_state = LostAccess;
					m_adaptersDirty = true;
					qCritical(Q_FUNC_INFO " Failed to CreateTexture2D: 0x%X", hr);
					return GrabResultError;
				}
				ID3D11ShaderResourceViewPtr scaledTextureView;
				hr = screenData->device->CreateShaderResourceView(scaledTexture, NULL, &scaledTextureView);
				if (FAILED(hr))
				{
					screenData->textureCopy = nullptr;
					m_state = LostAccess;
					m_adaptersDirty = true;
					qCritical(Q_FUNC_INFO " Failed to CreateShaderResourceView: 0x%X", hr);
					return GrabResultError;
				}

				screenData->context->CopySubresourceRegion(scaledTexture, 0, 0, 0, 0, texture, 0, NULL);
				screenData->context->GenerateMips(scaledTextureView);

				screenData->context->CopySubresourceRegion(screenData->textureCopy, 0, 0, 0, 0, scaledTexture, DownscaleMipLevel, NULL);
			}
			else
				screenData->context->CopyResource(screenData->textureCopy, texture);

			IDXGISurface1Ptr surface;
			hr = screenData->textureCopy->QueryInterface(IID_IDXGISurface1, (void**)&surface);
			if (FAILED(hr))
			{
				screenData->textureCopy = nullptr;
				m_state = LostAccess;
				m_adaptersDirty = true;
				qCritical(Q_FUNC_INFO " Failed to cast textureCopy to IID_IDXGISurface1: 0x%X", hr);
				return GrabResultError;
			}

			hr = surface->Map(&screenData->surfaceMap, DXGI_MAP_READ);
			if (FAILED(hr))
			{
				screenData->textureCopy = nullptr;
				m_state = LostAccess;
				m_adaptersDirty = true;
				qCritical(Q_FUNC_INFO " Failed to get surface map: 0x%X", hr);
				return GrabResultError;
			}

			screen.imgData = screenData->surfaceMap.pBits;
			screen.imgDataSize = texDesc.Height * screenData->surfaceMap.Pitch;
			screen.imgFormat = bufferFormat;
			screen.scale = 1.0 / (1 << DownscaleMipLevel);
			screen.bytesPerRow = screenData->surfaceMap.Pitch;

			texture = nullptr;
			resource = nullptr;
			frameGuard.releaseNow();
		}

		if (!anyUpdate)
			return GrabResultFrameNotReady;
	}
	catch (const _com_error& e)
	{
		m_state = LostAccess;
		m_adaptersDirty = true;
		qCritical(Q_FUNC_INFO " COM Error: 0x%X", e.Error());
		return GrabResultError;
	}

	return GrabResultOk;
}

#endif