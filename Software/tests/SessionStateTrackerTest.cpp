/*
 * SessionStateTrackerTest.cpp
 *
 *	Project: Prismatik
 *
 *	Prismatik is a free, open-source software: you can redistribute it and/or
 *	modify it under the terms of the GNU General Public License as published
 *	by the Free Software Foundation, either version 2 of the License, or
 *	(at your option) any later version.
 *
 *	Prismatik and Lightpack files is distributed in the hope that it will be
 *	useful, but WITHOUT ANY WARRANTY; without even the implied warranty of
 *	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.	See the GNU
 *	General Public License for more details.
 *
 *	You should have received a copy of the GNU General Public License
 *	along with this program.	If not, see <http://www.gnu.org/licenses/>.
 *
 */

#include "SessionStateTrackerTest.hpp"
#include "../src/SessionStateTracker.hpp"
#include "../src/SettingsDefaults.hpp"

#include <QtTest>

void SessionStateTrackerTest::testWindowsLockedScreensaverKeepsGrabbing()
{
	SessionStateTracker tracker;
	SessionStateTracker::Policy policy;
	policy.keepLightsOnAfterLock = true;
	policy.keepLightsOnAfterSuspend = false;
	policy.keepLightsOnAfterScreenOff = false;
	policy.pauseGrabbingOnLock = false;

	// Locking keeps LEDs on and keeps grabbing active for locked Windows screensavers
	auto r = tracker.onSessionChange(SystemSession::Status::Locking, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::None);
	QCOMPARE(r.shouldPauseGrabbing, false);
	QVERIFY(tracker.isSessionLocked());

	// Monitor power-saving sleep while locked pauses grabbing & turns LEDs off
	r = tracker.onSessionChange(SystemSession::Status::DisplayOff, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOff);
	QCOMPARE(r.shouldPauseGrabbing, true);
	QVERIFY(tracker.isDisplayOff());

	// Waking display while still locked resumes locked screensaver grabbing & restores LEDs
	r = tracker.onSessionChange(SystemSession::Status::DisplayOn, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOn);
	QCOMPARE(r.shouldPauseGrabbing, false);
	QVERIFY(!tracker.isDisplayOff());
	QVERIFY(tracker.isSessionLocked());

	// Unlocking keeps grabbing running with no spurious SwitchOn
	r = tracker.onSessionChange(SystemSession::Status::Unlocking, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::None);
	QCOMPARE(r.shouldPauseGrabbing, false);
	QVERIFY(!tracker.isSessionLocked());
}

void SessionStateTrackerTest::testWindowsLockOffPausesGrabbingAndHoldsOffOnWake()
{
	SessionStateTracker tracker;
	SessionStateTracker::Policy policy;
	policy.keepLightsOnAfterLock = false;
	policy.keepLightsOnAfterSuspend = false;
	policy.keepLightsOnAfterScreenOff = true;
	policy.pauseGrabbingOnLock = false;

	auto r = tracker.onSessionChange(SystemSession::Status::Locking, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOff);
	QCOMPARE(r.shouldPauseGrabbing, true);

	// Going to sleep then waking while locked must keep LEDs off and grabbing paused
	r = tracker.onSessionChange(SystemSession::Status::Sleeping, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOff);
	QCOMPARE(r.shouldPauseGrabbing, true);

	r = tracker.onSessionChange(SystemSession::Status::Resuming, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::None);
	QCOMPARE(r.shouldPauseGrabbing, true);
	QVERIFY(tracker.isSuspending());
	QVERIFY(tracker.isSessionLocked());

	r = tracker.onSessionChange(SystemSession::Status::DisplayOn, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::None);
	QCOMPARE(r.shouldPauseGrabbing, true);
	QVERIFY(tracker.isSessionLocked());

	// Interactive unlock restores LEDs and resumes grabbing
	r = tracker.onSessionChange(SystemSession::Status::Unlocking, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOn);
	QCOMPARE(r.shouldPauseGrabbing, false);
	QVERIFY(!tracker.isSessionLocked());
	QVERIFY(!tracker.isSuspending());
	QVERIFY(!tracker.isLightsTurnedOffBySessionChange());
}

