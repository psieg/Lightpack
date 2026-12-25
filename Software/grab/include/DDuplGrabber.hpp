/*
* DDGrabber.hpp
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
#pragma once

#include <GrabberBase.hpp>
#ifdef DDUPL_GRAB_SUPPORT

#if !defined NOMINMAX
#define NOMINMAX
#endif

#if !defined WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <atomic>
#include <memory>

#include "SystemSession.hpp"
#include "DDuplRecoveryPolicy.hpp"
enum DDuplGrabberThreadCommand
{
	Exit,
	Reallocate
};

struct DDuplWorkerState;

class DDuplGrabber : public GrabberBase
{
	Q_OBJECT
public:
	DDuplGrabber(QObject * parent, GrabberContext *context);
	virtual ~DDuplGrabber();

	DECLARE_GRABBER_NAME("DDuplGrabber")

	void startGrabbing() override;
	void stopGrabbing() override;
	bool isGrabbingStarted() const override;

public slots:
	void onSessionChange(SystemSession::Status change);
	void onDisplayChange();

protected slots:
	virtual GrabResult grabScreens();
	virtual bool reallocate(const QList< ScreenInfo > &grabScreens);

	virtual QList< ScreenInfo > * screensWithWidgets(QList< ScreenInfo > * result, const QList<GrabWidget *> &grabWidgets);
	QList< ScreenInfo > * __screensWithWidgets(QList< ScreenInfo > * result, const QList<GrabWidget *> &grabWidgets, bool noRecursion = false);

	virtual bool isReallocationNeeded(const QList< ScreenInfo > &grabScreens) const;

protected:
	bool init();
	bool ensureInitialized();
	bool pollPendingThreadCommand();
	void commitWorkerReallocateResult();
	void freeScreens();
	void handlePostAllocError(bool isAccessLostOrInvalidCall);
	void releaseWorkerAdaptersIfIdle();
	GrabResult returnBlackBuffer();
	bool runThreadCommand(DWORD timeout);

private:
	std::shared_ptr<DDuplWorkerState> m_worker;
	QList<ScreenInfo> m_cachedScreensWithWidgets;
	ULONGLONG m_lastEmptyOutputCheck;
	ULONGLONG m_lastNullMonitorCheck;
	ULONGLONG m_lastErrorLogMs;
	bool m_dllsInitialized;
	bool m_threadCommandPending;
	bool m_grabbingRequested;
	bool m_hadFrameSinceAlloc;
	bool m_releaseResourcesOnWorkerComplete;
	std::atomic<bool> m_pendingDisplayReset;
	HANDLE m_thread;
	bool m_isSessionLocked;
};


#endif