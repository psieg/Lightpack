/*
 * GrabManagerRecoveryTest.cpp
 *
 *	Project: Prismatik
 *
 *	Prismatik is a free, open-source software: you can redistribute it and/or
 *	modify it under the terms of the GNU General Public License as published
 *	by the Free Software Foundation, either version 2 of the License, or
 *	(at your option) any later version.
 *
 *	Prismatik and Lightpack files is distributed in the hope that it will be useful,
 *	but WITHOUT ANY WARRANTY; without even the implied warranty of
 *	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.	See the
 *	GNU General Public License for more details.
 *
 *	You should have received a copy of the GNU General Public License
 *	along with this program.	If not, see <http://www.gnu.org/licenses/>.
 *
 */

#include "GrabManagerRecoveryTest.hpp"
#include "../grab/include/D3D10GrabberPolicy.hpp"
#include "../src/GrabManagerPolicy.hpp"
#include "../src/GrabWidget.hpp"

#include <QApplication>
#include <QFocusEvent>
#include <QMouseEvent>
#include <QSignalSpy>
#include <QtTest>
#include <memory>

namespace {

void sendMousePress(QWidget &widget, const QPoint &localPos, Qt::MouseButton button, Qt::MouseButtons buttons)
{
	const QPoint globalPos = widget.mapToGlobal(localPos);
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
	QMouseEvent ev(QEvent::MouseButtonPress, QPointF(localPos), QPointF(globalPos), button, buttons, Qt::NoModifier);
#else
	QMouseEvent ev(QEvent::MouseButtonPress, localPos, globalPos, button, buttons, Qt::NoModifier);
#endif
	QApplication::sendEvent(&widget, &ev);
}

void sendMouseMove(QWidget &widget, const QPoint &localPos, Qt::MouseButtons buttons)
{
	const QPoint globalPos = widget.mapToGlobal(localPos);
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
	QMouseEvent ev(QEvent::MouseMove, QPointF(localPos), QPointF(globalPos), Qt::NoButton, buttons, Qt::NoModifier);
#else
	QMouseEvent ev(QEvent::MouseMove, localPos, globalPos, Qt::NoButton, buttons, Qt::NoModifier);
#endif
	QApplication::sendEvent(&widget, &ev);
}

void sendMouseRelease(QWidget &widget, const QPoint &localPos, Qt::MouseButton button, Qt::MouseButtons buttons)
{
	const QPoint globalPos = widget.mapToGlobal(localPos);
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
	QMouseEvent ev(QEvent::MouseButtonRelease, QPointF(localPos), QPointF(globalPos), button, buttons, Qt::NoModifier);
#else
	QMouseEvent ev(QEvent::MouseButtonRelease, localPos, globalPos, button, buttons, Qt::NoModifier);
#endif
	QApplication::sendEvent(&widget, &ev);
}

} // namespace

void GrabManagerRecoveryTest::testGrabWidgetNormalDragAndRelease()
{
	GrabWidget widget(3, AllowMove | AllowResize);
	widget.resize(120, 120);
	widget.show();

	QSignalSpy startedSpy(&widget, &GrabWidget::resizeOrMoveStarted);
	QSignalSpy completedSpy(&widget, &GrabWidget::resizeOrMoveCompleted);

	const QPoint center = widget.rect().center();
	sendMousePress(widget, center, Qt::LeftButton, Qt::LeftButton);
	QCOMPARE(startedSpy.count(), 1);
	QCOMPARE(startedSpy.at(0).at(0).toInt(), 3);
	QCOMPARE(completedSpy.count(), 0);

	// Moving while left button is still held must not prematurely complete drag.
	sendMouseMove(widget, center + QPoint(5, 5), Qt::LeftButton);
	QCOMPARE(completedSpy.count(), 0);

	sendMouseRelease(widget, center + QPoint(5, 5), Qt::LeftButton, Qt::NoButton);
	QCOMPARE(completedSpy.count(), 1);
	QCOMPARE(completedSpy.at(0).at(0).toInt(), 3);

	// Hiding after normal release must not emit a duplicate completion.
	widget.hide();
	QCOMPARE(completedSpy.count(), 1);
}