void SessionStateTrackerTest::testMacOSLockAlwaysPausesGrabbing()
{
	// Case 1: keepLightsOnAfterLock == true -> LEDs stay on, but grabbing pauses on lock
	{
		SessionStateTracker tracker;
		SessionStateTracker::Policy policy;
		policy.keepLightsOnAfterLock = true;
		policy.keepLightsOnAfterSuspend = false;
		policy.keepLightsOnAfterScreenOff = false;
		policy.pauseGrabbingOnLock = true;

		auto r = tracker.onSessionChange(SystemSession::Status::Locking, true, policy);
		QCOMPARE(r.ledAction, SessionStateTracker::LedAction::None);
		QCOMPARE(r.shouldPauseGrabbing, true);

		// Display wakes (e.g. Apple Watch Auto Unlock wake) while still locked -> stay paused
		r = tracker.onSessionChange(SystemSession::Status::DisplayOff, true, policy);
		QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOff);
		QCOMPARE(r.shouldPauseGrabbing, true);

		r = tracker.onSessionChange(SystemSession::Status::DisplayOn, true, policy);
		QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOn);
		QCOMPARE(r.shouldPauseGrabbing, true);

		// Resuming from sleep while still locked -> still paused until Unlocking
		r = tracker.onSessionChange(SystemSession::Status::Sleeping, true, policy);
		QCOMPARE(r.shouldPauseGrabbing, true);
		r = tracker.onSessionChange(SystemSession::Status::Resuming, true, policy);
		QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOn);
		QCOMPARE(r.shouldPauseGrabbing, true);

		r = tracker.onSessionChange(SystemSession::Status::Unlocking, true, policy);
		QCOMPARE(r.ledAction, SessionStateTracker::LedAction::None);
		QCOMPARE(r.shouldPauseGrabbing, false);
	}

	// Case 2: keepLightsOnAfterLock == false -> LEDs turn off and grabbing pauses on lock
	{
		SessionStateTracker tracker;
		SessionStateTracker::Policy policy;
		policy.keepLightsOnAfterLock = false;
		policy.pauseGrabbingOnLock = true;

		auto r = tracker.onSessionChange(SystemSession::Status::Locking, true, policy);
		QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOff);
		QCOMPARE(r.shouldPauseGrabbing, true);

		r = tracker.onSessionChange(SystemSession::Status::Unlocking, true, policy);
		QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOn);
		QCOMPARE(r.shouldPauseGrabbing, false);
	}
}

void SessionStateTrackerTest::testSleepAndUnattendedAutomaticResume()
{
	SessionStateTracker tracker;
	SessionStateTracker::Policy policy;
	policy.keepLightsOnAfterLock = true;
	policy.keepLightsOnAfterSuspend = false;
	policy.keepLightsOnAfterScreenOff = true;
	policy.pauseGrabbingOnLock = false;

	auto r = tracker.onSessionChange(SystemSession::Status::Sleeping, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOff);
	QCOMPARE(r.shouldPauseGrabbing, true);
	QVERIFY(tracker.isSuspending());

	// Unattended wake must NOT turn LEDs on or resume grabbing
	r = tracker.onSessionChange(SystemSession::Status::ResumingAutomatic, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::None);
	QCOMPARE(r.shouldPauseGrabbing, true);
	QVERIFY(tracker.isSuspending());

	// Interactive resume restores LEDs and resumes grabbing
	r = tracker.onSessionChange(SystemSession::Status::Resuming, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOn);
	QCOMPARE(r.shouldPauseGrabbing, false);
	QVERIFY(!tracker.isSuspending());

	// Modern Standby: DisplayOn alone after ResumingAutomatic also restores cleanly
	r = tracker.onSessionChange(SystemSession::Status::Sleeping, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOff);
	r = tracker.onSessionChange(SystemSession::Status::ResumingAutomatic, true, policy);
	QCOMPARE(r.shouldPauseGrabbing, true);
	r = tracker.onSessionChange(SystemSession::Status::DisplayOn, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOn);
	QCOMPARE(r.shouldPauseGrabbing, false);
	QVERIFY(!tracker.isSuspending());
}

