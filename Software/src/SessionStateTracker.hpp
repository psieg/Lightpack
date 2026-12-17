/*
 * SessionStateTracker.hpp
 *
 *	Project: Lightpack
 *
 *	Copyright (c) 2026 Lightpack team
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

#include "SystemSession.hpp"

class SessionStateTracker
{
public:
	struct Policy
	{
		bool keepLightsOnAfterLock = true;
		bool keepLightsOnAfterSuspend = false;
		bool keepLightsOnAfterScreenOff = false;
		// On macOS, keeping screen capture active across screen lock breaks
		// Apple Watch Auto Unlock, so grabbing always pauses while locked.
		// On Windows/Linux, locked screensaver grabbing remains active when
		// keepLightsOnAfterLock is enabled.
		bool pauseGrabbingOnLock = false;
	};

	enum class LedAction
	{
		None,
		SwitchOff,
		SwitchOn
	};

	struct TransitionResult
	{
		LedAction ledAction = LedAction::None;
		bool shouldPauseGrabbing = false;
	};

	bool shouldPauseGrabbing(const Policy& policy) const
	{
		return m_isSuspending
			|| m_isDisplayOff
			|| (m_isSessionLocked && (policy.pauseGrabbingOnLock || !policy.keepLightsOnAfterLock));
	}

	TransitionResult onSessionChange(SystemSession::Status change, bool isBacklightOn, const Policy& policy)
	{
		TransitionResult result;

		switch (change)
		{
		case SystemSession::Status::Ending:
			result.shouldPauseGrabbing = true;
			return result;

		case SystemSession::Status::Locking:
			if (!m_isSessionLocked)
				m_isLightsWereOnBeforeLock = isBacklightOn && !m_isLightsTurnedOffBySessionChange;

			if (!policy.keepLightsOnAfterLock)
			{
				result.ledAction = LedAction::SwitchOff;
				m_isLightsTurnedOffBySessionChange = true;
			}
			m_isSessionLocked = true;
			break;

		case SystemSession::Status::Unlocking:
			if ((m_isSessionLocked && !policy.keepLightsOnAfterLock && m_isLightsWereOnBeforeLock)
				|| (m_isSuspending && !policy.keepLightsOnAfterSuspend && m_isLightsWereOnBeforeSuspend)
				|| (m_isDisplayOff && !policy.keepLightsOnAfterScreenOff && m_isLightsWereOnBeforeDisplaySleep))
			{
				result.ledAction = LedAction::SwitchOn;
				m_isLightsTurnedOffBySessionChange = false;
			}
			m_isSessionLocked = false;
			m_isSuspending = false;
			m_isDisplayOff = false;
			break;

		case SystemSession::Status::Sleeping:
			if (!m_isSuspending)
				m_isLightsWereOnBeforeSuspend = isBacklightOn && !m_isLightsTurnedOffBySessionChange;

			if (!policy.keepLightsOnAfterSuspend)
			{
				result.ledAction = LedAction::SwitchOff;
				m_isLightsTurnedOffBySessionChange = true;
			}
			m_isSuspending = true;
			break;

		case SystemSession::Status::Resuming:
		{
			const bool keepOffWhileLocked = m_isSessionLocked && !policy.keepLightsOnAfterLock;
			if (!keepOffWhileLocked
				&& m_isSuspending
				&& !policy.keepLightsOnAfterSuspend
				&& m_isLightsWereOnBeforeSuspend)
			{
				result.ledAction = LedAction::SwitchOn;
				m_isLightsTurnedOffBySessionChange = false;
			}
			if (!keepOffWhileLocked)
				m_isSuspending = false;
			break;
		}

		case SystemSession::Status::ResumingAutomatic:
			// Unattended wake (e.g. wake timer / Modern Standby): keep LEDs off
			// and grabbing paused until interactive Resuming, DisplayOn, or Unlocking.
			break;

		case SystemSession::Status::DisplayOff:
			if (!m_isDisplayOff)
				m_isLightsWereOnBeforeDisplaySleep = isBacklightOn && !m_isLightsTurnedOffBySessionChange;

			if (!policy.keepLightsOnAfterScreenOff)
			{
				result.ledAction = LedAction::SwitchOff;
				m_isLightsTurnedOffBySessionChange = true;
			}
			m_isDisplayOff = true;
			break;

		case SystemSession::Status::DisplayOn:
		{
			const bool keepOffWhileLocked = m_isSessionLocked && !policy.keepLightsOnAfterLock;
			if (!keepOffWhileLocked
				&& ((m_isDisplayOff && !policy.keepLightsOnAfterScreenOff && m_isLightsWereOnBeforeDisplaySleep)
					|| (m_isSuspending && !policy.keepLightsOnAfterSuspend && m_isLightsWereOnBeforeSuspend)))
			{
				result.ledAction = LedAction::SwitchOn;
				m_isLightsTurnedOffBySessionChange = false;
			}
			m_isDisplayOff = false;
			if (!keepOffWhileLocked)
				m_isSuspending = false;
			break;
		}

		case SystemSession::Status::DisplayDimmed:
			break;
		}

		result.shouldPauseGrabbing = shouldPauseGrabbing(policy);
		return result;
	}

	bool isSessionLocked() const { return m_isSessionLocked; }
	bool isSuspending() const { return m_isSuspending; }
	bool isDisplayOff() const { return m_isDisplayOff; }
	bool isLightsTurnedOffBySessionChange() const { return m_isLightsTurnedOffBySessionChange; }
	bool isLightsWereOnBeforeLock() const { return m_isLightsWereOnBeforeLock; }
	bool isLightsWereOnBeforeDisplaySleep() const { return m_isLightsWereOnBeforeDisplaySleep; }
	bool isLightsWereOnBeforeSuspend() const { return m_isLightsWereOnBeforeSuspend; }

private:
	bool m_isLightsTurnedOffBySessionChange = false;
	bool m_isSessionLocked = false;
	bool m_isDisplayOff = false;
	bool m_isSuspending = false;
	bool m_isLightsWereOnBeforeLock = false;
	bool m_isLightsWereOnBeforeDisplaySleep = false;
	bool m_isLightsWereOnBeforeSuspend = false;
};
