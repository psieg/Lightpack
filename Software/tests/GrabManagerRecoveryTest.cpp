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
#include "../grab/include/GrabberBase.hpp"
#include "../grab/include/GrabberContext.hpp"
#include "../src/GrabManagerPolicy.hpp"
#include "../src/GrabWidget.hpp"

#include <QApplication>
#include <QCoreApplication>
#include <QFocusEvent>
#include <QMetaObject>
#include <QMouseEvent>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QThread>
#include <QtTest>
#include <atomic>
#include <memory>
#include <vector>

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
	// Injector shutdown wait must exceed LibraryInjector.c INJECT_WAIT_DELAY (2000 ms)
	// so a single slow Inject() finishes before falling back to detach cleanup.
	QVERIFY(D3D10GrabberPolicy::kInjectorShutdownThreadWaitMs > 2000ul);
	QVERIFY(D3D10GrabberPolicy::kInjectorShutdownThreadWaitMs <= 10000ul);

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

namespace {

class D3d10DispatchTestGrabber : public GrabberBase
{
public:
	D3d10DispatchTestGrabber(QObject *parent, GrabberContext *ctx)
		: GrabberBase(parent, ctx)
	{}

	const char * name() const override { return "D3d10DispatchTestGrabber"; }

	void setPrimaryScreenRect(const QRect &rect)
	{
		_screensWithWidgets.clear();
		GrabbedScreen screen;
		screen.screenInfo.rect = rect;
		_screensWithWidgets.append(screen);
	}

	void clearPrimaryScreens()
	{
		_screensWithWidgets.clear();
	}

	void setSolidArgbFrame(unsigned char r, unsigned char g, unsigned char b)
	{
		if (_screensWithWidgets.isEmpty())
			return;
		const QRect rect = _screensWithWidgets[0].screenInfo.rect;
		const size_t rowBytes = static_cast<size_t>(rect.width()) * 4u;
		const size_t totalBytes = rowBytes * static_cast<size_t>(rect.height());
		m_frame.resize(totalBytes);
		// BufferFormatArgb stores bytes in little-endian BGRA order (B=0, G=1, R=2, A=3).
		for (size_t i = 0; i < totalBytes; i += 4u) {
			m_frame[i + 0] = b;
			m_frame[i + 1] = g;
			m_frame[i + 2] = r;
			m_frame[i + 3] = 255u;
		}
		_screensWithWidgets[0].imgData = m_frame.data();
		_screensWithWidgets[0].imgDataSize = m_frame.size();
		_screensWithWidgets[0].bytesPerRow = rowBytes;
		_screensWithWidgets[0].imgFormat = BufferFormatArgb;
	}

	bool useEmptyStub = false;
	bool inited = true;
	bool started = false;
	int reallocateCount = 0;
	int grabScreensCount = 0;

protected:
	QList<ScreenInfo> * screensWithWidgets(QList<ScreenInfo> *result, const QList<GrabWidget *> &grabWidgets) override
	{
		Q_UNUSED(grabWidgets);
		if (useEmptyStub) {
			if (result)
				result->clear();
			return result;
		}
		D3D10GrabberPolicy::populatePrimaryScreenForGrab(result, _screensWithWidgets);
		return result;
	}

	bool reallocate(const QList<ScreenInfo> &grabScreens) override
	{
		Q_UNUSED(grabScreens);
		++reallocateCount;
		return true;
	}

	GrabResult grabScreens() override
	{
		++grabScreensCount;
		if (started)
			return GrabResultOk;
		if (inited) {
			emit grabberStateChangeRequested(true);
			return GrabResultFrameNotReady;
		}
		return GrabResultFrameNotReady;
	}

private:
	std::vector<unsigned char> m_frame;
};

class BlockingDetachTestWorker : public QObject
{
public:
	BlockingDetachTestWorker(std::atomic<bool> &gate, std::atomic<bool> &entered, std::atomic<int> &destroyed)
		: m_gate(gate)
		, m_entered(entered)
		, m_destroyed(destroyed)
	{}

