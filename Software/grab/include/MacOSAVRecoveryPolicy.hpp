/*
 * MacOSAVRecoveryPolicy.hpp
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
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace MacOSAVRecovery
{

using DisplayId = std::uint32_t;

constexpr std::uint64_t kInitialRetryDelayMs = 250;
constexpr std::uint64_t kMaxRetryDelayMs = 5000;
constexpr std::uint64_t kInterruptionRecoveryDelayMs = 5000;
constexpr std::uint32_t kMaxBackoffShift = 5; // 250 << 5 = 8000 -> clamped to 5000

enum class CaptureHealth : std::uint8_t
{
	Missing,
	Running,
	Interrupted,
	NeedsRecovery
};

enum class GrabOutcome : std::uint8_t
{
	Ok,
	FrameNotReady,
	Error
};

inline GrabOutcome aggregateGrabResults(
	std::size_t totalScreens,
	std::size_t errorCount,
	bool anyNewFrame,
	bool anyBufferCleared,
	bool anyValidBuffer)
{
	if (anyNewFrame)
		return GrabOutcome::Ok;
	if (anyBufferCleared && anyValidBuffer)
		return GrabOutcome::Ok;
	if (totalScreens > 0 && errorCount >= totalScreens)
		return GrabOutcome::Error;
	return GrabOutcome::FrameNotReady;
}

// Returns true if any display that held a valid pixel buffer before reallocate()
// no longer holds a valid buffer after reallocate() (e.g. errored or unplugged),
// so grabScreens() can surface that buffer loss to GrabberBase even when healthy
// sibling monitors remain static.
inline bool didReallocationClearAnyBuffer(
	const std::unordered_set<DisplayId>& oldDisplaysWithBuffer,
	const std::unordered_set<DisplayId>& newDisplaysWithBuffer)
{
	for (const DisplayId id : oldDisplaysWithBuffer) {
		if (newDisplaysWithBuffer.find(id) == newDisplaysWithBuffer.end())
			return true;
	}
	return false;
}

struct ScreenDescriptor
{
	DisplayId displayId = 0;
	int x = 0;
	int y = 0;
	int width = 0;
	int height = 0;

	bool operator==(const ScreenDescriptor& other) const
	{
		return displayId == other.displayId
			&& x == other.x
			&& y == other.y
			&& width == other.width
			&& height == other.height;
	}

	bool operator!=(const ScreenDescriptor& other) const
	{
		return !(*this == other);
	}
};

struct ExistingCaptureInfo
{
	DisplayId displayId = 0;
	CaptureHealth health = CaptureHealth::Running;
	std::uint64_t stateTimestampMs = 0;
};

struct DisplayRecoveryState
{
	std::uint32_t consecutiveFailures = 0;
	bool hasPendingRetry = false;
	std::uint64_t lastFailureMs = 0;
	std::uint64_t backoffDelayMs = 0;
	bool forceRecreate = false;
};

struct ReconciliationPlan
{
	bool screenLayoutChanged = false;
	std::vector<DisplayId> displaysToRemove;
	std::vector<DisplayId> displaysToTeardownForBackoff;
	std::vector<DisplayId> displaysToCreateOrRecreate;
	std::vector<DisplayId> displaysWithRectChange;
	std::vector<DisplayId> displaysDeferredByBackoff;
	std::vector<DisplayId> displaysToKeep;

	bool needsReallocation() const
	{
		return screenLayoutChanged
			|| !displaysToRemove.empty()
			|| !displaysToTeardownForBackoff.empty()
			|| !displaysToCreateOrRecreate.empty();
	}
};

inline std::uint64_t computeBackoffDelayMs(std::uint32_t failureCount)
{
	if (failureCount == 0)
		return 0;

	const std::uint32_t shift = (std::min)(failureCount - 1u, kMaxBackoffShift);
	const std::uint64_t delay = kInitialRetryDelayMs << shift;
	return (std::min)(delay, kMaxRetryDelayMs);
}

inline bool isBackoffElapsed(std::uint64_t nowMs, std::uint64_t lastFailureMs, std::uint64_t backoffDelayMs)
{
	return nowMs >= lastFailureMs && (nowMs - lastFailureMs) >= backoffDelayMs;
}

inline bool shouldResetBackoffOnSession(SystemSession::Status status)
{
	switch (status)
	{
	case SystemSession::Status::DisplayOn:
	case SystemSession::Status::Resuming:
	case SystemSession::Status::ResumingAutomatic:
	case SystemSession::Status::Unlocking:
		return true;
	default:
		return false;
	}
}

inline double computeTargetFramerate(int grabIntervalMs, double displayRefreshRateHz)
{
	const double requestedFps = grabIntervalMs > 0
		? (1000.0 / static_cast<double>(grabIntervalMs))
		: 1.0;
	if (displayRefreshRateHz > 0.0 && std::isfinite(displayRefreshRateHz))
		return (std::min)(requestedFps, displayRefreshRateHz);
	return requestedFps;
}

inline double computeSafeScalingRatio(double rawScalingRatio)
{
	if (rawScalingRatio <= 0.0 || !std::isfinite(rawScalingRatio))
		return 1.0;
	return rawScalingRatio;
}

inline bool haveScreensChanged(
	const std::vector<ScreenDescriptor>& previous,
	const std::vector<ScreenDescriptor>& current)
{
	if (previous.empty() || previous.size() != current.size())
		return !(previous.empty() && current.empty());

	for (std::size_t i = 0; i < current.size(); ++i)
	{
		if (previous[i] != current[i])
			return true;
	}
	return false;
}

class RecoveryTracker
{
public:
	ReconciliationPlan planReconciliation(
		const std::vector<ScreenDescriptor>& previousScreens,
		const std::vector<ScreenDescriptor>& desiredScreens,
		const std::vector<ExistingCaptureInfo>& existingCaptures,
		std::uint64_t nowMs) const
	{
		ReconciliationPlan plan;
		plan.screenLayoutChanged = haveScreensChanged(previousScreens, desiredScreens);

		std::unordered_map<DisplayId, ScreenDescriptor> prevByDisplay;
		prevByDisplay.reserve(previousScreens.size());
		for (const auto& screen : previousScreens)
		{
			prevByDisplay.emplace(screen.displayId, screen);
		}

		std::vector<ScreenDescriptor> uniqueDesired;
		uniqueDesired.reserve(desiredScreens.size());
		std::unordered_set<DisplayId> desiredSet;
		desiredSet.reserve(desiredScreens.size());
		for (const auto& screen : desiredScreens)
		{
			if (desiredSet.insert(screen.displayId).second)
				uniqueDesired.push_back(screen);
		}

		std::unordered_map<DisplayId, ExistingCaptureInfo> existingByDisplay;
		existingByDisplay.reserve(existingCaptures.size());
		for (const auto& capture : existingCaptures)
		{
			if (desiredSet.find(capture.displayId) == desiredSet.end())
			{
				if (existingByDisplay.find(capture.displayId) == existingByDisplay.end())
					plan.displaysToRemove.push_back(capture.displayId);
			}
			existingByDisplay.emplace(capture.displayId, capture);
		}

		for (const auto& desired : uniqueDesired)
		{
			const DisplayId displayId = desired.displayId;
			const auto prevIt = prevByDisplay.find(displayId);
			const bool rectChanged = (prevIt != prevByDisplay.end() && prevIt->second != desired);
			if (rectChanged)
				plan.displaysWithRectChange.push_back(displayId);

			const auto stateIt = m_states.find(displayId);
			const bool forced = (stateIt != m_states.end() && stateIt->second.forceRecreate);

			const auto existingIt = existingByDisplay.find(displayId);
			const bool hasExisting = (existingIt != existingByDisplay.end()
				&& existingIt->second.health != CaptureHealth::Missing);

			if (!hasExisting)
			{
				if (rectChanged || forced || stateIt == m_states.end() || !stateIt->second.hasPendingRetry)
				{
					plan.displaysToCreateOrRecreate.push_back(displayId);
				}
				else if (isBackoffElapsed(nowMs, stateIt->second.lastFailureMs, stateIt->second.backoffDelayMs))
				{
					plan.displaysToCreateOrRecreate.push_back(displayId);
				}
				else
				{
					plan.displaysDeferredByBackoff.push_back(displayId);
				}
				continue;
			}

			const ExistingCaptureInfo& existing = existingIt->second;
			switch (existing.health)
			{
			case CaptureHealth::Running:
				if (rectChanged)
				{
					plan.displaysToCreateOrRecreate.push_back(displayId);
				}
				else
				{
					if (stateIt != m_states.end() && stateIt->second.forceRecreate)
					{
						stateIt->second.forceRecreate = false;
						if (stateIt->second.consecutiveFailures == 0 && !stateIt->second.hasPendingRetry)
							m_states.erase(stateIt);
					}
					plan.displaysToKeep.push_back(displayId);
				}
				break;

			case CaptureHealth::Interrupted:
				if (rectChanged || forced
					|| isBackoffElapsed(nowMs, existing.stateTimestampMs, kInterruptionRecoveryDelayMs))
				{
					plan.displaysToCreateOrRecreate.push_back(displayId);
				}
				else
				{
					plan.displaysDeferredByBackoff.push_back(displayId);
				}
				break;

			case CaptureHealth::NeedsRecovery:
				if (rectChanged || forced)
					plan.displaysToCreateOrRecreate.push_back(displayId);
				else
					plan.displaysToTeardownForBackoff.push_back(displayId);
				break;

			case CaptureHealth::Missing:
				plan.displaysToCreateOrRecreate.push_back(displayId);
				break;
			}
		}

		return plan;
	}

	void recordFailure(DisplayId displayId, std::uint64_t nowMs)
	{
		DisplayRecoveryState& state = m_states[displayId];
		if (state.consecutiveFailures < (std::numeric_limits<std::uint32_t>::max)())
			++state.consecutiveFailures;
		state.hasPendingRetry = true;
		state.lastFailureMs = nowMs;
		state.backoffDelayMs = computeBackoffDelayMs(state.consecutiveFailures);
		state.forceRecreate = false;
	}

	void recordCaptureStarted(DisplayId displayId)
	{
		const auto it = m_states.find(displayId);
		if (it == m_states.end())
			return;
		// Keep consecutiveFailures until an actual frame arrives so rapid
		// start->runtime-error loops still escalate backoff.
		it->second.hasPendingRetry = false;
		it->second.lastFailureMs = 0;
		it->second.backoffDelayMs = 0;
		it->second.forceRecreate = false;
	}

	void recordFrameReceived(DisplayId displayId)
	{
		m_states.erase(displayId);
	}

	void resetBackoffForDisplay(DisplayId displayId)
	{
		m_states.erase(displayId);
	}

	void forgetDisplay(DisplayId displayId)
	{
		m_states.erase(displayId);
	}

	void pruneAbsentDisplays(const std::vector<ScreenDescriptor>& desiredScreens)
	{
		std::unordered_set<DisplayId> desiredSet;
		desiredSet.reserve(desiredScreens.size());
		for (const auto& screen : desiredScreens)
			desiredSet.insert(screen.displayId);

		for (auto it = m_states.begin(); it != m_states.end(); )
		{
			if (desiredSet.find(it->first) == desiredSet.end())
				it = m_states.erase(it);
			else
				++it;
		}
	}

	void onWakeOrDisplayChange(const std::vector<ExistingCaptureInfo>& existingCaptures)
	{
		std::unordered_map<DisplayId, CaptureHealth> healthByDisplay;
		healthByDisplay.reserve(existingCaptures.size());
		for (const auto& cap : existingCaptures)
			healthByDisplay[cap.displayId] = cap.health;

		for (auto it = m_states.begin(); it != m_states.end(); )
		{
			const auto healthIt = healthByDisplay.find(it->first);
			const bool isHealthyRunning = (healthIt != healthByDisplay.end()
				&& healthIt->second == CaptureHealth::Running);
			if (isHealthyRunning)
			{
				it = m_states.erase(it);
			}
			else
			{
				it->second.consecutiveFailures = 0;
				it->second.hasPendingRetry = false;
				it->second.lastFailureMs = 0;
				it->second.backoffDelayMs = 0;
				it->second.forceRecreate = true;
				++it;
			}
		}

		for (const auto& cap : existingCaptures)
		{
			if (cap.health == CaptureHealth::Interrupted || cap.health == CaptureHealth::NeedsRecovery)
			{
				DisplayRecoveryState& state = m_states[cap.displayId];
				state.consecutiveFailures = 0;
				state.hasPendingRetry = false;
				state.lastFailureMs = 0;
				state.backoffDelayMs = 0;
				state.forceRecreate = true;
			}
		}
	}

	void resetAll()
	{
		m_states.clear();
	}

	bool hasPendingRetry(DisplayId displayId) const
	{
		const auto it = m_states.find(displayId);
		return it != m_states.end() && it->second.hasPendingRetry;
	}

	std::uint32_t failureCount(DisplayId displayId) const
	{
		const auto it = m_states.find(displayId);
		return it != m_states.end() ? it->second.consecutiveFailures : 0u;
	}

	std::uint64_t currentBackoffDelayMs(DisplayId displayId) const
	{
		const auto it = m_states.find(displayId);
		return (it != m_states.end() && it->second.hasPendingRetry) ? it->second.backoffDelayMs : 0u;
	}

private:
	// Mutable solely so planReconciliation() can clear stale forceRecreate
	// flags when an Interrupted session self-resumes to Running.
	mutable std::unordered_map<DisplayId, DisplayRecoveryState> m_states;
};

} // namespace MacOSAVRecovery
