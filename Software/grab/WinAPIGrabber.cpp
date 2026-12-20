/*
 * WinAPIGrabber.cpp
 *
 *	Created on: 25.07.11
 *		Project: Lightpack
 *
 *	Copyright (c) 2011 Timur Sattarov, Mike Shatohin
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

#include "WinAPIGrabber.hpp"

#ifdef WINAPI_GRAB_SUPPORT

#include "../src/debug.h"
#include "calculations.hpp"
#include "../src/enums.hpp"

#include <cstdlib>
#include <memory>

namespace
{

struct Win32GdiOps
{
	mutable DWORD lastError{ERROR_SUCCESS};

	HDC createScreenDC() const
	{
		SetLastError(ERROR_SUCCESS);
		HDC dc = CreateDC(TEXT("DISPLAY"), NULL, NULL, NULL);
		if (!dc)
			lastError = GetLastError();
		return dc;
	}

	HBITMAP createCompatibleBitmap(HDC screenDC, int width, int height) const
	{
		SetLastError(ERROR_SUCCESS);
		HBITMAP bitmap = CreateCompatibleBitmap(screenDC, width, height);
		if (!bitmap)
			lastError = GetLastError();
		return bitmap;
	}

	HDC createCompatibleDC(HDC screenDC) const
	{
		SetLastError(ERROR_SUCCESS);
		HDC dc = CreateCompatibleDC(screenDC);
		if (!dc)
			lastError = GetLastError();
		return dc;
	}

	HGDIOBJ selectBitmap(HDC memDC, HBITMAP bitmap) const
	{
		SetLastError(ERROR_SUCCESS);
		HGDIOBJ oldObj = SelectObject(memDC, bitmap);
		if (!isValidSelectedObject(oldObj))
			lastError = GetLastError();
		return oldObj;
	}

	bool isValidSelectedObject(HGDIOBJ obj) const
	{
		return obj != NULL && obj != HGDI_ERROR;
	}

	void restoreBitmap(HDC memDC, HGDIOBJ oldBitmap) const
	{
		SelectObject(memDC, oldBitmap);
	}

	bool queryBitmapMetadata(HBITMAP bitmap, WinAPIRecovery::BitmapMetadata &outMeta) const
	{
		BITMAP bmp;
		ZeroMemory(&bmp, sizeof(BITMAP));
		SetLastError(ERROR_SUCCESS);
		if (GetObject(bitmap, sizeof(BITMAP), &bmp) < static_cast<int>(sizeof(BITMAP))) {
			lastError = GetLastError();
			return false;
		}
		outMeta.width = static_cast<int>(bmp.bmWidth);
		outMeta.height = static_cast<int>(bmp.bmHeight);
		outMeta.widthBytes = static_cast<int>(bmp.bmWidthBytes);
		outMeta.planes = static_cast<std::uint16_t>(bmp.bmPlanes);
		outMeta.bitsPixel = static_cast<std::uint16_t>(bmp.bmBitsPixel);
		return true;
	}

	void deleteBitmap(HBITMAP bitmap) const
	{
		DeleteObject(bitmap);
	}

	void deleteDC(HDC dc) const
	{
		DeleteDC(dc);
	}
};

} // anonymous namespace

struct WinAPIScreenData
{
	WinAPIRecovery::GdiSurfaceOwner<HDC, HBITMAP, HGDIOBJ, Win32GdiOps> surface;
};

WinAPIGrabber::WinAPIGrabber(QObject * parent, GrabberContext *context)
	: GrabberBase(parent, context)
{
}

WinAPIGrabber::~WinAPIGrabber()
{
	freeScreens();
}

void WinAPIGrabber::startGrabbing()
{
	m_recovery.reset();
	m_lastFailedScreens.clear();
	GrabberBase::startGrabbing();
}

void WinAPIGrabber::stopGrabbing()
{
	GrabberBase::stopGrabbing();
	freeScreens();
	m_recovery.reset();
	m_lastFailedScreens.clear();
}

QList< ScreenInfo > WinAPIGrabber::currentScreenInfos() const
{
	QList< ScreenInfo > screens;
	screens.reserve(_screensWithWidgets.size());
	for (int i = 0; i < _screensWithWidgets.size(); ++i) {
		screens.append(_screensWithWidgets[i].screenInfo);
	}
	return screens;
}

void WinAPIGrabber::freeScreens()
{
	for (int i = 0; i < _screensWithWidgets.size(); ++i) {
		WinAPIScreenData *d = reinterpret_cast<WinAPIScreenData *>(_screensWithWidgets[i].associatedData);
		delete d;
		_screensWithWidgets[i].associatedData = nullptr;

		if (_screensWithWidgets[i].imgData != nullptr) {
			std::free(const_cast<unsigned char *>(_screensWithWidgets[i].imgData));
			_screensWithWidgets[i].imgData = nullptr;
		}
		_screensWithWidgets[i].imgDataSize = 0;
		_screensWithWidgets[i].bytesPerRow = 0;
	}

	_screensWithWidgets.clear();
	bytesPerPixel = 0;
}

bool WinAPIGrabber::isReallocationNeeded(const QList< ScreenInfo > &grabScreens) const
{
	return WinAPIRecovery::isReallocationNeeded(
		grabScreens,
		_screensWithWidgets,
		m_lastFailedScreens,
		m_recovery,
		GetTickCount64());
}

QList< ScreenInfo > * WinAPIGrabber::screensWithWidgets(QList< ScreenInfo > * result, const QList<GrabWidget *> &grabWidgets)
{
	result->clear();
	for (int i = 0; i < grabWidgets.size(); ++i) {
		if (!grabWidgets[i])
			continue;

		HMONITOR hMonitorNew = MonitorFromWindow(reinterpret_cast<HWND>(grabWidgets[i]->winId()), MONITOR_DEFAULTTONULL);
		if (hMonitorNew == NULL)
			continue;

		MONITORINFO monitorInfo;
		ZeroMemory(&monitorInfo, sizeof(MONITORINFO));
		monitorInfo.cbSize = sizeof(MONITORINFO);

		SetLastError(ERROR_SUCCESS);
		if (!GetMonitorInfo(hMonitorNew, &monitorInfo)) {
			const DWORD err = GetLastError();
			DEBUG_HIGH_LEVEL << Q_FUNC_INFO << "GetMonitorInfo failed for monitor"
							 << hMonitorNew << "error=" << err;
			continue;
		}

		const WinAPIRecovery::MonitorRect monRect = WinAPIRecovery::validateMonitorRect(
			monitorInfo.rcMonitor.left,
			monitorInfo.rcMonitor.top,
			monitorInfo.rcMonitor.right,
			monitorInfo.rcMonitor.bottom);
		if (!monRect.valid) {
			DEBUG_HIGH_LEVEL << Q_FUNC_INFO << "Skipping monitor with invalid rect"
							 << monitorInfo.rcMonitor.left << monitorInfo.rcMonitor.top
							 << monitorInfo.rcMonitor.right << monitorInfo.rcMonitor.bottom;
			continue;
		}

		ScreenInfo screenInfo;
		screenInfo.rect = QRect(monRect.x, monRect.y, monRect.width, monRect.height);
		screenInfo.handle = hMonitorNew;

		bool alreadyAdded = false;
		for (int j = 0; j < result->size(); ++j) {
			const ScreenInfo &existing = (*result)[j];
			if (existing.handle == screenInfo.handle || existing.rect == screenInfo.rect) {
				alreadyAdded = true;
				break;
			}
		}
		if (!alreadyAdded)
			result->append(screenInfo);
	}
	return result;
}

bool WinAPIGrabber::reallocate(const QList< ScreenInfo > &screens)
{
	freeScreens();

	if (screens.isEmpty())
		return false;

	_screensWithWidgets.reserve(screens.size());

	for (int i = 0; i < screens.size(); ++i) {
		const ScreenInfo &screen = screens[i];
		const int width = screen.rect.width();
		const int height = screen.rect.height();

		DEBUG_LOW_LEVEL << "dimensions" << width << "x" << height << screen.handle;

		std::unique_ptr<WinAPIScreenData> d = std::make_unique<WinAPIScreenData>();
		WinAPIRecovery::BitmapBufferLayout layout;
		WinAPIRecovery::BitmapMetadata meta;
		const WinAPIRecovery::AllocateError allocErr = d->surface.allocate(width, height, layout, &meta);
		if (allocErr != WinAPIRecovery::AllocateError::None) {
			const DWORD lastErr = d->surface.ops().lastError;
			d.reset();
			freeScreens();
			const ULONGLONG nowMs = GetTickCount64();
			m_lastFailedScreens = screens;
			m_recovery.recordReallocateFailure(nowMs);
			if (m_recovery.shouldLogError(nowMs)) {
				qCritical() << Q_FUNC_INFO << "Failed to allocate GDI surface for screen" << i
							<< "rect=" << screen.rect
							<< "reason=" << WinAPIRecovery::allocateErrorName(allocErr)
							<< "win32Error=" << lastErr
							<< "bmp=" << meta.width << "x" << meta.height
							<< "widthBytes=" << meta.widthBytes
							<< "planes=" << meta.planes
							<< "bpp=" << meta.bitsPixel;
			}
			return false;
		}

		DEBUG_LOW_LEVEL << Q_FUNC_INFO << "pixelsBuffSize =" << layout.totalBytes;

		unsigned char *buffer = static_cast<unsigned char *>(std::malloc(layout.totalBytes));
		if (!buffer) {
			d.reset();
			freeScreens();
			const ULONGLONG nowMs = GetTickCount64();
			m_lastFailedScreens = screens;
			m_recovery.recordReallocateFailure(nowMs);
			if (m_recovery.shouldLogError(nowMs)) {
				qCritical() << Q_FUNC_INFO << "Failed to allocate" << layout.totalBytes
							<< "bytes for screen" << i << "rect=" << screen.rect;
			}
			return false;
		}

		bytesPerPixel = layout.bytesPerPixel;

		GrabbedScreen grabScreen;
		grabScreen.imgDataSize = layout.totalBytes;
		grabScreen.imgData = buffer;
		grabScreen.bytesPerRow = layout.bytesPerRow;
		grabScreen.imgFormat = BufferFormatArgb;
		grabScreen.screenInfo = screen;
		grabScreen.associatedData = d.release();
		_screensWithWidgets.append(grabScreen);
	}

	return true;
}

GrabResult WinAPIGrabber::grabScreens()
{
	if (_screensWithWidgets.isEmpty()) {
		return m_recovery.hasFailure ? GrabResultFrameNotReady : GrabResultError;
	}

	for (int i = 0; i < _screensWithWidgets.size(); ++i) {
		const GrabbedScreen &screen = _screensWithWidgets[i];
		const QRect screenRect = screen.screenInfo.rect;
		const std::size_t expectedBytesSize = screen.imgDataSize;
		WinAPIScreenData *d = reinterpret_cast<WinAPIScreenData *>(screen.associatedData);

		if (!d || !d->surface.isValid()
			|| screen.imgData == nullptr
			|| expectedBytesSize == 0
			|| expectedBytesSize > WinAPIRecovery::kMaxGetBitmapBitsBytes
			|| screenRect.width() <= 0
			|| screenRect.height() <= 0) {
			const ULONGLONG nowMs = GetTickCount64();
			m_lastFailedScreens = currentScreenInfos();
			freeScreens();
			m_recovery.recordGrabFailure(nowMs);
			if (m_recovery.shouldLogError(nowMs)) {
				qWarning() << Q_FUNC_INFO << "Invalid WinAPI screen state for screen" << i
						   << "rect=" << screenRect << "imgDataSize=" << expectedBytesSize
						   << "- clearing screens for reallocation";
			}
			return GrabResultError;
		}

		SetLastError(ERROR_SUCCESS);
		if (!BitBlt(d->surface.memDC(), 0, 0, screenRect.width(), screenRect.height(),
					d->surface.screenDC(), screenRect.left(), screenRect.top(), SRCCOPY)) {
			const DWORD err = GetLastError();
			const ULONGLONG nowMs = GetTickCount64();
			m_lastFailedScreens = currentScreenInfos();
			freeScreens();
			m_recovery.recordGrabFailure(nowMs);
			if (m_recovery.shouldLogError(nowMs)) {
				qWarning() << Q_FUNC_INFO << "BitBlt failed for screen" << i
						   << "rect=" << screenRect << "error=" << err
						   << "- clearing screens for reallocation";
			}
			return GrabResultError;
		}

		// Get the actual RGB data and put it into the screen buffer
		SetLastError(ERROR_SUCCESS);
		const LONG expectedBytes = static_cast<LONG>(expectedBytesSize);
		const LONG copiedBytes = GetBitmapBits(
			d->surface.bitmap(),
			expectedBytes,
			const_cast<unsigned char *>(screen.imgData));
		if (!WinAPIRecovery::isGetBitmapBitsComplete(copiedBytes, expectedBytesSize)) {
			const DWORD err = GetLastError();
			const ULONGLONG nowMs = GetTickCount64();
			m_lastFailedScreens = currentScreenInfos();
			freeScreens();
			m_recovery.recordGrabFailure(nowMs);
			if (m_recovery.shouldLogError(nowMs)) {
				qWarning() << Q_FUNC_INFO << "GetBitmapBits failed for screen" << i
						   << "copied=" << copiedBytes << "expected=" << expectedBytesSize
						   << "error=" << err << "- clearing screens for reallocation";
			}
			return GrabResultError;
		}
	}

	if (m_recovery.hasFailure) {
		DEBUG_LOW_LEVEL << Q_FUNC_INFO << "WinAPI capture recovered after"
						<< m_recovery.consecutiveFailures << "failure(s)";
		m_recovery.recordSuccess();
		m_lastFailedScreens.clear();
	}

	return GrabResultOk;
}

#endif // WINAPI_GRAB_SUPPORT