void GrabManagerRecoveryTest::testGrabWidgetHideMidDragEmitsCompletedOnce()
{
	GrabWidget widget(7, AllowMove | AllowResize);
	widget.resize(120, 120);
	widget.show();

	QSignalSpy startedSpy(&widget, &GrabWidget::resizeOrMoveStarted);
	QSignalSpy completedSpy(&widget, &GrabWidget::resizeOrMoveCompleted);

	// Start a resize drag from the top-left corner.
	sendMousePress(widget, QPoint(2, 2), Qt::LeftButton, Qt::LeftButton);
	QCOMPARE(startedSpy.count(), 1);
	QCOMPARE(completedSpy.count(), 0);

	// Hiding mid-drag must reset cmd and emit resizeOrMoveCompleted(7).
	widget.hide();
	QCOMPARE(completedSpy.count(), 1);
	QCOMPARE(completedSpy.at(0).at(0).toInt(), 7);

	// A late release event after hide must not emit a duplicate completion.
	sendMouseRelease(widget, QPoint(2, 2), Qt::LeftButton, Qt::NoButton);
	QCOMPARE(completedSpy.count(), 1);
}

void GrabManagerRecoveryTest::testGrabWidgetDestroyMidDragEmitsCompletedOnce()
{
	auto widget = std::make_unique<GrabWidget>(5, AllowMove | AllowResize);
	widget->resize(120, 120);
	widget->show();

	int startedCount = 0;
	int completedCount = 0;
	int lastCompletedId = -1;
	QObject::connect(widget.get(), &GrabWidget::resizeOrMoveStarted, this, [&](int) {
		++startedCount;
	});
	QObject::connect(widget.get(), &GrabWidget::resizeOrMoveCompleted, this, [&](int id) {
		++completedCount;
		lastCompletedId = id;
	});

	sendMousePress(*widget, widget->rect().center(), Qt::LeftButton, Qt::LeftButton);
	QCOMPARE(startedCount, 1);
	QCOMPARE(completedCount, 0);

	// Destroy directly without hiding first; ~GrabWidget() must release the drag latch.
	widget.reset();
	QCOMPARE(completedCount, 1);
	QCOMPARE(lastCompletedId, 5);
}

void GrabManagerRecoveryTest::testGrabWidgetDeactivateFocusAndUngrabMidDrag()
{
	GrabWidget widget(2, AllowMove | AllowResize);
	widget.resize(120, 120);
	widget.show();

	QSignalSpy startedSpy(&widget, &GrabWidget::resizeOrMoveStarted);
	QSignalSpy completedSpy(&widget, &GrabWidget::resizeOrMoveCompleted);
	const QPoint center = widget.rect().center();

	// 1. ApplicationDeactivate (e.g., Alt+Tab, UAC prompt, screen lock)
	sendMousePress(widget, center, Qt::LeftButton, Qt::LeftButton);
	QCOMPARE(startedSpy.count(), 1);
	QEvent appDeactivate(QEvent::ApplicationDeactivate);
	QApplication::sendEvent(&widget, &appDeactivate);
	QCOMPARE(completedSpy.count(), 1);
	QCOMPARE(completedSpy.at(0).at(0).toInt(), 2);

	// 2. WindowDeactivate
	sendMousePress(widget, center, Qt::LeftButton, Qt::LeftButton);
	QCOMPARE(startedSpy.count(), 2);
	QEvent winDeactivate(QEvent::WindowDeactivate);
	QApplication::sendEvent(&widget, &winDeactivate);
	QCOMPARE(completedSpy.count(), 2);

	// 3. UngrabMouse (OS stole mouse capture)
	sendMousePress(widget, center, Qt::LeftButton, Qt::LeftButton);
	QCOMPARE(startedSpy.count(), 3);
	QEvent ungrab(QEvent::UngrabMouse);
	QApplication::sendEvent(&widget, &ungrab);
	QCOMPARE(completedSpy.count(), 3);

	// 4. FocusOut
	sendMousePress(widget, center, Qt::LeftButton, Qt::LeftButton);
	QCOMPARE(startedSpy.count(), 4);
	QFocusEvent focusOut(QEvent::FocusOut, Qt::ActiveWindowFocusReason);
	QApplication::sendEvent(&widget, &focusOut);
	QCOMPARE(completedSpy.count(), 4);

	// 5. Disabling the widget mid-drag
	sendMousePress(widget, center, Qt::LeftButton, Qt::LeftButton);
	QCOMPARE(startedSpy.count(), 5);
	widget.setEnabled(false);
	QCOMPARE(completedSpy.count(), 5);
	widget.setEnabled(true);

	// 6. Explicit cancelResizeOrMove() (used on session pause)
	sendMousePress(widget, center, Qt::LeftButton, Qt::LeftButton);
	QCOMPARE(startedSpy.count(), 6);
	widget.cancelResizeOrMove();
	QCOMPARE(completedSpy.count(), 6);
	// Calling cancelResizeOrMove() again when already NOP is a no-op.
	widget.cancelResizeOrMove();
	QCOMPARE(completedSpy.count(), 6);
}

