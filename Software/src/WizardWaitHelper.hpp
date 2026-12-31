/*
 * WizardWaitHelper.hpp
 *
 *	Project: Lightpack
 *
 *	Lightpack is very simple implementation of the backlight for a laptop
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

#include <cstdint>
#include <limits>

#include <QString>
#include <QStringList>

namespace WizardWaitHelper {

inline constexpr std::int64_t kDefaultQuitTimeoutMs = 10000;
inline constexpr std::int64_t kAckedQuitTimeoutMs = 15000;
inline constexpr std::int64_t kWizardSendMessageTimeoutMs = 2000;
inline constexpr std::int64_t kDefaultPollIntervalMs = 200;

/*!
 * Clamps \a ms into the unsigned long range expected by QThread::msleep()
 * (safe on LLP64 Windows where unsigned long is 32 bits).
 */
inline unsigned long clampSleepMs(std::int64_t ms)
{
	if (ms <= 0)
		return 0UL;
	constexpr unsigned long kMaxUnsignedLong = (std::numeric_limits<unsigned long>::max)();
	if (static_cast<std::uint64_t>(ms) > static_cast<std::uint64_t>(kMaxUnsignedLong))
		return kMaxUnsignedLong;
	return static_cast<unsigned long>(ms);
}

/*!
 * Builds command-line arguments for launching a new --wizard process while
 * preserving any explicit --config-dir override so single-instance IPC matches.
 */
inline QStringList buildWizardLaunchArguments(const QString &customConfigDir = QString())
{
	QStringList args;
	args << QStringLiteral("--wizard");
	if (!customConfigDir.isEmpty()) {
		args << QStringLiteral("--config-dir") << customConfigDir;
	}
	return args;
}

/*!
 * Polls \a isRunning until it returns false or \a elapsedMs reaches \a timeoutMs.
 * Calls \a sleepMs with the clamped remaining time (at most \a pollIntervalMs,
 * and guarding \a pollIntervalMs <= 0 to 1 ms) between consecutive polls.
 *
 * Returns true if \a isRunning became false (including on the initial check or
 * during the final sleep interval), or false if the timeout expired.
 */
template <typename IsRunningFn, typename ElapsedMsFn, typename SleepMsFn>
bool waitForInstanceQuit(
	IsRunningFn&& isRunning,
	ElapsedMsFn&& elapsedMs,
	SleepMsFn&& sleepMs,
	std::int64_t timeoutMs = kDefaultQuitTimeoutMs,
	std::int64_t pollIntervalMs = kDefaultPollIntervalMs)
{
	const std::int64_t effectivePollMs = (pollIntervalMs > 0) ? pollIntervalMs : 1;
	while (isRunning()) {
		const std::int64_t rawElapsed = static_cast<std::int64_t>(elapsedMs());
		const std::int64_t elapsed = (rawElapsed > 0) ? rawElapsed : 0;
		if (elapsed >= timeoutMs)
			return false;
		const std::int64_t remaining = timeoutMs - elapsed;
		const std::int64_t sleepDuration = (remaining < effectivePollMs) ? remaining : effectivePollMs;
		sleepMs(sleepDuration);
	}
	return true;
}

} // namespace WizardWaitHelper
