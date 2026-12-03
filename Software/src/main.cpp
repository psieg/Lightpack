/*
 * main.cpp
 *
 *	Created on: 21.07.2010
 *		Author: Mike Shatohin (brunql)
 *		Project: Lightpack
 *
 *	Lightpack is very simple implementation of the backlight for a laptop
 *
 *	Copyright (c) 2010, 2011 Mike Shatohin, mikeshatohin [at] gmail.com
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

#include <QtGui>
#include <QMetaType>
#include <iostream>

#include "LightpackApplication.hpp"
#include "Settings.hpp"
#include "debug.h"
#include "LogWriter.hpp"
#include "SettingsWizard.hpp"

#ifdef Q_OS_WIN
#if !defined NOMINMAX
#define NOMINMAX
#endif

#if !defined WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#ifdef Q_OS_MACOS
#import <Foundation/NSProcessInfo.h>
#import <CoreServices/CoreServices.h>
#endif

using namespace std;

unsigned g_debugLevel = SettingsScope::Main::DebugLevelDefault;

QString getApplicationDirectoryPath(const char * firstCmdArgument)
{
	QFileInfo fileInfo(firstCmdArgument);
	QString appDirPath = fileInfo.absoluteDir().absolutePath();

	QString lightpackMainConfPath = appDirPath + QStringLiteral("/main.conf");

	cout << lightpackMainConfPath.toStdString() << endl;

	if (QFile::exists(lightpackMainConfPath))
	{
		/// Portable version
		/// Store logs and settings in application directory

		cout << "Portable version" << endl;
	}
	else
	{
		/// Unportable version
		/// Store logs and settings in home directory of the current user

		cout << "Unportable version" << endl;

		QString home = QDir::homePath();
		QString normalizedHome = home.endsWith(QStringLiteral("/")) ? home.left(home.size() - 1) : home;

#		ifdef Q_OS_WIN
		appDirPath = normalizedHome	+ QStringLiteral("/Prismatik");
#		else
		appDirPath = normalizedHome + QStringLiteral("/.Prismatik");
#		endif

		QDir dir(appDirPath);
		if (dir.exists() == false)
		{
			cout << "mkdir " << appDirPath.toStdString() << endl;
			if (dir.mkdir(appDirPath) == false)
			{
				cerr << "Failed mkdir '" << appDirPath.toStdString() << "' for application generated stuff. Exit." << endl;
				exit(LightpackApplication::AppDirectoryCreationFail_ErrorCode);
			}
		}
	}

	cout << "Application directory: " << appDirPath.toStdString() << endl;

	return appDirPath;
}

#ifdef Q_OS_WIN
namespace {

// Guard SDK power-throttling definitions: ProcessPowerThrottling is an enum value
// (not a preprocessor macro), while PROCESS_POWER_THROTTLING_CURRENT_VERSION is
// defined alongside PROCESS_POWER_THROTTLING_STATE and ProcessPowerThrottling in
// Windows 10 RS3+ SDKs (<processthreadsapi.h>).
#ifdef PROCESS_POWER_THROTTLING_CURRENT_VERSION
constexpr int kProcessPowerThrottling = 4;
using SetProcessInformationFn = BOOL (WINAPI *)(HANDLE, PROCESS_INFORMATION_CLASS, LPVOID, DWORD);
constexpr PROCESS_INFORMATION_CLASS kPowerThrottlingInfoClass =
	static_cast<PROCESS_INFORMATION_CLASS>(kProcessPowerThrottling);
#else
#define PROCESS_POWER_THROTTLING_CURRENT_VERSION 1
typedef struct _PROCESS_POWER_THROTTLING_STATE {
	ULONG Version;
	ULONG ControlMask;
	ULONG StateMask;
} PROCESS_POWER_THROTTLING_STATE;
using SetProcessInformationFn = BOOL (WINAPI *)(HANDLE, int, LPVOID, DWORD);
constexpr int kPowerThrottlingInfoClass = 4;
#endif

#ifndef PROCESS_POWER_THROTTLING_EXECUTION_SPEED
#define PROCESS_POWER_THROTTLING_EXECUTION_SPEED 0x1
#endif
#ifndef PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION
#define PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION 0x4
#endif

struct PowerThrottlingResult
{
	enum class Status
	{
		DisabledAll,
		DisabledExecutionSpeedOnly,
		Unavailable,
		Failed
	};

	Status status = Status::Unavailable;
	DWORD error = ERROR_SUCCESS;
	DWORD fallbackError = ERROR_SUCCESS;
};

PowerThrottlingResult disableWindowsPowerThrottling()
{
	PowerThrottlingResult result;

	const HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
	if (hKernel32 == nullptr) {
		result.status = PowerThrottlingResult::Status::Failed;
		result.error = GetLastError();
		return result;
	}

#if defined(__clang__)
#ifdef __has_warning
#if __has_warning("-Wcast-function-type")
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wcast-function-type"
#endif
#endif
#elif defined(__GNUC__) && (__GNUC__ >= 8)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wcast-function-type"
#endif
	const SetProcessInformationFn setProcessInformation =
		reinterpret_cast<SetProcessInformationFn>(GetProcAddress(hKernel32, "SetProcessInformation"));
#if defined(__clang__)
#ifdef __has_warning
#if __has_warning("-Wcast-function-type")
#pragma clang diagnostic pop
#endif
#endif
#elif defined(__GNUC__) && (__GNUC__ >= 8)
#pragma GCC diagnostic pop
#endif
	if (setProcessInformation == nullptr) {
		result.status = PowerThrottlingResult::Status::Unavailable;
		result.error = GetLastError();
		return result;
	}

	PROCESS_POWER_THROTTLING_STATE powerThrottling{};
	powerThrottling.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
	powerThrottling.ControlMask =
		PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
	powerThrottling.StateMask = 0;

	if (setProcessInformation(GetCurrentProcess(), kPowerThrottlingInfoClass, &powerThrottling,
			static_cast<DWORD>(sizeof(powerThrottling))) != FALSE) {
		result.status = PowerThrottlingResult::Status::DisabledAll;
		return result;
	}

	result.error = GetLastError();

	// Windows 10 rejects PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION with
	// ERROR_INVALID_PARAMETER; fall back to disabling EcoQoS execution-speed throttling.
	powerThrottling.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
	powerThrottling.StateMask = 0;
	if (setProcessInformation(GetCurrentProcess(), kPowerThrottlingInfoClass, &powerThrottling,
			static_cast<DWORD>(sizeof(powerThrottling))) != FALSE) {
		result.status = PowerThrottlingResult::Status::DisabledExecutionSpeedOnly;
		return result;
	}

	result.status = PowerThrottlingResult::Status::Failed;
	result.fallbackError = GetLastError();
	return result;
}

void logWindowsPowerThrottlingResult(const PowerThrottlingResult& result)
{
	switch (result.status) {
	case PowerThrottlingResult::Status::DisabledAll:
		qDebug() << "Disabled Windows power and timer-resolution throttling";
		break;
	case PowerThrottlingResult::Status::DisabledExecutionSpeedOnly:
		qDebug() << "Disabled Windows execution-speed power throttling; timer-resolution flag unsupported, error:"
			<< result.error;
		break;
	case PowerThrottlingResult::Status::Unavailable:
		qDebug() << "SetProcessInformation unavailable, error:" << result.error
			<< "- skipping Windows power throttling opt-out";
		break;
	case PowerThrottlingResult::Status::Failed:
		qWarning() << "Failed to disable Windows power throttling, initial error:" << result.error
			<< "fallback error:" << result.fallbackError;
		break;
	}
}

} // namespace
#endif

int main(int argc, char **argv)
{

#if defined Q_OS_MACOS && __MAC_OS_X_VERSION_MAX_ALLOWED >= __MAC_10_9
    bool canUseLatencyCriticalOption = false;
    if ([[NSProcessInfo processInfo] respondsToSelector:@selector(isOperatingSystemAtLeastVersion:)]) // available since 10.10, so canUseLatencyCriticalOption will always be true
        canUseLatencyCriticalOption = [[NSProcessInfo processInfo] isOperatingSystemAtLeastVersion:NSOperatingSystemVersion{10,9,0}];
    else {// fallback to old method, deprecation can be suppressed
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        SInt32 version = 0;
        Gestalt(gestaltSystemVersion, &version);
        canUseLatencyCriticalOption = (version >= 0x1090);
#pragma clang diagnostic pop
    }
    id activity;
    bool endActivityRequired = false;
    if (canUseLatencyCriticalOption) {
		activity = [[NSProcessInfo processInfo] beginActivityWithOptions: NSActivityLatencyCritical reason:@"Prismatik is latency-critical app"];
		endActivityRequired = true;
		DEBUG_LOW_LEVEL << "Latency critical activity is started";
	}
#elif defined Q_OS_WIN
#ifndef LOAD_LIBRARY_SEARCH_APPLICATION_DIR
#define LOAD_LIBRARY_SEARCH_APPLICATION_DIR 0x00000200
#endif
#ifndef LOAD_LIBRARY_SEARCH_SYSTEM32
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x00000800
#endif
	// Remove current working directory and PATH from default DLL search order to prevent DLL sideloading.
	SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_APPLICATION_DIR);
	SetSearchPathMode(BASE_SEARCH_PATH_ENABLE_SAFE_SEARCHMODE | BASE_SEARCH_PATH_PERMANENT);

	// Opt out of Windows background EcoQoS and timer-resolution throttling when minimized to tray.
	const PowerThrottlingResult powerThrottlingResult = disableWindowsPowerThrottling();

	// Mutex used by InnoSetup to detect that app is runnning.
	// http://www.jrsoftware.org/ishelp/index.php?topic=setup_appmutex
	HANDLE appMutex = CreateMutexW(NULL, FALSE, L"LightpackAppMutex");
#endif

	LogWriter logWriter;

	LogWriter::ScopedMessageHandler messageHandlerGuard(&logWriter);
	Q_UNUSED(messageHandlerGuard);

	LightpackApplication lightpackApp(argc, argv);

	// init the logger after initializeAll to know the configured debugLevel

	const int logInitResult = g_debugLevel > 0 ? logWriter.initEnabled(lightpackApp.configDir() + "/Logs") : logWriter.initDisabled(lightpackApp.configDir() + "/Logs");
	if (logInitResult != LightpackApplication::OK_ErrorCode)
		exit(logInitResult);

#ifdef Q_OS_WIN
	logWindowsPowerThrottlingResult(powerThrottlingResult);
#endif

	Q_INIT_RESOURCE(LightpackResources);

	DEBUG_LOW_LEVEL << Q_FUNC_INFO << "thread id: " << lightpackApp.thread()->currentThreadId();

	qDebug() << "Start main event loop: lightpackApp.exec();";

	int returnCode = lightpackApp.exec();

#if defined Q_OS_MACOS && __MAC_OS_X_VERSION_MAX_ALLOWED >= __MAC_10_9
	if (endActivityRequired)
		[[NSProcessInfo processInfo] endActivity: activity];
#elif defined Q_OS_WIN
	CloseHandle(appMutex);
#endif

	return returnCode;
}
