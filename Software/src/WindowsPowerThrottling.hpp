/*
 * WindowsPowerThrottling.hpp
 *
 *	Project: Lightpack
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
#include <functional>

#include <QtDebug>
#include <QtGlobal>

#ifdef Q_OS_WIN
#if !defined NOMINMAX
#define NOMINMAX
#endif
#if !defined WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace WindowsPowerThrottling
{

inline constexpr std::uint32_t kPowerThrottlingInfoClassId = 4;
inline constexpr std::uint32_t kPowerThrottlingVersion = 1;
inline constexpr std::uint32_t kExecutionSpeedFlag = 0x1;
inline constexpr std::uint32_t kIgnoreTimerResolutionFlag = 0x4;
inline constexpr std::uint32_t kErrorSuccess = 0;
inline constexpr std::uint32_t kErrorInvalidParameter = 87;

struct PowerThrottlingState
{
	std::uint32_t version = 0;
	std::uint32_t controlMask = 0;
	std::uint32_t stateMask = 0;
};

struct PowerThrottlingResult
{
	enum class Status
	{
		DisabledAll,
		DisabledExecutionSpeedOnly,
		Unavailable,
		Unsupported,
		Failed
	};

	Status status = Status::Unavailable;
	std::uint32_t error = kErrorSuccess;
	std::uint32_t fallbackError = kErrorSuccess;
};

// Platform-independent callback mirroring Win32 SetProcessInformation for the current process.
// Returns true on success; on failure returns false and writes the Win32 error code to outError.
using SetProcessInformationFn = std::function<bool(
	std::uint32_t infoClass,
	const PowerThrottlingState& state,
	std::uint32_t stateSize,
	std::uint32_t& outError)>;

/*!
 * Executes the Windows power-throttling opt-out policy using the supplied
 * SetProcessInformationFn callback. Falls back to execution-speed throttling alone
 * if the combined call fails, and treats ERROR_INVALID_PARAMETER on both calls as
 * an unsupported Windows version.
 */
inline PowerThrottlingResult disablePowerThrottling(
	const SetProcessInformationFn& setProcessInformation,
	std::uint32_t unavailableError = kErrorSuccess)
{
	PowerThrottlingResult result;

	if (!setProcessInformation) {
		result.status = PowerThrottlingResult::Status::Unavailable;
		result.error = unavailableError;
		return result;
	}

	PowerThrottlingState powerThrottling{};
	powerThrottling.version = kPowerThrottlingVersion;
	powerThrottling.controlMask = kExecutionSpeedFlag | kIgnoreTimerResolutionFlag;
	powerThrottling.stateMask = 0;

	std::uint32_t callError = kErrorSuccess;
	if (setProcessInformation(kPowerThrottlingInfoClassId, powerThrottling,
			static_cast<std::uint32_t>(sizeof(powerThrottling)), callError)) {
		result.status = PowerThrottlingResult::Status::DisabledAll;
		return result;
	}

	result.error = callError;

	// Windows 10 (RS3+) rejects IGNORE_TIMER_RESOLUTION with ERROR_INVALID_PARAMETER;
	// fall back to disabling EcoQoS execution-speed throttling.
	powerThrottling.controlMask = kExecutionSpeedFlag;
	powerThrottling.stateMask = 0;

	callError = kErrorSuccess;
	if (setProcessInformation(kPowerThrottlingInfoClassId, powerThrottling,
			static_cast<std::uint32_t>(sizeof(powerThrottling)), callError)) {
		result.status = PowerThrottlingResult::Status::DisabledExecutionSpeedOnly;
		return result;
	}

	result.fallbackError = callError;

	// Windows 8 / 8.1 / pre-RS3 Windows 10 expose SetProcessInformation in kernel32.dll
	// but reject ProcessPowerThrottling with ERROR_INVALID_PARAMETER on both calls.
	if (result.error == kErrorInvalidParameter && result.fallbackError == kErrorInvalidParameter) {
		result.status = PowerThrottlingResult::Status::Unsupported;
		return result;
	}

	result.status = PowerThrottlingResult::Status::Failed;
	return result;
}

/*!
 * Logs the outcome of disablePowerThrottling / disableWindowsPowerThrottling.
 */
inline void logPowerThrottlingResult(const PowerThrottlingResult& result)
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
	case PowerThrottlingResult::Status::Unsupported:
		qDebug() << "ProcessPowerThrottling unsupported on this Windows version, initial error:"
			<< result.error << "fallback error:" << result.fallbackError
			<< "- skipping Windows power throttling opt-out";
		break;
	case PowerThrottlingResult::Status::Failed:
		qWarning() << "Failed to disable Windows power throttling, initial error:" << result.error
			<< "fallback error:" << result.fallbackError;
		break;
	}
}

