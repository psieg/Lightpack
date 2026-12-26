/*
 * GrabManagerPolicy.hpp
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

#include <cstddef>
#include <cstdint>
#include <set>

namespace GrabManagerPolicy
{

class DragPauseTracker
{
public:
	void onResizeOrMoveStarted(int widgetId)
	{
		m_activeWidgetIds.insert(widgetId);
	}

	void onResizeOrMoveCompleted(int widgetId)
	{
		m_activeWidgetIds.erase(widgetId);
	}

	void onWidgetRemoved(int widgetId)
	{
		m_activeWidgetIds.erase(widgetId);
	}

	void reset()
	{
		m_activeWidgetIds.clear();
	}

	bool isPaused() const
	{
		return !m_activeWidgetIds.empty();
	}

	std::size_t activeCount() const
	{
		return m_activeWidgetIds.size();
	}

private:
	std::set<int> m_activeWidgetIds;
};

class FrameEpochGate
{
public:
	std::uint64_t advance(bool willGrab)
	{
		m_acceptingFrames = false;
		++m_epoch;
		return willGrab ? m_epoch : 0;
	}

	bool tryAccept(std::uint64_t epoch)
	{
		if (epoch != 0 && epoch == m_epoch)
		{
			m_acceptingFrames = true;
			return true;
		}
		return false;
	}

	bool isAcceptingFrames() const
	{
		return m_acceptingFrames;
	}

	std::uint64_t epoch() const
	{
		return m_epoch;
	}

private:
	std::uint64_t m_epoch{ 0 };
	bool m_acceptingFrames{ false };
};

struct RunningStatePlan
{
	bool startPrimary{ false };
	bool stopPrimary{ false };
	bool stopD3d10{ false };
	bool startFpsTimer{ false };
	bool stopTimers{ false };
};

inline RunningStatePlan planRunningState(
	bool shouldGrab,
	bool hasPrimaryGrabber,
	bool primaryRunning,
	bool hasD3d10Grabber,
	bool d3d10Running)
{
	RunningStatePlan plan;

	if (shouldGrab)
	{
		plan.startFpsTimer = hasPrimaryGrabber;
		if (hasD3d10Grabber && d3d10Running)
		{
			// D3D10Grabber owns capture while a fullscreen DX app is active; enforce mutual exclusion.
			plan.stopPrimary = hasPrimaryGrabber && primaryRunning;
		}
		else
		{
			plan.startPrimary = hasPrimaryGrabber && !primaryRunning;
		}
		return plan;
	}

	plan.stopTimers = true;
	plan.stopPrimary = hasPrimaryGrabber && primaryRunning;
	plan.stopD3d10 = hasD3d10Grabber && d3d10Running;
	return plan;
}

enum class D3d10HandoffAction
{
	Ignore,
	StartD3d10AndReconcile,
	StopD3d10AndReconcile
};

inline D3d10HandoffAction planD3d10Handoff(
	bool isStartRequested,
	bool shouldGrab,
	bool dx1011Enabled,
	bool hasD3d10Grabber)
{
	if (!hasD3d10Grabber)
		return D3d10HandoffAction::Ignore;

	if (isStartRequested)
	{
		if (shouldGrab && dx1011Enabled)
			return D3d10HandoffAction::StartD3d10AndReconcile;
		return D3d10HandoffAction::Ignore;
	}

	return D3d10HandoffAction::StopD3d10AndReconcile;
}

} // namespace GrabManagerPolicy
