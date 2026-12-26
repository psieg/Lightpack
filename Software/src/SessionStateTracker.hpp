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
		bool keepLightsOnAfterScreenOff = true;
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
		return m_isEnding
			|| m_isSuspending
			|| m_isDisplayOff
			|| (m_isSessionLocked && (policy.pauseGrabbingOnLock || !policy.keepLightsOnAfterLock));
	}

	bool shouldHoldLightsOff(const Policy& policy) const
	{
		return (m_isSessionLocked && !policy.keepLightsOnAfterLock)
			|| (m_isSuspending && !policy.keepLightsOnAfterSuspend)
			|| (m_isDisplayOff && !policy.keepLightsOnAfterScreenOff);
	}

	TransitionResult onSessionChange(SystemSession::Status change, bool isBacklightOn, const Policy& policy)
	{
		TransitionResult result;
		bool eventRequestsOff = false;

		switch (change)
		{
		case SystemSession::Status::Ending:
			m_isEnding = true;
			result.shouldPauseGrabbing = true;
			return result;

		case SystemSession::Status::EndingCancelled:
			m_isEnding = false;
			break;

		case SystemSession::Status::Locking:
			m_isSessionLocked = true;
			eventRequestsOff = !policy.keepLightsOnAfterLock;
			break;

		case SystemSession::Status::Unlocking:
			m_isEnding = false;
			m_isSessionLocked = false;
			m_isSuspending = false;
			m_isDisplayOff = false;
			break;

		case SystemSession::Status::Sleeping:
			m_isSuspending = true;
			eventRequestsOff = !policy.keepLightsOnAfterSuspend;
			break;

		case SystemSession::Status::Resuming:
			m_isEnding = false;
			if (!(m_isSessionLocked && !policy.keepLightsOnAfterLock))
				m_isSuspending = false;
			break;

		case SystemSession::Status::ResumingAutomatic:
			// Unattended wake (e.g. wake timer / Modern Standby): keep LEDs off
			// and grabbing paused until interactive Resuming, DisplayOn, or Unlocking.
			break;

		case SystemSession::Status::DisplayOff:
			m_isDisplayOff = true;
			eventRequestsOff = !policy.keepLightsOnAfterScreenOff;
			break;

		case SystemSession::Status::DisplayOn:
			m_isEnding = false;
			m_isDisplayOff = false;
			if (!(m_isSessionLocked && !policy.keepLightsOnAfterLock))
				m_isSuspending = false;
			break;

		case SystemSession::Status::DisplayDimmed:
			break;
		}

		if (shouldHoldLightsOff(policy))
		{
			if (!m_isLightsTurnedOffBySessionChange)
			{
				m_shouldRestoreLightsWhenSessionResumes = isBacklightOn;
				m_isLightsTurnedOffBySessionChange = true;
				result.ledAction = LedAction::SwitchOff;
			}
			else if (eventRequestsOff)
			{
				if (isBacklightOn)
					m_shouldRestoreLightsWhenSessionResumes = true;
				result.ledAction = LedAction::SwitchOff;
			}
		}
		else if (m_isLightsTurnedOffBySessionChange && !m_isSuspending)
		{
			m_isLightsTurnedOffBySessionChange = false;
			if (isBacklightOn && m_shouldRestoreLightsWhenSessionResumes)
				result.ledAction = LedAction::SwitchOn;
			m_shouldRestoreLightsWhenSessionResumes = false;
		}

		result.shouldPauseGrabbing = shouldPauseGrabbing(policy);
		return result;
	}

	void noteBacklightEnabledWhileHeldOff()
	{
		m_isLightsTurnedOffBySessionChange = true;
		m_shouldRestoreLightsWhenSessionResumes = true;
	}

	void clearEnding() { m_isEnding = false; }

	void clearSessionPause()
	{
		m_isEnding = false;
		m_isSessionLocked = false;
		m_isDisplayOff = false;
		m_isSuspending = false;
		m_isLightsTurnedOffBySessionChange = false;
		m_shouldRestoreLightsWhenSessionResumes = false;
	}

	bool isEnding() const { return m_isEnding; }
	bool isSessionLocked() const { return m_isSessionLocked; }
	bool isSuspending() const { return m_isSuspending; }
	bool isDisplayOff() const { return m_isDisplayOff; }
	bool isLightsTurnedOffBySessionChange() const { return m_isLightsTurnedOffBySessionChange; }
	bool shouldRestoreLightsWhenSessionResumes() const { return m_shouldRestoreLightsWhenSessionResumes; }

private:
	bool m_isEnding = false;
	bool m_isLightsTurnedOffBySessionChange = false;
	bool m_shouldRestoreLightsWhenSessionResumes = false;
	bool m_isSessionLocked = false;
	bool m_isDisplayOff = false;
	bool m_isSuspending = false;
};
