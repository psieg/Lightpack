/*
 * X11RecoveryPolicy.hpp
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
#include <limits>
#include <mutex>

namespace X11Recovery
{

constexpr std::uint64_t kDisplayOpenInitialBackoffMs = 1000;
constexpr std::uint64_t kDisplayOpenMaxBackoffMs = 5000;
constexpr std::uint64_t kReallocateInitialBackoffMs = 500;
constexpr std::uint64_t kReallocateMaxBackoffMs = 5000;
constexpr std::uint32_t kImmediateGrabRetriesBeforeBackoff = 1;

struct RetryBackoff
{
	std::uint64_t initialDelayMs = kReallocateInitialBackoffMs;
	std::uint64_t maxDelayMs = kReallocateMaxBackoffMs;
	std::uint32_t failureCount = 0;
	std::uint64_t lastFailureMs = 0;

	RetryBackoff() = default;
	RetryBackoff(std::uint64_t initialMs, std::uint64_t maxMs)
		: initialDelayMs(initialMs)
		, maxDelayMs(maxMs)
	{}

	void reset()
	{
		failureCount = 0;
		lastFailureMs = 0;
	}

	std::uint64_t currentDelayMs() const
	{
		if (failureCount == 0 || initialDelayMs == 0 || maxDelayMs == 0)
			return 0;

		std::uint64_t delay = initialDelayMs;
		const std::uint32_t shifts = failureCount > 1 ? (failureCount - 1) : 0;
		for (std::uint32_t i = 0; i < shifts && delay < maxDelayMs; ++i) {
			if (delay > maxDelayMs / 2) {
				delay = maxDelayMs;
				break;
			}
			delay *= 2;
		}
		return delay < maxDelayMs ? delay : maxDelayMs;
	}

	bool canAttempt(std::uint64_t nowMs) const
	{
		if (failureCount == 0)
			return true;
		if (nowMs < lastFailureMs)
			return false;
		return (nowMs - lastFailureMs) >= currentDelayMs();
	}

	void recordFailure(std::uint64_t nowMs)
	{
		if (failureCount < (std::numeric_limits<std::uint32_t>::max)())
			++failureCount;
		lastFailureMs = nowMs;
	}
};

inline bool isValidScreenDimensions(int width, int height)
{
	return width > 0 && height > 0;
}

inline bool isValidScreenIndex(std::intptr_t screenIndex, int screenCount)
{
	return screenCount > 0
		&& screenIndex >= 0
		&& screenIndex < static_cast<std::intptr_t>(screenCount);
}

inline bool computeShmImageSize(
	std::int64_t bytesPerLine,
	std::int64_t height,
	std::size_t &outSize,
	std::size_t maxBytes = (std::numeric_limits<std::size_t>::max)())
{
	outSize = 0;
	if (bytesPerLine <= 0 || height <= 0 || maxBytes == 0)
		return false;

	const std::uint64_t bpl = static_cast<std::uint64_t>(bytesPerLine);
	const std::uint64_t h = static_cast<std::uint64_t>(height);
	const std::uint64_t limit = static_cast<std::uint64_t>(maxBytes);
	if (bpl > limit || h > limit / bpl)
		return false;

	outSize = static_cast<std::size_t>(bpl * h);
	return outSize > 0;
}

inline bool isValidShmId(int shmid)
{
	return shmid >= 0;
}

inline bool isValidShmAddr(const void *addr)
{
	const void *const kShmAtError = reinterpret_cast<const void *>(static_cast<std::uintptr_t>(-1));
	return addr != nullptr && addr != kShmAtError;
}

inline bool isXShmAttachSucceeded(int attachStatus, bool hadXError)
{
	return attachStatus != 0 && !hadXError;
}

inline bool isXShmGetImageSucceeded(int getImageStatus, bool hadXError)
{
	return getImageStatus != 0 && !hadXError;
}

inline bool shouldApplyGrabFailureBackoff(std::uint32_t consecutiveGrabFailures)
{
	return consecutiveGrabFailures > kImmediateGrabRetriesBeforeBackoff;
}

inline bool shouldAttemptReallocateWhenEmpty(
	bool hasDisplay,
	const RetryBackoff &reallocBackoff,
	std::uint64_t nowMs)
{
	return hasDisplay && reallocBackoff.canAttempt(nowMs);
}

// RAII guard for process-global Xlib-style error handlers.
// Supports nesting without deadlocking or recursing infinitely and forwards
// errors belonging to unrelated displays to the previously installed handler.
template <typename Traits>
class ScopedErrorHandlerGuard
{
public:
	using DisplayType = typename Traits::DisplayType;
	using EventType = typename Traits::EventType;
	using HandlerType = typename Traits::HandlerType;

	explicit ScopedErrorHandlerGuard(DisplayType *display)
		: m_lock(mutex())
		, m_display(display)
		, m_previousInstance(s_active)
		, m_previousHandler(nullptr)
	{
		s_active = this;
		m_previousHandler = Traits::setHandler(&ScopedErrorHandlerGuard::handleError);
		if (m_previousInstance == nullptr) {
			s_baseHandler = m_previousHandler;
		}
	}

	~ScopedErrorHandlerGuard()
	{
		Traits::setHandler(m_previousHandler);
		s_active = m_previousInstance;
	}

	ScopedErrorHandlerGuard(const ScopedErrorHandlerGuard &) = delete;
	ScopedErrorHandlerGuard &operator=(const ScopedErrorHandlerGuard &) = delete;

	bool hadError() const { return m_hadError; }
	unsigned char errorCode() const { return m_errorCode; }
	unsigned char requestCode() const { return m_requestCode; }
	unsigned char minorCode() const { return m_minorCode; }

private:
	static std::recursive_mutex &mutex()
	{
		static std::recursive_mutex m;
		return m;
	}

	static int handleError(DisplayType *display, EventType *event)
	{
		HandlerType fallback = nullptr;
		{
			std::lock_guard<std::recursive_mutex> lock(mutex());
			ScopedErrorHandlerGuard *cur = s_active;
			while (cur) {
				if (event && cur->m_display && display == cur->m_display) {
					if (!cur->m_hadError) {
						cur->m_hadError = true;
						cur->m_errorCode = event->error_code;
						cur->m_requestCode = event->request_code;
						cur->m_minorCode = event->minor_code;
					}
					return 0;
				}
				fallback = cur->m_previousHandler;
				cur = cur->m_previousInstance;
			}
			if (!fallback) {
				fallback = s_baseHandler;
			}
		}

		if (fallback && fallback != &ScopedErrorHandlerGuard::handleError) {
			return fallback(display, event);
		}
		return 0;
	}

	static inline ScopedErrorHandlerGuard *s_active = nullptr;
	static inline HandlerType s_baseHandler = nullptr;

	std::unique_lock<std::recursive_mutex> m_lock;
	DisplayType *m_display;
	ScopedErrorHandlerGuard *m_previousInstance;
	HandlerType m_previousHandler;
	bool m_hadError = false;
	unsigned char m_errorCode = 0;
	unsigned char m_requestCode = 0;
	unsigned char m_minorCode = 0;
};

} // namespace X11Recovery