	~BlockingDetachTestWorker() override
	{
		m_destroyed.fetch_add(1, std::memory_order_relaxed);
	}

	void blockUntilReleased()
	{
		m_entered.store(true, std::memory_order_release);
		while (!m_gate.load(std::memory_order_acquire)) {
			QThread::msleep(2);
		}
	}

private:
	std::atomic<bool> &m_gate;
	std::atomic<bool> &m_entered;
	std::atomic<int> &m_destroyed;
};

} // namespace

void GrabManagerRecoveryTest::testGrabberBaseGrabDispatchAndD3d10ScreensWithWidgets()
{
	// Verify populatePrimaryScreenForGrab() directly for null/empty/invalid/valid inputs.
	{
		QList<GrabbedScreen> screens;
		QList<ScreenInfo> out;
		ScreenInfo stale;
		stale.rect = QRect(1, 2, 3, 4);
		out.append(stale);

		D3D10GrabberPolicy::populatePrimaryScreenForGrab<GrabbedScreen, ScreenInfo>(nullptr, screens);

		D3D10GrabberPolicy::populatePrimaryScreenForGrab(&out, screens);
		QCOMPARE(out.size(), 0);

		GrabbedScreen invalidScreen;
		invalidScreen.screenInfo.rect = QRect();
		screens.append(invalidScreen);
		out.append(stale);
		D3D10GrabberPolicy::populatePrimaryScreenForGrab(&out, screens);
		QCOMPARE(out.size(), 0);

		screens[0].screenInfo.rect = QRect(0, 0, 1920, 1080);
		D3D10GrabberPolicy::populatePrimaryScreenForGrab(&out, screens);
		QCOMPARE(out.size(), 1);
		QCOMPARE(out[0].rect, QRect(0, 0, 1920, 1080));
	}

	// Exercise real GrabberBase::grab() -> screensWithWidgets() -> grabScreens() dispatch.
	GrabWidget widget(0, AllowMove);
	widget.setGeometry(10, 10, 20, 20);
	widget.show();

	QList<GrabWidget *> widgets;
	widgets.append(&widget);
	QList<QRgb> grabResult;

	GrabberContext ctx;
	ctx.grabWidgets = &widgets;
	ctx.grabResult = &grabResult;

	D3d10DispatchTestGrabber grabber(nullptr, &ctx);
	const QRect wRect = widget.deviceFrameGeometry();
	const QRect screenRect(wRect.left() - 4, wRect.top() - 4, wRect.width() + 16, wRect.height() + 16);
	grabber.setPrimaryScreenRect(screenRect);

	QList<GrabResult> attemptedResults;
	QList<bool> stateChangeRequests;
	QObject::connect(&grabber, &GrabberBase::frameGrabAttempted, this, [&](GrabResult r) {
		attemptedResults.append(r);
	});
	QObject::connect(&grabber, &GrabberBase::grabberStateChangeRequested, this, [&](bool req) {
		stateChangeRequests.append(req);
	});

	// 1. Regression check: empty screensWithWidgets() short-circuits in GrabberBase::grab()
	//    with GrabResultError and never reaches grabScreens().
	grabber.useEmptyStub = true;
	grabber.grab();
	QCOMPARE(grabber.grabScreensCount, 0);
	QCOMPARE(attemptedResults.size(), 1);
	QCOMPARE(attemptedResults.last(), GrabResultError);
	QCOMPARE(stateChangeRequests.size(), 0);

	// 2. Populated primary screen skips unnecessary reallocate(), reaches grabScreens(),
	//    and emits grabberStateChangeRequested(true) when inited but not yet started.
	grabber.useEmptyStub = false;
	grabber.grab();
	QCOMPARE(grabber.reallocateCount, 0);
	QCOMPARE(grabber.grabScreensCount, 1);
	QCOMPARE(stateChangeRequests.size(), 1);
	QCOMPARE(stateChangeRequests.last(), true);
	QCOMPARE(attemptedResults.last(), GrabResultFrameNotReady);

	// 3. Once started, grab() reaches grabScreens(), averages pixels, and emits GrabResultOk.
	grabber.started = true;
	grabber.setSolidArgbFrame(200u, 100u, 50u);
	grabber.grab();
	QCOMPARE(grabber.reallocateCount, 0);
	QCOMPARE(grabber.grabScreensCount, 2);
	QCOMPARE(attemptedResults.last(), GrabResultOk);
	QCOMPARE(grabResult.size(), 1);
	QCOMPARE(qRed(grabResult[0]), 200);
	QCOMPARE(qGreen(grabResult[0]), 100);
	QCOMPARE(qBlue(grabResult[0]), 50);
}

