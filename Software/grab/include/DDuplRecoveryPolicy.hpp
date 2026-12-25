/*
 * DDuplRecoveryPolicy.hpp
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
#include <cstddef>
#include <cstdint>
#include <limits>

enum DDuplGrabberState
{
	Uninitialized,
	Ready,
	Allocated,
	LostAccess,
	AccessDeniedDesktop,
	AccessDeniedDuplication,
	TransientError,
	Unavailable
};

namespace DDuplRecovery
{

constexpr std::uint64_t kDesktopAccessDeniedRetryMs = 1000;
constexpr std::uint64_t kDuplicationAccessDeniedRetryMs = 5000;
constexpr std::uint64_t kTransientErrorRetryMs = 5000;
constexpr std::int32_t kHResultNotImpl = static_cast<std::int32_t>(0x80004001u);
constexpr std::int32_t kHResultInvalidArg = static_cast<std::int32_t>(0x80070057u);
constexpr std::int32_t kDxgiErrorUnsupported = static_cast<std::int32_t>(0x887A0004u);

inline bool shouldRetryAllocation(DDuplGrabberState state, std::uint64_t nowMs, std::uint64_t lastFailureMs)
{
	switch (state)
	{
	case Unavailable:
		return false;
	case AccessDeniedDesktop:
		return nowMs >= lastFailureMs && (nowMs - lastFailureMs) >= kDesktopAccessDeniedRetryMs;
	case AccessDeniedDuplication:
		return nowMs >= lastFailureMs && (nowMs - lastFailureMs) >= kDuplicationAccessDeniedRetryMs;
	case TransientError:
		return nowMs >= lastFailureMs && (nowMs - lastFailureMs) >= kTransientErrorRetryMs;
	case Uninitialized:
	case Ready:
	case LostAccess:
		return true;
	case Allocated:
		return false;
	}
	return false;
}

inline DDuplGrabberState stateAfterAdapterRefresh(DDuplGrabberState current)
{
	// Recreating the DXGI factory/adapters invalidates active device/duplication objects.
	return current == Allocated ? LostAccess : current;
}

inline bool shouldRefreshAdapters(
	DDuplGrabberState state,
	bool adaptersDirty,
	bool factoryCurrent,
	bool adaptersEmpty,
	std::uint64_t nowMs,
	std::uint64_t lastFailureMs)
{
	if (state == Unavailable)
		return false;

	const bool needsRefresh = adaptersDirty || !factoryCurrent || adaptersEmpty;
	if (!needsRefresh)
		return false;

	if (state == TransientError || state == AccessDeniedDesktop || state == AccessDeniedDuplication)
		return shouldRetryAllocation(state, nowMs, lastFailureMs);

	return true;
}

enum class AdapterEnsureAction
{
	UseExisting,
	DeferBackoff,
	RefreshNow
};

inline AdapterEnsureAction planAdapterEnsure(
	DDuplGrabberState state,
	bool adaptersDirty,
	bool factoryCurrent,
	bool adaptersEmpty,
	std::uint64_t nowMs,
	std::uint64_t lastFailureMs)
{
	if (state == Unavailable)
		return AdapterEnsureAction::DeferBackoff;

	const bool needsRefresh = adaptersDirty || !factoryCurrent || adaptersEmpty;
	if (!needsRefresh)
		return AdapterEnsureAction::UseExisting;

	if (shouldRefreshAdapters(state, adaptersDirty, factoryCurrent, adaptersEmpty, nowMs, lastFailureMs))
		return AdapterEnsureAction::RefreshNow;

	return adaptersEmpty ? AdapterEnsureAction::DeferBackoff : AdapterEnsureAction::UseExisting;
}

inline bool shouldRetryCooldown(std::uint64_t nowMs, std::uint64_t lastCheckMs, std::uint64_t cooldownMs)
{
	if (lastCheckMs == 0)
		return true;
	return nowMs >= lastCheckMs && (nowMs - lastCheckMs) >= cooldownMs;
}

inline bool shouldFallbackFromDuplicateOutput1(std::int32_t hr)
{
	return hr == kHResultNotImpl || hr == kHResultInvalidArg || hr == kDxgiErrorUnsupported;
}

struct PostAllocErrorTransition
{
	DDuplGrabberState nextState = TransientError;
	bool adaptersDirty = true;
	std::uint64_t nextLastRetryCheckMs = 0;
};

inline PostAllocErrorTransition transitionAfterGrabError(
	bool isAccessLostOrInvalidCall,
	bool hadSuccessfulFrameSinceAlloc,
	std::uint64_t nowMs)
{
	if (isAccessLostOrInvalidCall && hadSuccessfulFrameSinceAlloc)
		return { LostAccess, true, 0 };
	return { TransientError, true, nowMs };
}

inline bool shouldAllowOutputDiscoveryRefresh(
	DDuplGrabberState state,
	std::uint64_t nowMs,
	std::uint64_t lastFailureMs)
{
	if (state == Unavailable)
		return false;
	if (state == TransientError || state == AccessDeniedDesktop || state == AccessDeniedDuplication)
		return shouldRetryAllocation(state, nowMs, lastFailureMs);
	return true;
}

inline bool shouldRefreshForNullMonitor(
	DDuplGrabberState state,
	bool sawNullMonitor,
	bool matchedAnyOutput,
	bool noRecursion,
	std::uint64_t nowMs,
	std::uint64_t lastFailureMs,
	std::uint64_t lastNullMonitorCheckMs)
{
	if (noRecursion || !sawNullMonitor)
		return false;
	if (matchedAnyOutput
		&& (state == Allocated || state == AccessDeniedDesktop || state == AccessDeniedDuplication))
	{
		return false;
	}
	return shouldAllowOutputDiscoveryRefresh(state, nowMs, lastFailureMs)
		&& shouldRetryCooldown(nowMs, lastNullMonitorCheckMs, kTransientErrorRetryMs);
}

inline bool shouldRefreshForEmptyOutputs(
	DDuplGrabberState state,
	bool matchedAnyOutput,
	bool hasGrabWidgets,
	bool noRecursion,
	std::uint64_t nowMs,
	std::uint64_t lastFailureMs,
	std::uint64_t lastEmptyOutputCheckMs)
{
	if (noRecursion || matchedAnyOutput || !hasGrabWidgets)
		return false;
	return shouldAllowOutputDiscoveryRefresh(state, nowMs, lastFailureMs)
		&& shouldRetryCooldown(nowMs, lastEmptyOutputCheckMs, kTransientErrorRetryMs);
}

struct DisplayConfigCandidate
{
	bool targetAvailable = false;
	bool adapterMatches = false;
	bool advancedColorEnabled = false;
	bool whiteScaleOk = false;
};

inline int scoreDisplayConfigCandidate(const DisplayConfigCandidate& c)
{
	if (!c.targetAvailable)
		return -1;
	return (c.adapterMatches ? 4 : 0)
		+ (c.advancedColorEnabled ? 2 : 0)
		+ (c.whiteScaleOk ? 1 : 0);
}

inline bool isPermanentDuplicateOutputError(std::int32_t hr)
{
	// E_NOTIMPL indicates Desktop Duplication is fundamentally unsupported
	// on this OS/configuration; DXGI_ERROR_UNSUPPORTED can occur transiently
	// during hybrid-GPU switches, RDP sessions, or display reconfiguration.
	return hr == kHResultNotImpl;
}

inline bool shouldResetRecoveryBackoffOnSession(SystemSession::Status status)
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

struct BlackBufferLayout
{
	int width = 1;
	int height = 1;
	std::size_t bytesPerRow = 4;
	std::size_t totalBytes = 4;
};

inline BlackBufferLayout calculateBlackBufferLayout(
	int screenWidth,
	int screenHeight,
	std::uint8_t downscaleMipLevel,
	std::uint8_t rotation = 0)
{
	BlackBufferLayout layout;
	const int orientedWidth = (rotation % 2 == 1) ? screenHeight : screenWidth;
	const int orientedHeight = (rotation % 2 == 1) ? screenWidth : screenHeight;
	const int safeWidth = (std::max)(1, orientedWidth);
	const int safeHeight = (std::max)(1, orientedHeight);
	const std::uint8_t clampedShift = downscaleMipLevel < 30 ? downscaleMipLevel : 30;
	layout.width = (std::max)(1, safeWidth >> clampedShift);
	layout.height = (std::max)(1, safeHeight >> clampedShift);
	const std::size_t maxSize = (std::numeric_limits<std::size_t>::max)();
	if (static_cast<std::size_t>(layout.width) > maxSize / 4u)
		return { 0, 0, 0, 0 };
	layout.bytesPerRow = static_cast<std::size_t>(layout.width) * 4u;
	if (static_cast<std::size_t>(layout.height) > maxSize / layout.bytesPerRow)
		return { 0, 0, 0, 0 };
	layout.totalBytes = static_cast<std::size_t>(layout.height) * layout.bytesPerRow;
	return layout;
}

} // namespace DDuplRecovery