void SessionStateTrackerTest::testDisplayOffPauseAndUnlockClearsStuckDisplay()
{
	SessionStateTracker tracker;
	SessionStateTracker::Policy policy;
	policy.keepLightsOnAfterLock = true;
	policy.keepLightsOnAfterSuspend = true;
	policy.keepLightsOnAfterScreenOff = false;
	policy.pauseGrabbingOnLock = false;

	auto r = tracker.onSessionChange(SystemSession::Status::DisplayOff, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOff);
	QCOMPARE(r.shouldPauseGrabbing, true);

	// DisplayDimmed should leave state unchanged
	r = tracker.onSessionChange(SystemSession::Status::DisplayDimmed, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::None);
	QCOMPARE(r.shouldPauseGrabbing, true);

	// Unlocking clears a stale DisplayOff state and restores LEDs turned off by DisplayOff
	r = tracker.onSessionChange(SystemSession::Status::Unlocking, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOn);
	QCOMPARE(r.shouldPauseGrabbing, false);
	QVERIFY(!tracker.isDisplayOff());
	QVERIFY(!tracker.isLightsTurnedOffBySessionChange());
}

void SessionStateTrackerTest::testDisplayOffThenLockThenDisplayOnThenUnlock()
{
	SessionStateTracker tracker;
	SessionStateTracker::Policy policy;
	policy.keepLightsOnAfterLock = false;
	policy.keepLightsOnAfterSuspend = false;
	policy.keepLightsOnAfterScreenOff = false;
	policy.pauseGrabbingOnLock = false;

	auto r = tracker.onSessionChange(SystemSession::Status::DisplayOff, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOff);
	QCOMPARE(r.shouldPauseGrabbing, true);

	r = tracker.onSessionChange(SystemSession::Status::Locking, true, policy);
	QCOMPARE(r.shouldPauseGrabbing, true);

	r = tracker.onSessionChange(SystemSession::Status::DisplayOn, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::None);
	QCOMPARE(r.shouldPauseGrabbing, true);
	QVERIFY(!tracker.isDisplayOff());
	QVERIFY(tracker.isSessionLocked());

	r = tracker.onSessionChange(SystemSession::Status::Unlocking, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOn);
	QCOMPARE(r.shouldPauseGrabbing, false);
	QVERIFY(!tracker.isSessionLocked());
	QVERIFY(!tracker.isLightsTurnedOffBySessionChange());
}

void SessionStateTrackerTest::testSleepThenDisplayOffHoldsLightsUntilDisplayOn()
{
	SessionStateTracker tracker;
	SessionStateTracker::Policy policy;
	policy.keepLightsOnAfterLock = true;
	policy.keepLightsOnAfterSuspend = false;
	policy.keepLightsOnAfterScreenOff = false;

	auto r = tracker.onSessionChange(SystemSession::Status::Sleeping, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOff);
	QCOMPARE(r.shouldPauseGrabbing, true);

	r = tracker.onSessionChange(SystemSession::Status::DisplayOff, true, policy);
	QCOMPARE(r.shouldPauseGrabbing, true);

	// Resuming while monitor is still off must NOT turn LEDs on yet
	r = tracker.onSessionChange(SystemSession::Status::Resuming, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::None);
	QCOMPARE(r.shouldPauseGrabbing, true);
	QVERIFY(tracker.isLightsTurnedOffBySessionChange());

	// Turning display on restores LEDs and resumes grabbing
	r = tracker.onSessionChange(SystemSession::Status::DisplayOn, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOn);
	QCOMPARE(r.shouldPauseGrabbing, false);
	QVERIFY(!tracker.isLightsTurnedOffBySessionChange());
}

void SessionStateTrackerTest::testBacklightOriginallyOffDoesNotPoisonNextCycle()
{
	SessionStateTracker tracker;
	SessionStateTracker::Policy policy;
	policy.keepLightsOnAfterLock = false;

	// First lock/unlock with backlight OFF must not turn LEDs on or poison state
	auto r = tracker.onSessionChange(SystemSession::Status::Locking, false, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOff);
	QCOMPARE(r.shouldPauseGrabbing, true);

	r = tracker.onSessionChange(SystemSession::Status::Unlocking, false, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::None);
	QCOMPARE(r.shouldPauseGrabbing, false);
	QVERIFY(!tracker.isLightsTurnedOffBySessionChange());
	QVERIFY(!tracker.shouldRestoreLightsWhenSessionResumes());

	// User later enables backlight; subsequent lock/unlock must restore LEDs properly
	r = tracker.onSessionChange(SystemSession::Status::Locking, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOff);
	QCOMPARE(r.shouldPauseGrabbing, true);

	r = tracker.onSessionChange(SystemSession::Status::Unlocking, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOn);
	QCOMPARE(r.shouldPauseGrabbing, false);
	QVERIFY(!tracker.isLightsTurnedOffBySessionChange());
}