namespace
{
class MultiScreenStubGrabber : public GrabberBase
{
public:
	explicit MultiScreenStubGrabber(QObject *parent, GrabberContext *context)
		: GrabberBase(parent, context)
	{}

	const char *name() const override { return "MultiScreenStubGrabber"; }

	void setScreens(const QList<GrabbedScreen> &screens)
	{
		_screensWithWidgets = screens;
	}

	bool forceReallocate = false;
	bool reallocateResult = true;
	int reallocateCalls = 0;

protected:
	QList<ScreenInfo> *screensWithWidgets(QList<ScreenInfo> *result, const QList<GrabWidget *> &grabWidgets) override
	{
		Q_UNUSED(grabWidgets);
		result->clear();
		for (const GrabbedScreen &s : _screensWithWidgets)
			result->append(s.screenInfo);
		return result;
	}

	bool isReallocationNeeded(const QList<ScreenInfo> &grabScreens) const override
	{
		return forceReallocate || GrabberBase::isReallocationNeeded(grabScreens);
	}

	bool reallocate(const QList<ScreenInfo> &grabScreens) override
	{
		Q_UNUSED(grabScreens);
		++reallocateCalls;
		return reallocateResult;
	}

	GrabResult grabScreens() override
	{
		return GrabResultOk;
	}
};
} // namespace