void GrabManagerRecoveryTest::testGrabWidgetLostReleaseAndChordedButtonCancelDrag()
{
	GrabWidget widget(4, AllowMove | AllowResize);
	widget.resize(120, 120);
	widget.show();

	QSignalSpy startedSpy(&widget, &GrabWidget::resizeOrMoveStarted);
	QSignalSpy completedSpy(&widget, &GrabWidget::resizeOrMoveCompleted);
	const QPoint center = widget.rect().center();

	// Missed mouseReleaseEvent recovered on next mouseMoveEvent with LeftButton up.
	sendMousePress(widget, center, Qt::LeftButton, Qt::LeftButton);
	QCOMPARE(startedSpy.count(), 1);
	QCOMPARE(completedSpy.count(), 0);
	sendMouseMove(widget, center + QPoint(4, 4), Qt::NoButton);
	QCOMPARE(completedSpy.count(), 1);

	// Pressing a second button while dragging (chorded press) cancels cleanly instead of dropping cmd silently.
	sendMousePress(widget, center, Qt::LeftButton, Qt::LeftButton);
	QCOMPARE(startedSpy.count(), 2);
	sendMousePress(widget, center, Qt::RightButton, Qt::LeftButton | Qt::RightButton);
	QCOMPARE(completedSpy.count(), 2);
}

void GrabManagerRecoveryTest::testGrabWidgetSetIdMidDragCancelsCleanly()
{
	GrabWidget widget(6, AllowMove | AllowResize);
	widget.resize(120, 120);
	widget.show();

	QSignalSpy startedSpy(&widget, &GrabWidget::resizeOrMoveStarted);
	QSignalSpy completedSpy(&widget, &GrabWidget::resizeOrMoveCompleted);
	const QPoint center = widget.rect().center();

	sendMousePress(widget, center, Qt::LeftButton, Qt::LeftButton);
	QCOMPARE(startedSpy.count(), 1);
	QCOMPARE(startedSpy.at(0).at(0).toInt(), 6);

	// Reassigning the same ID must not cancel an active drag.
	widget.setId(6);
	QCOMPARE(completedSpy.count(), 0);

	// Changing ID mid-drag must emit resizeOrMoveCompleted with the previous ID once and reset cmd.
	widget.setId(9);
	QCOMPARE(widget.getId(), 9);
	QCOMPARE(completedSpy.count(), 1);
	QCOMPARE(completedSpy.at(0).at(0).toInt(), 6);

	// Subsequent hide/release must not double-emit.
	widget.hide();
	sendMouseRelease(widget, center, Qt::LeftButton, Qt::NoButton);
	QCOMPARE(completedSpy.count(), 1);
}

