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

#include <QString>
#include <QStringList>

namespace WizardWaitHelper {

inline constexpr std::int64_t kDefaultQuitTimeoutMs = 10000;
inline constexpr std::int64_t kAckedQuitTimeoutMs = 15000;
inline constexpr std::int64_t kWizardSendMessageTimeoutMs = 2000;
inline constexpr std::int64_t kDefaultPollIntervalMs = 200;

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
 * Calls \a sleepMs with \a pollIntervalMs between consecutive polls.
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
	while (isRunning()) {
		if (static_cast<std::int64_t>(elapsedMs()) >= timeoutMs)
			return false;
		sleepMs(pollIntervalMs);
	}
	return true;
}

} // namespace WizardWaitHelper