void GrabManagerRecoveryTest::testGrabberBasePreservesIdleSiblingAndClampsTruncatedBuffer()
{
	GrabWidget w1(0, AllowMove);
	w1.setGeometry(10, 10, 20, 20);
	w1.show();
	GrabWidget w2(1, AllowMove);
	w2.setGeometry(500, 10, 20, 20);
	w2.show();

	QList<GrabWidget *> widgets{ &w1, &w2 };
	QList<QRgb> grabResult{ qRgb(1, 2, 3), qRgb(11, 22, 33) };
	GrabberContext ctx;
	ctx.grabWidgets = &widgets;
	ctx.grabResult = &grabResult;

	MultiScreenStubGrabber grabber(nullptr, &ctx);
	const QRect r1 = w1.deviceFrameGeometry().adjusted(-4, -4, 4, 4);
	const QRect r2 = w2.deviceFrameGeometry().adjusted(-4, -4, 4, 4);
	const size_t pitch1 = static_cast<size_t>(r1.width()) * 4u;
	std::vector<unsigned char> frame1(pitch1 * static_cast<size_t>(r1.height()));
	for (size_t i = 0; i < frame1.size(); i += 4u) {
		frame1[i + 0] = 60u;  // B
		frame1[i + 1] = 120u; // G
		frame1[i + 2] = 240u; // R
		frame1[i + 3] = 255u;
	}

	GrabbedScreen s1;
	s1.screenInfo.rect = r1;
	s1.imgData = frame1.data();
	s1.imgDataSize = frame1.size();
	s1.bytesPerRow = pitch1;
	s1.imgFormat = BufferFormatArgb;

	GrabbedScreen s2;
	s2.screenInfo.rect = r2;
	s2.imgData = nullptr; // awaiting first post-reallocation frame
	s2.imgDataSize = 0;
	s2.bytesPerRow = static_cast<size_t>(r2.width()) * 4u;
	s2.imgFormat = BufferFormatArgb;
	s2.preserveLastColorWhenEmpty = true;

	grabber.setScreens({ s1, s2 });

	// 1. Repeated reallocate failures emit GrabResultError without touching grabResult,
	//    log qCritical only once per failure streak, and reset once reallocate succeeds.
	{
		static int s_reallocCriticals = 0;
		s_reallocCriticals = 0;
		const QtMessageHandler prevHandler = qInstallMessageHandler([](QtMsgType type, const QMessageLogContext &, const QString &msg) {
			if (type == QtCriticalMsg && msg.contains(QLatin1String("couldn't reallocate grabbing buffer")))
				++s_reallocCriticals;
		});
		const auto restoreHandler = qScopeGuard([prevHandler]() {
			qInstallMessageHandler(prevHandler);
		});

		QSignalSpy attemptSpy(&grabber, &GrabberBase::frameGrabAttempted);
		grabber.forceReallocate = true;
		grabber.reallocateResult = false;
		grabber.grab();
		grabber.grab();
		QCOMPARE(attemptSpy.count(), 2);
		QCOMPARE(attemptSpy.last().at(0).value<GrabResult>(), GrabResultError);
		QCOMPARE(s_reallocCriticals, 1);
		QCOMPARE(grabResult[0], qRgb(1, 2, 3));
		QCOMPARE(grabResult[1], qRgb(11, 22, 33));

		grabber.reallocateResult = true;
		grabber.forceReallocate = false;
		grabber.grab();
		QCOMPARE(attemptSpy.last().at(0).value<GrabResult>(), GrabResultOk);
		QCOMPARE(grabResult.size(), 2);
		QCOMPARE(grabResult[0], qRgb(240, 120, 60));
		// Opt-in preserveLastColorWhenEmpty keeps prior color while awaiting first frame.
		QCOMPARE(grabResult[1], qRgb(11, 22, 33));

		// A new failure streak logs once again after recovery.
		grabber.forceReallocate = true;
		grabber.reallocateResult = false;
		grabber.grab();
		QCOMPARE(s_reallocCriticals, 2);
		grabber.forceReallocate = false;
		grabber.reallocateResult = true;
	}

	// 2. Default contract (preserveLastColorWhenEmpty == false, e.g. MacOSAVGrabber buffer loss)
	//    clears missing buffer to black instead of leaving stale LED colors frozen.
	s2.preserveLastColorWhenEmpty = false;
	grabber.setScreens({ s1, s2 });
	grabber.grab();
	QCOMPARE(grabResult[0], qRgb(240, 120, 60));
	QCOMPARE(grabResult[1], qRgb(0, 0, 0));

	// 3. Truncated buffer (imgData != nullptr, imgDataSize < effectivePitch) clamps to empty and outputs black safely.
	std::vector<unsigned char> tinyBuf(4u, 0xFFu);
	s1.imgData = tinyBuf.data();
	s1.imgDataSize = tinyBuf.size(); // < pitch1
	s2.preserveLastColorWhenEmpty = true;
	grabResult[1] = qRgb(11, 22, 33);
	grabber.setScreens({ s1, s2 });
	grabber.grab();
	QCOMPARE(grabResult[0], qRgb(0, 0, 0));
	QCOMPARE(grabResult[1], qRgb(11, 22, 33));
}