void GrabManagerRecoveryTest::testGrabWidgetNonDraggableAndRightClickDoNotPause()
{
	GrabWidget staticWidget(1, 0);
	staticWidget.resize(120, 120);
	staticWidget.show();

	QSignalSpy startedSpy(&staticWidget, &GrabWidget::resizeOrMoveStarted);
	QSignalSpy completedSpy(&staticWidget, &GrabWidget::resizeOrMoveCompleted);
	QSignalSpy rightClickSpy(&staticWidget, &GrabWidget::mouseRightButtonClicked);

	const QPoint center = staticWidget.rect().center();
	sendMousePress(staticWidget, center, Qt::LeftButton, Qt::LeftButton);
	sendMouseRelease(staticWidget, center, Qt::LeftButton, Qt::NoButton);
	QCOMPARE(startedSpy.count(), 0);
	QCOMPARE(completedSpy.count(), 0);

	// Right-click emits mouseRightButtonClicked without pausing grabbing.
	sendMousePress(staticWidget, center, Qt::RightButton, Qt::RightButton);
	sendMouseRelease(staticWidget, center, Qt::RightButton, Qt::NoButton);
	QCOMPARE(rightClickSpy.count(), 1);
	QCOMPARE(startedSpy.count(), 0);
	QCOMPARE(completedSpy.count(), 0);
}

void GrabManagerRecoveryTest::testGrabWidgetWithAndWithoutConfigWidgetLifecycle()
{
	{
		// Without AllowCoefConfig | AllowEnableConfig: m_configWidget must be null-initialized safely.
		GrabWidget noConfig(0, AllowMove);
		QCOMPARE(noConfig.isAreaEnabled(), true);
		noConfig.setAreaEnabled(false);
		QCOMPARE(noConfig.isAreaEnabled(), true);
	}
	{
		// With AllowCoefConfig | AllowEnableConfig: m_configWidget is created and cleaned up without leaking.
		GrabWidget withConfig(1, AllowCoefConfig | AllowEnableConfig | AllowMove | AllowResize);
		withConfig.setAreaEnabled(false);
		QCOMPARE(withConfig.isAreaEnabled(), false);
		withConfig.setAreaEnabled(true);
		QCOMPARE(withConfig.isAreaEnabled(), true);
	}
}

void GrabManagerRecoveryTest::testDragPauseTrackerSingleMultiAndReset()
{
	GrabManagerPolicy::DragPauseTracker tracker;
	QCOMPARE(tracker.isPaused(), false);
	QCOMPARE(tracker.activeCount(), static_cast<std::size_t>(0));

	// Duplicate start for the same widget is idempotent.
	tracker.onResizeOrMoveStarted(0);
	tracker.onResizeOrMoveStarted(0);
	QCOMPARE(tracker.isPaused(), true);
	QCOMPARE(tracker.activeCount(), static_cast<std::size_t>(1));

	// Completing an unrelated widget does not clear widget 0.
	tracker.onResizeOrMoveCompleted(99);
	QCOMPARE(tracker.isPaused(), true);

	// Second widget overlaps with first; tracker stays paused until both finish.
	tracker.onResizeOrMoveStarted(1);
	QCOMPARE(tracker.activeCount(), static_cast<std::size_t>(2));
	tracker.onResizeOrMoveCompleted(1);
	QCOMPARE(tracker.isPaused(), true);
	QCOMPARE(tracker.activeCount(), static_cast<std::size_t>(1));

	// Removing widget 0 (e.g., LED count decreased) clears its pause latch immediately.
	tracker.onWidgetRemoved(0);
	QCOMPARE(tracker.isPaused(), false);
	QCOMPARE(tracker.activeCount(), static_cast<std::size_t>(0));

	// Explicit reset (GrabManager::start / setVisibleLedWidgets(false) / setSessionPaused) clears all.
	tracker.onResizeOrMoveStarted(2);
	tracker.onResizeOrMoveStarted(3);
	QCOMPARE(tracker.isPaused(), true);
	tracker.reset();
	QCOMPARE(tracker.isPaused(), false);
	QCOMPARE(tracker.activeCount(), static_cast<std::size_t>(0));
}

