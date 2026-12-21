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

inline bool isValidArgbImageLayout(int width, int height, int bitsPerPixel, int bytesPerLine)
{
	if (!isValidScreenDimensions(width, height))
		return false;
	if (bitsPerPixel != 32)
		return false;
	if (bytesPerLine <= 0 || (bytesPerLine % 4) != 0)
		return false;

	const std::int64_t minBytesPerLine = static_cast<std::int64_t>(width) * 4;
	return static_cast<std::int64_t>(bytesPerLine) >= minBytesPerLine;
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
// Uses a short-lived mutex only for guard registration/unregistration and
// dispatch lookup (never held across blocking X11 calls or fallback callbacks).
// Supports nesting, out-of-order multi-threaded teardown, and intervening
// custom handlers without deadlocking or recursing infinitely.
template <typename Traits>
class ScopedErrorHandlerGuard
{
public:
	using DisplayType = typename Traits::DisplayType;
	using EventType = typename Traits::EventType;
	using HandlerType = typename Traits::HandlerType;

	explicit ScopedErrorHandlerGuard(DisplayType *display)
		: m_display(display)
	{
		std::lock_guard<std::mutex> lock(mutex());
		const bool wasEmpty = (s_head == nullptr);
		const HandlerType prev = Traits::setHandler(&ScopedErrorHandlerGuard::handleError);
		m_previousHandler = prev;
		if (wasEmpty) {
			if (prev != &ScopedErrorHandlerGuard::handleError) {
				if (s_hasUnrestoredBaseHandler) {
					m_restoresInterveningHandler = true;
				} else {
					s_baseHandler = prev;
					m_restoresInterveningHandler = false;
				}
			} else {
				m_restoresInterveningHandler = false;
			}
		} else {
			m_restoresInterveningHandler = (prev != &ScopedErrorHandlerGuard::handleError);
		}

		m_prev = nullptr;
		m_next = s_head;
		if (s_head != nullptr) {
			s_head->m_prev = this;
		}
		s_head = this;
	}

	~ScopedErrorHandlerGuard()
	{
		std::lock_guard<std::mutex> lock(mutex());
		const bool wasHead = (s_head == this);
		ScopedErrorHandlerGuard *const newerGuard = m_prev;
		if (m_prev != nullptr) {
			m_prev->m_next = m_next;
		} else if (s_head == this) {
			s_head = m_next;
		}
		if (m_next != nullptr) {
			m_next->m_prev = m_prev;
		}
		m_prev = nullptr;
		m_next = nullptr;

		auto restoreIfStillOurs = [](HandlerType handlerToRestore) -> bool {
			const HandlerType replaced = Traits::setHandler(handlerToRestore);
			if (replaced != &ScopedErrorHandlerGuard::handleError) {
				// Preserve any handler installed externally while this guard was active.
				Traits::setHandler(replaced);
				return false;
			}
			return true;
		};

		if (m_restoresInterveningHandler) {
			if (wasHead) {
				restoreIfStillOurs(m_previousHandler);
				if (s_head == nullptr) {
					s_hasUnrestoredBaseHandler = true;
				}
			} else if (newerGuard != nullptr && !newerGuard->m_restoresInterveningHandler) {
				newerGuard->m_previousHandler = m_previousHandler;
				newerGuard->m_restoresInterveningHandler = true;
			}
		} else if (s_head == nullptr) {
			s_hasUnrestoredBaseHandler = !restoreIfStillOurs(s_baseHandler);
		}
	}

	ScopedErrorHandlerGuard(const ScopedErrorHandlerGuard &) = delete;
	ScopedErrorHandlerGuard &operator=(const ScopedErrorHandlerGuard &) = delete;

	bool hadError() const
	{
		std::lock_guard<std::mutex> lock(mutex());
		return m_hadError;
	}

	unsigned char errorCode() const
	{
		std::lock_guard<std::mutex> lock(mutex());
		return m_errorCode;
	}

	unsigned char requestCode() const
	{
		std::lock_guard<std::mutex> lock(mutex());
		return m_requestCode;
	}

	unsigned char minorCode() const
	{
		std::lock_guard<std::mutex> lock(mutex());
		return m_minorCode;
	}

private:
	static std::mutex &mutex()
	{
		static std::mutex m;
		return m;
	}

	static int handleError(DisplayType *display, EventType *event)
	{
		struct ActiveFallbackNode
		{
			HandlerType handler;
			ActiveFallbackNode *prev;
		};

		thread_local ActiveFallbackNode *activeFallbacks = nullptr;

		auto isActiveFallback = [](HandlerType candidate) -> bool {
			for (ActiveFallbackNode *node = activeFallbacks; node != nullptr; node = node->prev) {
				if (node->handler == candidate)
					return true;
			}
			return false;
		};

		struct ActiveFallbackScope
		{
			ActiveFallbackNode *&head;
			ActiveFallbackNode node;
			ActiveFallbackScope(ActiveFallbackNode *&h, HandlerType handler)
				: head(h)
				, node{ handler, h }
			{
				head = &node;
			}
			~ActiveFallbackScope()
			{
				head = node.prev;
			}
		};

		HandlerType fallback = nullptr;
		{
			std::lock_guard<std::mutex> lock(mutex());
			for (ScopedErrorHandlerGuard *cur = s_head; cur != nullptr; cur = cur->m_next) {
				if (event && cur->m_display && display == cur->m_display) {
					if (!cur->m_hadError) {
						cur->m_hadError = true;
						cur->m_errorCode = event->error_code;
						cur->m_requestCode = event->request_code;
						cur->m_minorCode = event->minor_code;
					}
					return 0;
				}
				if (fallback == nullptr
					&& cur->m_previousHandler != nullptr
					&& cur->m_previousHandler != &ScopedErrorHandlerGuard::handleError
					&& !isActiveFallback(cur->m_previousHandler))
				{
					fallback = cur->m_previousHandler;
				}
			}
			if (fallback == nullptr
				&& s_baseHandler != nullptr
				&& s_baseHandler != &ScopedErrorHandlerGuard::handleError
				&& !isActiveFallback(s_baseHandler))
			{
				fallback = s_baseHandler;
			}
		}

		if (fallback != nullptr) {
			ActiveFallbackScope scope(activeFallbacks, fallback);
			return fallback(display, event);
		}
		return 0;
	}

	static inline ScopedErrorHandlerGuard *s_head = nullptr;
	static inline HandlerType s_baseHandler = nullptr;
	static inline bool s_hasUnrestoredBaseHandler = false;

	DisplayType *m_display = nullptr;
	ScopedErrorHandlerGuard *m_prev = nullptr;
	ScopedErrorHandlerGuard *m_next = nullptr;
	HandlerType m_previousHandler = nullptr;
	bool m_restoresInterveningHandler = false;
	bool m_hadError = false;
	unsigned char m_errorCode = 0;
	unsigned char m_requestCode = 0;
	unsigned char m_minorCode = 0;
};

} // namespace X11Recovery