void SessionStateTrackerTest::testBacklightTurnedOffWhileLockedDoesNotTurnOnAfterUnlock()
{
	SessionStateTracker tracker;
	SessionStateTracker::Policy policy;
	policy.keepLightsOnAfterLock = false;

	auto r = tracker.onSessionChange(SystemSession::Status::Locking, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOff);
	QVERIFY(tracker.shouldRestoreLightsWhenSessionResumes());

	// Backlight was explicitly turned off via API/CLI while locked
	r = tracker.onSessionChange(SystemSession::Status::Unlocking, false, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::None);
	QCOMPARE(r.shouldPauseGrabbing, false);
	QVERIFY(!tracker.isLightsTurnedOffBySessionChange());
	QVERIFY(!tracker.shouldRestoreLightsWhenSessionResumes());
}

void SessionStateTrackerTest::testDuplicateLockPreservesRestoreIntent()
{
	SessionStateTracker tracker;
	SessionStateTracker::Policy policy;
	policy.keepLightsOnAfterLock = false;

	auto r = tracker.onSessionChange(SystemSession::Status::Locking, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOff);
	QVERIFY(tracker.shouldRestoreLightsWhenSessionResumes());

	r = tracker.onSessionChange(SystemSession::Status::Locking, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOff);
	QVERIFY(tracker.shouldRestoreLightsWhenSessionResumes());

	r = tracker.onSessionChange(SystemSession::Status::Unlocking, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOn);
	QCOMPARE(r.shouldPauseGrabbing, false);
}

void SessionStateTrackerTest::testEndingPausesGrabbingWithoutLedChange()
{
	SessionStateTracker tracker;
	SessionStateTracker::Policy policy;
	policy.keepLightsOnAfterLock = true;
	policy.pauseGrabbingOnLock = false;

	const auto r = tracker.onSessionChange(SystemSession::Status::Ending, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::None);
	QCOMPARE(r.shouldPauseGrabbing, true);
	QCOMPARE(tracker.shouldPauseGrabbing(policy), true);
	QVERIFY(tracker.isEnding());
}

void SessionStateTrackerTest::testDefaultPolicyKeepLightsOnAfterScreenOffMatchesSettingsDefaults()
{
	const SessionStateTracker::Policy policy;
	QCOMPARE(policy.keepLightsOnAfterLock, SettingsScope::Main::IsKeepLightsOnAfterLock);
	QCOMPARE(policy.keepLightsOnAfterSuspend, SettingsScope::Main::IsKeepLightsOnAfterSuspend);
	QCOMPARE(policy.keepLightsOnAfterScreenOff, SettingsScope::Main::IsKeepLightsOnAfterScreenOff);
}

void SessionStateTrackerTest::testEndingAndEndingCancelledRecovery()
{
	// 1. Plain Ending -> EndingCancelled resumes grabbing
	{
		SessionStateTracker tracker;
		SessionStateTracker::Policy policy;
		policy.keepLightsOnAfterLock = false;

		auto r = tracker.onSessionChange(SystemSession::Status::Ending, true, policy);
		QCOMPARE(r.ledAction, SessionStateTracker::LedAction::None);
		QCOMPARE(r.shouldPauseGrabbing, true);
		QVERIFY(tracker.isEnding());

		r = tracker.onSessionChange(SystemSession::Status::EndingCancelled, true, policy);
		QCOMPARE(r.ledAction, SessionStateTracker::LedAction::None);
		QCOMPARE(r.shouldPauseGrabbing, false);
		QVERIFY(!tracker.isEnding());
	}

	// 2. Ending while locked -> EndingCancelled clears Ending but keeps lock pause active
	{
		SessionStateTracker tracker;
		SessionStateTracker::Policy policy;
		policy.keepLightsOnAfterLock = false;

		auto r = tracker.onSessionChange(SystemSession::Status::Locking, true, policy);
		QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOff);

		r = tracker.onSessionChange(SystemSession::Status::Ending, true, policy);
		QVERIFY(tracker.isEnding());
		QCOMPARE(r.shouldPauseGrabbing, true);

		r = tracker.onSessionChange(SystemSession::Status::EndingCancelled, true, policy);
		QVERIFY(!tracker.isEnding());
		QCOMPARE(r.ledAction, SessionStateTracker::LedAction::None);
		QCOMPARE(r.shouldPauseGrabbing, true);

		r = tracker.onSessionChange(SystemSession::Status::Unlocking, true, policy);
		QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOn);
		QCOMPARE(r.shouldPauseGrabbing, false);
	}

	// 3. Interactive wake/unlock/display-on clears stale Ending (e.g. macOS cancelled logout)
	for (const auto wakeStatus : { SystemSession::Status::Unlocking, SystemSession::Status::Resuming, SystemSession::Status::DisplayOn }) {
		SessionStateTracker tracker;
		SessionStateTracker::Policy policy;

		tracker.onSessionChange(SystemSession::Status::Ending, true, policy);
		QVERIFY(tracker.isEnding());

		const auto r = tracker.onSessionChange(wakeStatus, true, policy);
		QVERIFY(!tracker.isEnding());
		QCOMPARE(r.shouldPauseGrabbing, false);
	}
}