void GrabManagerRecoveryTest::testDragPauseTrackerWiredToRealGrabWidgets()
{
	GrabManagerPolicy::DragPauseTracker tracker;

	auto w0 = std::make_unique<GrabWidget>(0, AllowMove | AllowResize);
	auto w1 = std::make_unique<GrabWidget>(1, AllowMove | AllowResize);
	w0->resize(100, 100);
	w1->resize(100, 100);
	w0->show();
	w1->show();

	QObject::connect(w0.get(), &GrabWidget::resizeOrMoveStarted, this, [&](int id) {
		tracker.onResizeOrMoveStarted(id);
	});
	QObject::connect(w0.get(), &GrabWidget::resizeOrMoveCompleted, this, [&](int id) {
		tracker.onResizeOrMoveCompleted(id);
	});
	QObject::connect(w1.get(), &GrabWidget::resizeOrMoveStarted, this, [&](int id) {
		tracker.onResizeOrMoveStarted(id);
	});
	QObject::connect(w1.get(), &GrabWidget::resizeOrMoveCompleted, this, [&](int id) {
		tracker.onResizeOrMoveCompleted(id);
	});

	// Start dragging both widgets.
	sendMousePress(*w0, w0->rect().center(), Qt::LeftButton, Qt::LeftButton);
	sendMousePress(*w1, w1->rect().center(), Qt::LeftButton, Qt::LeftButton);
	QCOMPARE(tracker.isPaused(), true);
	QCOMPARE(tracker.activeCount(), static_cast<std::size_t>(2));

	// Hiding w0 clears only w0; w1 still holds the latch.
	w0->hide();
	QCOMPARE(tracker.isPaused(), true);
	QCOMPARE(tracker.activeCount(), static_cast<std::size_t>(1));

	// Destroying w1 mid-drag clears w1 and unpauses grabbing.
	w1.reset();
	QCOMPARE(tracker.isPaused(), false);
	QCOMPARE(tracker.activeCount(), static_cast<std::size_t>(0));
}

void GrabManagerRecoveryTest::testRunningStatePlanAndMutualExclusion()
{
	// Normal desktop start: primary starts, FPS timer starts.
	{
		const auto plan = GrabManagerPolicy::planRunningState(true, true, false, false, false);
		QCOMPARE(plan.startPrimary, true);
		QCOMPARE(plan.stopPrimary, false);
		QCOMPARE(plan.stopD3d10, false);
		QCOMPARE(plan.startFpsTimer, true);
		QCOMPARE(plan.stopTimers, false);
	}

	// D3D10 active while shouldGrab == true: primary stays stopped (or is stopped for mutual exclusion).
	{
		const auto plan = GrabManagerPolicy::planRunningState(true, true, true, true, true);
		QCOMPARE(plan.startPrimary, false);
		QCOMPARE(plan.stopPrimary, true);
		QCOMPARE(plan.stopD3d10, false);
		QCOMPARE(plan.startFpsTimer, true);
		QCOMPARE(plan.stopTimers, false);
	}

	// shouldGrab == false (stopped, session paused, or device error): BOTH primary and D3D10 stop.
	{
		const auto plan = GrabManagerPolicy::planRunningState(false, true, false, true, true);
		QCOMPARE(plan.startPrimary, false);
		QCOMPARE(plan.stopPrimary, false);
		QCOMPARE(plan.stopD3d10, true);
		QCOMPARE(plan.startFpsTimer, false);
		QCOMPARE(plan.stopTimers, true);
	}
	{
		const auto plan = GrabManagerPolicy::planRunningState(false, true, true, true, true);
		QCOMPARE(plan.stopPrimary, true);
		QCOMPARE(plan.stopD3d10, true);
		QCOMPARE(plan.stopTimers, true);
	}

	// Missing primary grabber must not request starting primary or FPS timer.
	{
		const auto plan = GrabManagerPolicy::planRunningState(true, false, false, false, false);
		QCOMPARE(plan.startPrimary, false);
		QCOMPARE(plan.startFpsTimer, false);
		QCOMPARE(plan.stopTimers, false);
	}
}