void GrabManagerRecoveryTest::testPreArmedThreadCleanupNormalAndDetached()
{
	// 1. Normal shutdown before timeout: worker & thread destroyed cleanly with no double-delete.
	{
		std::atomic<bool> gate{ true };
		std::atomic<bool> entered{ false };
		std::atomic<int> destroyed{ 0 };

		auto thread = std::make_unique<QThread>();
		auto worker = std::make_unique<BlockingDetachTestWorker>(gate, entered, destroyed);
		worker->moveToThread(thread.get());
		auto detachState = D3D10GrabberPolicy::armThreadCleanup<BlockingDetachTestWorker>(thread.get());
		thread->start();

		thread->quit();
		QVERIFY(thread->wait(2000));
		worker.reset();
		thread.reset();
		detachState.reset();
		QCoreApplication::processEvents();
		QCOMPARE(destroyed.load(), 1);
	}

	// 2. Timeout detach while thread is still blocked: queued finished() cleans up after exit.
	{
		std::atomic<bool> gate{ false };
		std::atomic<bool> entered{ false };
		std::atomic<int> destroyed{ 0 };

		auto thread = std::make_unique<QThread>();
		auto worker = std::make_unique<BlockingDetachTestWorker>(gate, entered, destroyed);
		worker->moveToThread(thread.get());
		auto detachState = D3D10GrabberPolicy::armThreadCleanup<BlockingDetachTestWorker>(thread.get());
		thread->start();

		QMetaObject::invokeMethod(worker.get(), [w = worker.get()]() {
			w->blockUntilReleased();
		}, Qt::QueuedConnection);
		QTRY_VERIFY(entered.load(std::memory_order_acquire));

		thread->quit();
		QCOMPARE(thread->wait(1), false);
		D3D10GrabberPolicy::detachThreadCleanup(thread, worker, detachState);
		QVERIFY(thread == nullptr);
		QVERIFY(worker == nullptr);
		QVERIFY(detachState == nullptr);
		QCOMPARE(destroyed.load(), 0);

		gate.store(true, std::memory_order_release);
		QTRY_COMPARE(destroyed.load(), 1);
		QCoreApplication::processEvents();
	}

	// 3. TOCTOU edge: finished() queued slot already ran before detachThreadCleanup() is called.
	{
		std::atomic<bool> gate{ true };
		std::atomic<bool> entered{ false };
		std::atomic<int> destroyed{ 0 };

		auto thread = std::make_unique<QThread>();
		auto worker = std::make_unique<BlockingDetachTestWorker>(gate, entered, destroyed);
		worker->moveToThread(thread.get());
		auto detachState = D3D10GrabberPolicy::armThreadCleanup<BlockingDetachTestWorker>(thread.get());
		thread->start();

		thread->quit();
		QTRY_VERIFY(detachState->finishedObserved);
		QCOMPARE(destroyed.load(), 0);

		D3D10GrabberPolicy::detachThreadCleanup(thread, worker, detachState);
		QCOMPARE(destroyed.load(), 1);
		QCoreApplication::processEvents();
	}
}

void GrabManagerRecoveryTest::testFrameEpochGateDiscardsStaleQueuedFrames()
{
	GrabManagerPolicy::FrameEpochGate gate;
	QObject receiver;
	QList<int> acceptedFrames;

	auto postFrame = [&](int frameId) {
		QMetaObject::invokeMethod(&receiver, [&gate, &acceptedFrames, frameId]() {
			if (gate.isAcceptingFrames())
				acceptedFrames.append(frameId);
		}, Qt::QueuedConnection);
	};
	auto advanceEpoch = [&](bool willGrab) {
		const std::uint64_t epoch = gate.advance(willGrab);
		if (epoch != 0) {
			QMetaObject::invokeMethod(&receiver, [&gate, epoch]() {
				gate.tryAccept(epoch);
			}, Qt::QueuedConnection);
		}
	};

	// Initially closed until started
	QVERIFY(!gate.isAcceptingFrames());
	postFrame(1);
	QCoreApplication::processEvents();
	QVERIFY(acceptedFrames.isEmpty());

	// Start grabbing -> fence opens gate for subsequent frames
	advanceEpoch(true);
	postFrame(2);
	QCoreApplication::processEvents();
	QCOMPARE(acceptedFrames, QList<int>({ 2 }));

	// Rapid pause + resume burst with a stale pre-pause frame already queued:
	// stale frame 3 sits ahead of the resume fence and must be discarded; post-resume frame 4 accepted.
	postFrame(3);
	advanceEpoch(false);
	advanceEpoch(true);
	postFrame(4);
	QCoreApplication::processEvents();
	QCOMPARE(acceptedFrames, QList<int>({ 2, 4 }));

	// Resume followed immediately by pause before the queued fence runs:
	// earlier fence must be ignored and frame 5 must not be accepted.
	advanceEpoch(true);
	advanceEpoch(false);
	postFrame(5);
	QCoreApplication::processEvents();
	QVERIFY(!gate.isAcceptingFrames());
	QCOMPARE(acceptedFrames, QList<int>({ 2, 4 }));
}
