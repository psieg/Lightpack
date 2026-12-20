/*
 * D3D10GrabberPolicy.hpp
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

#include <QList>
#include <QObject>
#include <QThread>
#include <cstdint>
#include <memory>

namespace D3D10GrabberPolicy
{

// Bounded wait timeout for GUI-thread shared-memory mutex acquisition (never INFINITE).
constexpr std::uint32_t kMutexWaitTimeoutMs = 50u;
// Bounded wait timeout for worker thread teardown during shutdown.
constexpr unsigned long kShutdownThreadWaitMs = 2000ul;
// Bounded wait timeout for injector thread teardown during shutdown.
// Must exceed LibraryInjector.c's INJECT_WAIT_DELAY (2000 ms in Release) so an
// in-flight Inject() finishes cleanly before shutdown falls back to detaching.
constexpr unsigned long kInjectorShutdownThreadWaitMs = 3000ul;

// Win32 WaitForSingleObject return values mirrored for cross-platform unit testing.
constexpr std::uint32_t kWaitObject0 = 0x00000000u;
constexpr std::uint32_t kWaitAbandoned = 0x00000080u;
constexpr std::uint32_t kWaitTimeout = 0x00000102u;
constexpr std::uint32_t kWaitFailed = 0xFFFFFFFFu;

enum class MutexWaitOutcome
{
	Acquired,   // WAIT_OBJECT_0: caller owns mutex and shared data is consistent; must release.
	Abandoned,  // WAIT_ABANDONED: caller owns mutex, previous owner died; recover state and release.
	TimedOut,   // WAIT_TIMEOUT: caller does not own mutex; do not touch shared memory or release.
	Failed      // WAIT_FAILED or unexpected: caller does not own mutex; do not touch shared memory or release.
};

inline MutexWaitOutcome classifyMutexWaitResult(std::uint32_t waitResult)
{
	switch (waitResult)
	{
	case kWaitObject0:
		return MutexWaitOutcome::Acquired;
	case kWaitAbandoned:
		return MutexWaitOutcome::Abandoned;
	case kWaitTimeout:
		return MutexWaitOutcome::TimedOut;
	case kWaitFailed:
	default:
		return MutexWaitOutcome::Failed;
	}
}

inline bool ownsMutex(MutexWaitOutcome outcome)
{
	return outcome == MutexWaitOutcome::Acquired || outcome == MutexWaitOutcome::Abandoned;
}

inline bool canReadSharedFrame(MutexWaitOutcome outcome)
{
	return outcome == MutexWaitOutcome::Acquired;
}

inline bool shouldRecoverAbandonedSharedFrame(MutexWaitOutcome outcome)
{
	return outcome == MutexWaitOutcome::Abandoned;
}

template <typename GrabbedScreenT, typename ScreenInfoT>
inline void populatePrimaryScreenForGrab(QList<ScreenInfoT> *result, const QList<GrabbedScreenT> &screensWithWidgets)
{
	if (!result)
		return;
	result->clear();
	if (!screensWithWidgets.isEmpty() && screensWithWidgets[0].screenInfo.rect.isValid()) {
		result->append(screensWithWidgets[0].screenInfo);
	}
}

// GUI-thread-owned detach control block for pre-armed QThread teardown.
// Connecting QThread::finished with Qt::QueuedConnection before thread->start()
// eliminates the TOCTOU leak window in QThreadPrivate::finish() where finished()
// is emitted before isFinished() becomes true.
template <typename WorkerT>
struct DetachedThreadState
{
	WorkerT *worker = nullptr;
	QThread *thread = nullptr;
	bool detached = false;
	bool finishedObserved = false;

	void finalizeIfReady()
	{
		if (!detached || !finishedObserved)
			return;
		QThread *t = thread;
		WorkerT *w = worker;
		thread = nullptr;
		worker = nullptr;
		if (t) {
			t->wait();
		}
		delete w;
		if (t) {
			t->deleteLater();
		}
	}
};

template <typename WorkerT>
inline std::shared_ptr<DetachedThreadState<WorkerT>> armThreadCleanup(QThread *thread)
{
	auto state = std::make_shared<DetachedThreadState<WorkerT>>();
	if (thread) {
		QObject::connect(thread, &QThread::finished, thread, [state]() {
			state->finishedObserved = true;
			state->finalizeIfReady();
		}, Qt::QueuedConnection);
	}
	return state;
}

template <typename WorkerT>
inline void detachThreadCleanup(
	std::unique_ptr<QThread> &thread,
	std::unique_ptr<WorkerT> &worker,
	std::shared_ptr<DetachedThreadState<WorkerT>> &state)
{
	if (!state) {
		state = armThreadCleanup<WorkerT>(thread.get());
		if (thread && thread->isFinished()) {
			state->finishedObserved = true;
		}
	}
	state->worker = worker.release();
	state->thread = thread.release();
	state->detached = true;
	state->finalizeIfReady();
	state.reset();
}

} // namespace D3D10GrabberPolicy