#ifdef Q_OS_WIN

// Guard SDK power-throttling definitions: ProcessPowerThrottling is an enum value
// (not a preprocessor macro), while PROCESS_POWER_THROTTLING_CURRENT_VERSION is
// defined alongside PROCESS_POWER_THROTTLING_STATE and ProcessPowerThrottling in
// Windows 10 RS3+ SDKs (<processthreadsapi.h>).
#ifdef PROCESS_POWER_THROTTLING_CURRENT_VERSION
using NativeProcessInfoClass = PROCESS_INFORMATION_CLASS;
using NativePowerThrottlingState = PROCESS_POWER_THROTTLING_STATE;
inline constexpr NativeProcessInfoClass kPowerThrottlingInfoClass = ProcessPowerThrottling;
static_assert(ProcessPowerThrottling == 4, "ProcessPowerThrottling enum value must equal 4");
static_assert(static_cast<std::uint32_t>(ProcessPowerThrottling) == kPowerThrottlingInfoClassId,
	"ProcessPowerThrottling enum value mismatch");
static_assert(static_cast<std::uint32_t>(PROCESS_POWER_THROTTLING_CURRENT_VERSION) == kPowerThrottlingVersion,
	"PROCESS_POWER_THROTTLING_CURRENT_VERSION mismatch");
#else
using NativeProcessInfoClass = int;
struct NativePowerThrottlingState
{
	ULONG Version;
	ULONG ControlMask;
	ULONG StateMask;
};
inline constexpr NativeProcessInfoClass kPowerThrottlingInfoClass = 4;
#endif
using NativeSetProcessInformationFn = BOOL (WINAPI *)(HANDLE, NativeProcessInfoClass, LPVOID, DWORD);

#ifdef PROCESS_POWER_THROTTLING_EXECUTION_SPEED
static_assert(static_cast<std::uint32_t>(PROCESS_POWER_THROTTLING_EXECUTION_SPEED) == kExecutionSpeedFlag,
	"PROCESS_POWER_THROTTLING_EXECUTION_SPEED mismatch");
#endif
#ifdef PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION
static_assert(static_cast<std::uint32_t>(PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION) == kIgnoreTimerResolutionFlag,
	"PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION mismatch");
#endif

static_assert(static_cast<std::uint32_t>(ERROR_SUCCESS) == kErrorSuccess,
	"ERROR_SUCCESS mismatch");
static_assert(static_cast<std::uint32_t>(ERROR_INVALID_PARAMETER) == kErrorInvalidParameter,
	"ERROR_INVALID_PARAMETER mismatch");
static_assert(sizeof(NativePowerThrottlingState) == sizeof(PowerThrottlingState),
	"NativePowerThrottlingState size mismatch");

/*!
 * Resolves kernel32!SetProcessInformation at runtime and disables Windows
 * background EcoQoS and timer-resolution throttling for the current process.
 */
inline PowerThrottlingResult disableWindowsPowerThrottling()
{
	const HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
	if (hKernel32 == nullptr) {
		PowerThrottlingResult result;
		result.status = PowerThrottlingResult::Status::Failed;
		result.error = static_cast<std::uint32_t>(GetLastError());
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
	const NativeSetProcessInformationFn setProcessInformation =
		reinterpret_cast<NativeSetProcessInformationFn>(GetProcAddress(hKernel32, "SetProcessInformation"));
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
		return disablePowerThrottling(nullptr, static_cast<std::uint32_t>(GetLastError()));
	}

	return disablePowerThrottling(
		[setProcessInformation](std::uint32_t infoClass,
			const PowerThrottlingState& state,
			std::uint32_t stateSize,
			std::uint32_t& outError) -> bool
		{
			NativePowerThrottlingState nativeState{};
			nativeState.Version = state.version;
			nativeState.ControlMask = state.controlMask;
			nativeState.StateMask = state.stateMask;
			const NativeProcessInfoClass nativeInfoClass =
				(infoClass == kPowerThrottlingInfoClassId)
				? kPowerThrottlingInfoClass
				: static_cast<NativeProcessInfoClass>(infoClass);
			const BOOL succeeded = setProcessInformation(
				GetCurrentProcess(),
				nativeInfoClass,
				&nativeState,
				static_cast<DWORD>(stateSize));
			if (succeeded == FALSE) {
				outError = static_cast<std::uint32_t>(GetLastError());
				return false;
			}
			outError = kErrorSuccess;
			return true;
		});
}

#endif // Q_OS_WIN

} // namespace WindowsPowerThrottling