void SessionStateTrackerTest::testReissuedSwitchOffAndNoteBacklightEnabledRecordRestoreIntent()
{
	// 1. Backlight initially OFF -> Lock -> API enables backlight while held off -> Unlock restores LEDs
	{
		SessionStateTracker tracker;
		SessionStateTracker::Policy policy;
		policy.keepLightsOnAfterLock = false;

		auto r = tracker.onSessionChange(SystemSession::Status::Locking, false, policy);
		QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOff);
		QVERIFY(tracker.isLightsTurnedOffBySessionChange());
		QVERIFY(!tracker.shouldRestoreLightsWhenSessionResumes());

		tracker.noteBacklightEnabledWhileHeldOff();
		QVERIFY(tracker.shouldRestoreLightsWhenSessionResumes());

		r = tracker.onSessionChange(SystemSession::Status::Unlocking, true, policy);
		QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOn);
		QCOMPARE(r.shouldPauseGrabbing, false);
		QVERIFY(!tracker.isLightsTurnedOffBySessionChange());
	}

	// 2. Backlight initially OFF -> Lock -> backlight enabled -> second off-event re-issues SwitchOff
	{
		SessionStateTracker tracker;
		SessionStateTracker::Policy policy;
		policy.keepLightsOnAfterLock = false;
		policy.keepLightsOnAfterScreenOff = false;

		auto r = tracker.onSessionChange(SystemSession::Status::Locking, false, policy);
		QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOff);
		QVERIFY(!tracker.shouldRestoreLightsWhenSessionResumes());

		r = tracker.onSessionChange(SystemSession::Status::DisplayOff, true, policy);
		QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOff);
		QVERIFY(tracker.shouldRestoreLightsWhenSessionResumes());

		r = tracker.onSessionChange(SystemSession::Status::DisplayOn, true, policy);
		QCOMPARE(r.ledAction, SessionStateTracker::LedAction::None);
		QCOMPARE(r.shouldPauseGrabbing, true);

		r = tracker.onSessionChange(SystemSession::Status::Unlocking, true, policy);
		QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOn);
		QCOMPARE(r.shouldPauseGrabbing, false);
	}
}

void SessionStateTrackerTest::testClearSessionPauseInteractiveRecovery()
{
	SessionStateTracker tracker;
	SessionStateTracker::Policy policy;
	policy.keepLightsOnAfterLock = false;
	policy.keepLightsOnAfterSuspend = false;
	policy.keepLightsOnAfterScreenOff = false;

	tracker.onSessionChange(SystemSession::Status::Locking, true, policy);
	tracker.onSessionChange(SystemSession::Status::DisplayOff, true, policy);
	tracker.onSessionChange(SystemSession::Status::Sleeping, true, policy);
	tracker.onSessionChange(SystemSession::Status::Ending, true, policy);
	QVERIFY(tracker.shouldPauseGrabbing(policy));
	QVERIFY(tracker.shouldHoldLightsOff(policy));

	tracker.clearSessionPause();
	QVERIFY(!tracker.isEnding());
	QVERIFY(!tracker.isSessionLocked());
	QVERIFY(!tracker.isDisplayOff());
	QVERIFY(!tracker.isSuspending());
	QVERIFY(!tracker.isLightsTurnedOffBySessionChange());
	QVERIFY(!tracker.shouldRestoreLightsWhenSessionResumes());
	QVERIFY(!tracker.shouldPauseGrabbing(policy));
	QVERIFY(!tracker.shouldHoldLightsOff(policy));

	// Subsequent lock/unlock cycle works normally
	auto r = tracker.onSessionChange(SystemSession::Status::Locking, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOff);
	r = tracker.onSessionChange(SystemSession::Status::Unlocking, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOn);
}