void GrabManagerRecoveryTest::testD3d10ReinitAndGrabberTypeChangeTransitions()
{
	// reinitDx1011Grabber() case 1: D3D10 was active (primary stopped), then D3D10 is disabled/deleted.
	// Reconciling with shouldGrab == true MUST resume primary grabber so grabbing never halts.
	{
		const auto afterDelete = GrabManagerPolicy::planRunningState(
			/*shouldGrab=*/true,
			/*hasPrimary=*/true,
			/*primaryRunning=*/false,
			/*hasD3d10=*/false,
			/*d3d10Running=*/false);
		QCOMPARE(afterDelete.startPrimary, true);
		QCOMPARE(afterDelete.stopD3d10, false);
		QCOMPARE(afterDelete.startFpsTimer, true);
	}

	// reinitDx1011Grabber() case 2: D3D10 was active, then recreated (new instance starts stopped).
	// Primary resumes until the new D3D10Grabber requests handoff again.
	{
		const auto afterRecreate = GrabManagerPolicy::planRunningState(
			/*shouldGrab=*/true,
			/*hasPrimary=*/true,
			/*primaryRunning=*/false,
			/*hasD3d10=*/true,
			/*d3d10Running=*/false);
		QCOMPARE(afterRecreate.startPrimary, true);
		QCOMPARE(afterRecreate.stopPrimary, false);
	}

	// reinitDx1011Grabber() case 3: shouldGrab == false (e.g. session paused or user stopped).
	// Primary must stay stopped after D3D10 is torn down.
	{
		const auto whilePaused = GrabManagerPolicy::planRunningState(
			/*shouldGrab=*/false,
			/*hasPrimary=*/true,
			/*primaryRunning=*/false,
			/*hasD3d10=*/false,
			/*d3d10Running=*/false);
		QCOMPARE(whilePaused.startPrimary, false);
		QCOMPARE(whilePaused.stopTimers, true);
	}

	// onGrabberTypeChanged() case 1: DX10/11 enabled in settings, but NO fullscreen DX app is running.
	// Switching primary grabber must start the new primary grabber, NOT D3D10Grabber.
	{
		const auto afterTypeSwitchDesktop = GrabManagerPolicy::planRunningState(
			/*shouldGrab=*/true,
			/*hasPrimary=*/true,
			/*primaryRunning=*/false,
			/*hasD3d10=*/true,
			/*d3d10Running=*/false);
		QCOMPARE(afterTypeSwitchDesktop.startPrimary, true);
		QCOMPARE(afterTypeSwitchDesktop.stopD3d10, false);
	}

	// onGrabberTypeChanged() case 2: Fullscreen DX app IS actively grabbing via D3D10Grabber.
	// Switching primary grabber leaves D3D10Grabber owning capture and keeps new primary stopped.
	{
		const auto afterTypeSwitchInGame = GrabManagerPolicy::planRunningState(
			/*shouldGrab=*/true,
			/*hasPrimary=*/true,
			/*primaryRunning=*/false,
			/*hasD3d10=*/true,
			/*d3d10Running=*/true);
		QCOMPARE(afterTypeSwitchInGame.startPrimary, false);
		QCOMPARE(afterTypeSwitchInGame.stopD3d10, false);
	}
}

void GrabManagerRecoveryTest::testD3d10HandoffRequestTransitions()
{
	using GrabManagerPolicy::D3d10HandoffAction;

	// Fullscreen DX app requests start while grabbing is enabled and DX10/11 is enabled.
	QCOMPARE(
		GrabManagerPolicy::planD3d10Handoff(true, true, true, true),
		D3d10HandoffAction::StartD3d10AndReconcile);

	// Post-start reconcile if D3D10 start succeeded -> stops primary grabber.
	{
		const auto succeeded = GrabManagerPolicy::planRunningState(true, true, true, true, true);
		QCOMPARE(succeeded.stopPrimary, true);
		QCOMPARE(succeeded.startPrimary, false);
	}

	// Post-start reconcile if D3D10 start failed (e.g., !m_isInited) -> primary stays/starts running.
	{
		const auto failedStart = GrabManagerPolicy::planRunningState(true, true, false, true, false);
		QCOMPARE(failedStart.startPrimary, true);
		QCOMPARE(failedStart.stopPrimary, false);
	}

	// Start request must be ignored when grabbing is disabled, session-paused, or DX10/11 is disabled.
	QCOMPARE(GrabManagerPolicy::planD3d10Handoff(true, false, true, true), D3d10HandoffAction::Ignore);
	QCOMPARE(GrabManagerPolicy::planD3d10Handoff(true, true, false, true), D3d10HandoffAction::Ignore);
	QCOMPARE(GrabManagerPolicy::planD3d10Handoff(true, true, true, false), D3d10HandoffAction::Ignore);

	// Stop request always stops D3D10 and reconciles:
	QCOMPARE(GrabManagerPolicy::planD3d10Handoff(false, true, true, true), D3d10HandoffAction::StopD3d10AndReconcile);
	QCOMPARE(GrabManagerPolicy::planD3d10Handoff(false, false, true, true), D3d10HandoffAction::StopD3d10AndReconcile);

	// After stop: resumes primary when shouldGrab == true, keeps primary stopped when shouldGrab == false.
	QCOMPARE(GrabManagerPolicy::planRunningState(true, true, false, true, false).startPrimary, true);
	QCOMPARE(GrabManagerPolicy::planRunningState(false, true, false, true, false).startPrimary, false);
}