void SessionStateTrackerTest::testMacOSSleepToLockWakeKeepsGrabbingPaused()
{
	// Sleep without prior Locking -> wake onto lock screen emits Locking before Resuming/DisplayOn
	for (const bool keepLightsOnAfterLock : { true, false }) {
		SessionStateTracker tracker;
		SessionStateTracker::Policy policy;
		policy.keepLightsOnAfterLock = keepLightsOnAfterLock;
		policy.keepLightsOnAfterSuspend = false;
		policy.keepLightsOnAfterScreenOff = true;
		policy.pauseGrabbingOnLock = true;

		auto r = tracker.onSessionChange(SystemSession::Status::Sleeping, true, policy);
		QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOff);
		QCOMPARE(r.shouldPauseGrabbing, true);

		// MacOSEventFilter detects locked session on wake and emits Locking before Resuming/DisplayOn
		r = tracker.onSessionChange(SystemSession::Status::Locking, true, policy);
		QCOMPARE(r.shouldPauseGrabbing, true);

		r = tracker.onSessionChange(SystemSession::Status::Resuming, true, policy);
		QCOMPARE(r.shouldPauseGrabbing, true);
		QCOMPARE(r.ledAction, keepLightsOnAfterLock
			? SessionStateTracker::LedAction::SwitchOn
			: SessionStateTracker::LedAction::None);

		r = tracker.onSessionChange(SystemSession::Status::DisplayOn, true, policy);
		QCOMPARE(r.shouldPauseGrabbing, true);

		r = tracker.onSessionChange(SystemSession::Status::Unlocking, true, policy);
		QCOMPARE(r.shouldPauseGrabbing, false);
		QCOMPARE(r.ledAction, keepLightsOnAfterLock
			? SessionStateTracker::LedAction::None
			: SessionStateTracker::LedAction::SwitchOn);
	}
}

void SessionStateTrackerTest::testNoteBacklightEnabledWhileSuspendedDoesNotRestoreBeforeWake()
{
	SessionStateTracker tracker;
	SessionStateTracker::Policy policy;
	policy.keepLightsOnAfterLock = true;
	policy.keepLightsOnAfterSuspend = true;
	policy.keepLightsOnAfterScreenOff = true;
	policy.pauseGrabbingOnLock = false;

	auto r = tracker.onSessionChange(SystemSession::Status::Sleeping, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::None);
	QVERIFY(tracker.isSuspending());

	// Simulate Ending -> EndingCancelled (or startBacklight/settingsChanged) while suspended
	tracker.noteBacklightEnabledWhileHeldOff();
	QVERIFY(tracker.isLightsTurnedOffBySessionChange());
	QVERIFY(tracker.shouldRestoreLightsWhenSessionResumes());

	// Non-wake intervening events while m_isSuspending is still true must NOT emit SwitchOn mid-sleep
	for (const auto status : {
		SystemSession::Status::ResumingAutomatic,
		SystemSession::Status::DisplayDimmed,
		SystemSession::Status::Locking,
		SystemSession::Status::DisplayOff })
	{
		r = tracker.onSessionChange(status, true, policy);
		QCOMPARE(r.ledAction, SessionStateTracker::LedAction::None);
		QVERIFY(tracker.isSuspending());
		QVERIFY(tracker.isLightsTurnedOffBySessionChange());
	}

	// Interactive resume clears m_isSuspending and restores LEDs
	r = tracker.onSessionChange(SystemSession::Status::Resuming, true, policy);
	QCOMPARE(r.ledAction, SessionStateTracker::LedAction::SwitchOn);
	QVERIFY(!tracker.isSuspending());
	QVERIFY(!tracker.isLightsTurnedOffBySessionChange());
}