void GrabManagerRecoveryTest::testD3d10MutexWaitClassificationAndTimeouts()
{
	using D3D10GrabberPolicy::MutexWaitOutcome;

	// Timeout constants must be strictly finite (never Win32 INFINITE == 0xFFFFFFFF).
	QVERIFY(D3D10GrabberPolicy::kMutexWaitTimeoutMs > 0u);
	QVERIFY(D3D10GrabberPolicy::kMutexWaitTimeoutMs < 1000u);
	QVERIFY(D3D10GrabberPolicy::kMutexWaitTimeoutMs != D3D10GrabberPolicy::kWaitFailed);
	QVERIFY(D3D10GrabberPolicy::kShutdownThreadWaitMs > 0ul);
	QVERIFY(D3D10GrabberPolicy::kShutdownThreadWaitMs <= 10000ul);

	// WAIT_OBJECT_0: acquired normally -> owns mutex, safe to read shared memory.
	{
		const auto outcome = D3D10GrabberPolicy::classifyMutexWaitResult(D3D10GrabberPolicy::kWaitObject0);
		QCOMPARE(outcome, MutexWaitOutcome::Acquired);
		QCOMPARE(D3D10GrabberPolicy::ownsMutex(outcome), true);
		QCOMPARE(D3D10GrabberPolicy::canReadSharedFrame(outcome), true);
		QCOMPARE(D3D10GrabberPolicy::shouldRecoverAbandonedSharedFrame(outcome), false);
	}

	// WAIT_ABANDONED: previous owner died -> caller OWNS mutex (MUST release), must recover/discard torn frame.
	{
		const auto outcome = D3D10GrabberPolicy::classifyMutexWaitResult(D3D10GrabberPolicy::kWaitAbandoned);
		QCOMPARE(outcome, MutexWaitOutcome::Abandoned);
		QCOMPARE(D3D10GrabberPolicy::ownsMutex(outcome), true);
		QCOMPARE(D3D10GrabberPolicy::canReadSharedFrame(outcome), false);
		QCOMPARE(D3D10GrabberPolicy::shouldRecoverAbandonedSharedFrame(outcome), true);
	}

	// WAIT_TIMEOUT: caller does NOT own mutex -> must NOT release and must NOT read shared memory.
	{
		const auto outcome = D3D10GrabberPolicy::classifyMutexWaitResult(D3D10GrabberPolicy::kWaitTimeout);
		QCOMPARE(outcome, MutexWaitOutcome::TimedOut);
		QCOMPARE(D3D10GrabberPolicy::ownsMutex(outcome), false);
		QCOMPARE(D3D10GrabberPolicy::canReadSharedFrame(outcome), false);
		QCOMPARE(D3D10GrabberPolicy::shouldRecoverAbandonedSharedFrame(outcome), false);
	}

	// WAIT_FAILED & unknown wait codes: caller does NOT own mutex -> must NOT release or read shared memory.
	for (std::uint32_t rc : { D3D10GrabberPolicy::kWaitFailed, 0x000000C0u, 0x12345678u }) {
		const auto outcome = D3D10GrabberPolicy::classifyMutexWaitResult(rc);
		QCOMPARE(outcome, MutexWaitOutcome::Failed);
		QCOMPARE(D3D10GrabberPolicy::ownsMutex(outcome), false);
		QCOMPARE(D3D10GrabberPolicy::canReadSharedFrame(outcome), false);
		QCOMPARE(D3D10GrabberPolicy::shouldRecoverAbandonedSharedFrame(outcome), false);
	}
}
