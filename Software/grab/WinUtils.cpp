/*
 * WinUtils.cpp
 *
 *	Created on: 25.07.11
 *		Project: Lightpack
 *
 *	Copyright (c) 2011 Timur Sattarov, Mike Shatohin
 *
 *	Lightpack a USB content-driving ambient lighting system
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

#include "WinUtils.hpp"

#include <chrono>
#include <cstdint>

#ifdef NIGHTLIGHT_SUPPORT
#include "WinNightLightParser.hpp"
#include "PrismatikMath.hpp"
#include <atomic>
#include <exception>
#include <memory>
#include <mutex>
#include <thread>
#endif // NIGHTLIGHT_SUPPORT

#include <psapi.h>
#include <tlhelp32.h>
#include <shlwapi.h>
#include <sddl.h>
#include <algorithm>
#include <vector>

#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")

#include "../src/debug.h"

#define SIZEOF_ARRAY(a) (sizeof(a)/sizeof(a[0]))

namespace WinUtils
{

const WCHAR lightpackHooksDllName[] = L"prismatik-hooks.dll";
const WCHAR lightpackUnhookDllName[] = L"prismatik-unhook.dll";
#ifdef _WIN64
const WCHAR lightpackHooksDllName32[] = L"prismatik-hooks32.dll";
const WCHAR lightpackOffsetFinderName[] = L"offsetfinder.exe";
#endif
static LPCWSTR pwstrExcludeProcesses[] = {
	// Windows
	L"dwm.exe", L"ShellExperienceHost.exe", L"ApplicationFrameHost.exe", L"LockAppHost.exe", L"explorer.exe", L"SearchUI.exe",
	L"svchost.exe", L"lsass.exe", L"fontdrvhost.exe", L"winlogon.exe", L"dllhost.exe",
	// Graphics Drivers
	L"igfxEM.exe", L"igfxTray.exe", L"nvxdsync.exe", L"nvvsvc.exe",
	// Browsers
	L"chrome.exe", L"firefox.exe", L"iexplore.exe", L"MicrosoftEdgeCP.exe",
	// Apps
	L"skype.exe", L"SkypeHost.exe", L"qtcreator.exe", L"devenv.exe", L"thunderbird.exe", L"Steam.exe"
};
static LPCWSTR pwstrDxModules[] = { L"d3d9.dll", L"dxgi.dll" };
static LPCWSTR pwstrDxgiModules[] = { L"dxgi.dll" };
static LPCWSTR pwstrHookModules[] = { L"prismatik-hooks.dll", L"prismatik-hooks32.dll" };


struct handle_data {
	unsigned long process_id;
	HWND best_handle;
};

BOOL CALLBACK enum_windows_callback(HWND handle, LPARAM lParam)
{
	handle_data& data = *(handle_data*)lParam;
	unsigned long process_id = 0;
	GetWindowThreadProcessId(handle, &process_id);
	if (data.process_id != process_id) {
		return TRUE;
	}
	data.best_handle = handle;
	return FALSE;
}

HWND find_main_window(unsigned long process_id)
{
	handle_data data;
	data.process_id = process_id;
	data.best_handle = 0;
	EnumWindows(enum_windows_callback, (LPARAM)&data);
	return data.best_handle;
}

BOOL SetPrivilege(HANDLE hToken, LPCTSTR szPrivName, BOOL fEnable) {

	TOKEN_PRIVILEGES tp;
	tp.PrivilegeCount = 1;
	LookupPrivilegeValue(NULL, szPrivName, &tp.Privileges[0].Luid);
	tp.Privileges[0].Attributes = fEnable ? SE_PRIVILEGE_ENABLED : 0;
	AdjustTokenPrivileges(hToken, FALSE, &tp, sizeof (tp), NULL, NULL);
	return ((GetLastError() == ERROR_SUCCESS));

}

BOOL AcquirePrivileges() {

	HANDLE hCurrentProc = GetCurrentProcess();
	HANDLE hCurrentProcToken = NULL;
	BOOL ok = FALSE;

	if (OpenProcessToken(hCurrentProc, TOKEN_QUERY | TOKEN_ADJUST_PRIVILEGES, &hCurrentProcToken)) {
		if (SetPrivilege(hCurrentProcToken, SE_DEBUG_NAME, TRUE)) {
			ok = TRUE;
		}
		CloseHandle(hCurrentProcToken);
	}
	return ok;
}

BOOL IsUserAdmin() {
	// http://msdn.microsoft.com/en-us/library/windows/desktop/aa376389%28v=vs.85%29.aspx

	BOOL b;
	SID_IDENTIFIER_AUTHORITY NtAuthority = SECURITY_NT_AUTHORITY;
	PSID AdministratorsGroup;
	b = AllocateAndInitializeSid(
		&NtAuthority,
		2,
		SECURITY_BUILTIN_DOMAIN_RID,
		DOMAIN_ALIAS_RID_ADMINS,
		0, 0, 0, 0, 0, 0,
		&AdministratorsGroup);
	if (b)
	{
		if (!CheckTokenMembership(NULL, AdministratorsGroup, &b))
		{
			b = FALSE;
		}
		FreeSid(AdministratorsGroup);
	}

	return(b);
}

QList<DWORD> * getProcessesIDs(QList<DWORD> * processes, LPCWSTR withModule[], UINT withModuleCount, LPCWSTR withoutModule[], UINT withoutModuleCount, LPCWSTR wstrSystemRootPath, BOOL requireWindow) {

	std::vector<DWORD> aProcesses(1024);
	std::vector<HMODULE> hMods(1024);
	DWORD cbNeeded = 0;
	DWORD cProcesses = 0;
	char debug_buf_process[255];
	WCHAR executableName[MAX_PATH];
	unsigned int i;

	DEBUG_MID_LEVEL << Q_FUNC_INFO << "scanning";

	processes->clear();

	size_t sysRootLen = wstrSystemRootPath ? wcslen(wstrSystemRootPath) : 0;
	while (sysRootLen > 0 && (wstrSystemRootPath[sysRootLen - 1] == L'\\' || wstrSystemRootPath[sysRootLen - 1] == L'/'))
		--sysRootLen;

	for (;;) {
		const DWORD bufBytes = static_cast<DWORD>(aProcesses.size() * sizeof(DWORD));
		if (!EnumProcesses(aProcesses.data(), bufBytes, &cbNeeded))
			return NULL;
		if (cbNeeded < bufBytes || aProcesses.size() >= 65536)
			break;
		aProcesses.resize(aProcesses.size() * 2);
	}

	cProcesses = std::min<DWORD>(cbNeeded / sizeof(DWORD), static_cast<DWORD>(aProcesses.size()));

	for (i = 0; i < cProcesses; i++)
	{
		if (aProcesses[i] != 0 && aProcesses[i] != GetCurrentProcessId()) {
			HANDLE hProcess = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, aProcesses[i]);
			if (NULL == hProcess)
				continue;

			if (!GetModuleFileNameExW(hProcess, 0, executableName, SIZEOF_ARRAY(executableName))) {
				goto nextProcess;
			}

			if (sysRootLen > 0 &&
				_wcsnicmp(executableName, wstrSystemRootPath, sysRootLen) == 0 &&
				(executableName[sysRootLen] == L'\\' || executableName[sysRootLen] == L'/' || executableName[sysRootLen] == L'\0'))
			{
				goto nextProcess;
			}

			PathStripPathW(executableName);

			::WideCharToMultiByte(CP_ACP, 0, executableName, -1, debug_buf_process, 255, NULL, NULL);
			DEBUG_HIGH_LEVEL << Q_FUNC_INFO << "evaluating process" << debug_buf_process;

			for (unsigned k = 0; k < SIZEOF_ARRAY(pwstrExcludeProcesses); k++) {
				if (wcsicmp(executableName, pwstrExcludeProcesses[k]) == 0) {
					DEBUG_HIGH_LEVEL << Q_FUNC_INFO << "skipping" << debug_buf_process;
					goto nextProcess;
				}
			}

			// Dynamically query all modules in this process without reading out-of-bounds if >1024 modules are loaded.
			{
				BOOL enumOk = FALSE;
				for (;;) {
					const DWORD modBufBytes = static_cast<DWORD>(hMods.size() * sizeof(HMODULE));
#ifdef _WIN64
					enumOk = EnumProcessModulesEx(hProcess, hMods.data(), modBufBytes, &cbNeeded, LIST_MODULES_ALL);
#else
					enumOk = EnumProcessModules(hProcess, hMods.data(), modBufBytes, &cbNeeded);
#endif
					if (!enumOk || cbNeeded <= modBufBytes || hMods.size() >= 32768)
						break;
					hMods.resize(std::min<size_t>(32768, static_cast<size_t>((cbNeeded / sizeof(HMODULE)) + 64)));
				}

				if (enumOk)
				{
					bool isModulePresent = false;
					const DWORD modCount = std::min<DWORD>(cbNeeded / sizeof(HMODULE), static_cast<DWORD>(hMods.size()));
					for (DWORD j = 0; j < modCount; j++)
					{
						WCHAR szModName[MAX_PATH];

						if (GetModuleFileNameExW(hProcess, hMods[j], szModName,
							sizeof(szModName) / sizeof(WCHAR)))
						{
							PathStripPathW(szModName);

							for (unsigned k = 0; k < withoutModuleCount; k++) {
								if (wcsicmp(szModName, withoutModule[k]) == 0) {
									goto nextProcess;
								}
							}

							for (unsigned k = 0; k < withModuleCount; k++) {
								if (wcsicmp(szModName, withModule[k]) == 0) {
									isModulePresent = true;
									break;
								}
							}
						}
					}
					if (isModulePresent) {
						if (requireWindow) {
							HWND wnd = find_main_window(aProcesses[i]);
							if (wnd) {
								int w = GetSystemMetrics(SM_CXSCREEN);
								int h = GetSystemMetrics(SM_CYSCREEN);
								RECT rcWindow;
								GetWindowRect(wnd, &rcWindow);
								if ((w == (rcWindow.right - rcWindow.left)) &&
									(h == (rcWindow.bottom - rcWindow.top))) {

									DEBUG_MID_LEVEL << Q_FUNC_INFO << debug_buf_process << "has required module and fullscreen window";
									processes->append(aProcesses[i]);
								} else {
									DEBUG_MID_LEVEL << Q_FUNC_INFO << debug_buf_process << "has required module and non-fullscreen window";
								}
							} else {
								DEBUG_MID_LEVEL << Q_FUNC_INFO << debug_buf_process << "has required module and no window";
							}
						}
						else {
							DEBUG_MID_LEVEL << Q_FUNC_INFO << debug_buf_process << "has required module";
							processes->append(aProcesses[i]);
						}
					}
				} else {
					DEBUG_HIGH_LEVEL << Q_FUNC_INFO << debug_buf_process << "module enum failed:" << GetLastError();
				}
			}
		nextProcess:
			// Release the handle to the process.
			CloseHandle(hProcess);
		}
	}

	return processes;
}

QList<DWORD> * getDxProcessesIDs(QList<DWORD> * processes, LPCWSTR wstrSystemRootPath) {
	return getProcessesIDs(processes, pwstrDxModules, SIZEOF_ARRAY(pwstrDxModules), pwstrHookModules, SIZEOF_ARRAY(pwstrHookModules), wstrSystemRootPath, true);
}

QList<DWORD> * getDxgiProcessesIDs(QList<DWORD> * processes, LPCWSTR wstrSystemRootPath) {
	return getProcessesIDs(processes, pwstrDxgiModules, SIZEOF_ARRAY(pwstrDxgiModules), pwstrHookModules, SIZEOF_ARRAY(pwstrHookModules), wstrSystemRootPath, true);
}

QList<DWORD> * getHookedProcessesIDs(QList<DWORD> * processes, LPCWSTR wstrSystemRootPath) {
	return getProcessesIDs(processes, pwstrHookModules, SIZEOF_ARRAY(pwstrHookModules), NULL, 0, wstrSystemRootPath, false);
}


static QString getProcessTokenUserSidString(HANDLE hProcess) {
	HANDLE hToken = NULL;
	if (!OpenProcessToken(hProcess, TOKEN_QUERY, &hToken))
		return QString();

	DWORD needed = 0;
	GetTokenInformation(hToken, TokenUser, NULL, 0, &needed);
	if (needed == 0) {
		CloseHandle(hToken);
		return QString();
	}

	QByteArray buf(static_cast<int>(needed), 0);
	QString result;
	if (GetTokenInformation(hToken, TokenUser, buf.data(), needed, &needed)) {
		const TOKEN_USER *tokenUser = reinterpret_cast<const TOKEN_USER *>(buf.constData());
		LPWSTR strSid = NULL;
		if (ConvertSidToStringSidW(tokenUser->User.Sid, &strSid) && strSid) {
			result = QString::fromWCharArray(strSid);
			LocalFree(strSid);
		}
	}
	CloseHandle(hToken);
	return result;
}

PSECURITY_DESCRIPTOR BuildHookObjectSD(DWORD interactiveUserAccessMask, bool highIntegrityNoWriteUp) {
	const QString currentSid = getProcessTokenUserSidString(GetCurrentProcess());
	if (currentSid.isEmpty())
		return NULL;

	QString shellSid;
	HWND hShellWnd = GetShellWindow();
	if (hShellWnd) {
		DWORD shellPid = 0;
		GetWindowThreadProcessId(hShellWnd, &shellPid);
		if (shellPid != 0) {
			HANDLE hShellProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, shellPid);
			if (hShellProc) {
				shellSid = getProcessTokenUserSidString(hShellProc);
				CloseHandle(hShellProc);
			}
		}
	}

	const BOOL isAdmin = IsUserAdmin();
	const QString hexMask = QStringLiteral("0x%1").arg(static_cast<quint32>(interactiveUserAccessMask), 8, 16, QLatin1Char('0'));

	QString sddl = QStringLiteral("D:P(A;;GA;;;SY)(A;;GA;;;BA)");
	sddl += QStringLiteral("(A;;%1;;;%2)").arg(hexMask, currentSid);

	if (!shellSid.isEmpty() && shellSid.compare(currentSid, Qt::CaseInsensitive) != 0) {
		sddl += QStringLiteral("(A;;%1;;;%2)").arg(hexMask, shellSid);
	}

	if (highIntegrityNoWriteUp && isAdmin) {
		sddl += QStringLiteral("S:(ML;;NW;;;HI)");
	} else {
		sddl += QStringLiteral("S:(ML;;NW;;;ME)");
	}

	PSECURITY_DESCRIPTOR pSD = NULL;
	const std::wstring sddlW = sddl.toStdWString();
	if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddlW.c_str(), SDDL_REVISION_1, &pSD, NULL)) {
		return NULL;
	}
	return pSD;
}

VOID FreeHookObjectSD(PSECURITY_DESCRIPTOR pSD) {
	if (pSD)
		LocalFree(pSD);
}

namespace
{
	std::int64_t steadyNowMs()
	{
		return std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::steady_clock::now().time_since_epoch()).count();
	}

	constexpr std::int64_t kGammaRampReloadIntervalMs = 15000;
} // namespace

#if defined(NIGHTLIGHT_SUPPORT)
namespace
{
	struct NightLightKeyPaths
	{
		const wchar_t* stateSubKey;
		const wchar_t* settingsSubKey;
		bool allowLegacyHeader;
	};

	const NightLightKeyPaths kActiveNightLightKeys = {
		L"Software\\Microsoft\\Windows\\CurrentVersion\\CloudStore\\Store\\DefaultAccount\\Current\\default$windows.data.bluelightreduction.bluelightreductionstate\\windows.data.bluelightreduction.bluelightreductionstate",
		L"Software\\Microsoft\\Windows\\CurrentVersion\\CloudStore\\Store\\DefaultAccount\\Current\\default$windows.data.bluelightreduction.settings\\windows.data.bluelightreduction.settings",
		false
	};

	const NightLightKeyPaths kLegacyNightLightKeys = {
		L"Software\\Microsoft\\Windows\\CurrentVersion\\CloudStore\\Store\\Cache\\DefaultAccount\\$$windows.data.bluelightreduction.bluelightreductionstate\\Current",
		L"Software\\Microsoft\\Windows\\CurrentVersion\\CloudStore\\Store\\Cache\\DefaultAccount\\$$windows.data.bluelightreduction.settings\\Current",
		true
	};

	constexpr DWORD kMaxNightLightBlobBytes = 65536;
	constexpr DWORD kNightLightReopenDelayMs = 5000;
	constexpr int kMaxRegistryReadAttempts = 4;

	bool readRegistryBinary(const wchar_t* subKey, std::vector<std::uint8_t>& out)
	{
		out.clear();
		HKEY hKey = NULL;
		if (RegOpenKeyExW(HKEY_CURRENT_USER, subKey, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
			return false;

		DWORD type = 0;
		DWORD size = 0;
		LONG rc = RegQueryValueExW(hKey, L"Data", NULL, &type, NULL, &size);
		bool ok = false;
		if (rc == ERROR_SUCCESS && type == REG_BINARY)
		{
			for (int attempt = 0; attempt < kMaxRegistryReadAttempts && size > 0 && size <= kMaxNightLightBlobBytes; ++attempt)
			{
				out.resize(size);
				rc = RegQueryValueExW(hKey, L"Data", NULL, &type, out.data(), &size);
				if (rc == ERROR_SUCCESS)
				{
					if (type == REG_BINARY && size > 0 && size <= out.size())
					{
						out.resize(size);
						ok = true;
					}
					break;
				}
				if (rc != ERROR_MORE_DATA || type != REG_BINARY)
					break;
			}
		}

		if (!ok)
			out.clear();
		RegCloseKey(hKey);
		return ok;
	}

	bool readStateFromKey(const NightLightKeyPaths& paths, Grab::WinNightLight::State& out)
	{
		std::vector<std::uint8_t> bytes;
		return readRegistryBinary(paths.stateSubKey, bytes) &&
			Grab::WinNightLight::parseStateBlob(bytes.data(), bytes.size(), out, paths.allowLegacyHeader);
	}

	bool readSettingsFromKey(const NightLightKeyPaths& paths, Grab::WinNightLight::Settings& out)
	{
		std::vector<std::uint8_t> bytes;
		return readRegistryBinary(paths.settingsSubKey, bytes) &&
			Grab::WinNightLight::parseSettingsBlob(bytes.data(), bytes.size(), out, paths.allowLegacyHeader);
	}

	const NightLightKeyPaths* detectNightLightKeyPaths()
	{
		Grab::WinNightLight::State state;
		Grab::WinNightLight::Settings settings;
		if (readStateFromKey(kActiveNightLightKeys, state) && readSettingsFromKey(kActiveNightLightKeys, settings))
			return &kActiveNightLightKeys;
		if (readStateFromKey(kLegacyNightLightKeys, state) && readSettingsFromKey(kLegacyNightLightKeys, settings))
			return &kLegacyNightLightKeys;
		return nullptr;
	}
} // namespace

	struct NightLight::Impl
	{
		struct WatchEntry
		{
			const wchar_t* subKey = nullptr;
			HKEY keyHandle = NULL;
			HANDLE eventHandle = NULL;
			bool armed = false;
			std::int64_t nextRetryMs = 0;
		};

		explicit Impl(const NightLightKeyPaths& keyPaths) : paths(keyPaths)
		{
			hasInitialState = readStateFromKey(paths, lastState);
			hasInitialSettings = readSettingsFromKey(paths, lastSettings);
			if (hasInitialState && hasInitialSettings)
			{
				smoother.reset(
					lastState.active && lastState.usable,
					lastSettings.previewing,
					lastSettings.colorTemperature,
					steadyNowMs());
			}
		}

		~Impl()
		{
			stopWatching();
		}

		void startWatching()
		{
			if (watchThread.joinable())
				return;

			stopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
			if (!stopEvent)
			{
				const DWORD err = GetLastError();
				closeHandles();
				qWarning() << Q_FUNC_INFO << "Unable to create Night Light stop event:" << err;
				return;
			}
			entries[0].subKey = paths.stateSubKey;
			entries[1].subKey = paths.settingsSubKey;
			entries[0].eventHandle = CreateEventW(NULL, FALSE, FALSE, NULL);
			if (!entries[0].eventHandle)
			{
				const DWORD err = GetLastError();
				closeHandles();
				qWarning() << Q_FUNC_INFO << "Unable to create Night Light state event:" << err;
				return;
			}
			entries[1].eventHandle = CreateEventW(NULL, FALSE, FALSE, NULL);
			if (!entries[1].eventHandle)
			{
				const DWORD err = GetLastError();
				closeHandles();
				qWarning() << Q_FUNC_INFO << "Unable to create Night Light settings event:" << err;
				return;
			}

			watcherActive.store(true, std::memory_order_release);
			try
			{
				watchThread = std::thread([this]() { watchLoop(); });
			}
			catch (const std::exception& e)
			{
				watcherActive.store(false, std::memory_order_release);
				closeHandles();
				qWarning() << Q_FUNC_INFO << "Unable to start Night Light watcher thread:" << e.what();
			}
		}

		void stopWatching()
		{
			if (stopEvent)
				SetEvent(stopEvent);
			if (watchThread.joinable())
				watchThread.join();
			watcherActive.store(false, std::memory_order_release);
			closeHandles();
		}

		bool sample(std::uint16_t& colorTemperatureOut)
		{
			const std::int64_t nowMs = steadyNowMs();
			bool shouldPoll = false;
			if (!watcherActive.load(std::memory_order_acquire))
			{
				std::lock_guard<std::mutex> lock(mutex);
				if (!hasFallbackPoll || (nowMs - lastFallbackPollMs) >= static_cast<std::int64_t>(kNightLightReopenDelayMs))
				{
					lastFallbackPollMs = nowMs;
					hasFallbackPoll = true;
					shouldPoll = true;
				}
			}
			if (shouldPoll)
				refreshSnapshot(true, true);

			std::lock_guard<std::mutex> lock(mutex);
			const std::int64_t sampleMs = shouldPoll ? steadyNowMs() : nowMs;
			if (!smoother.isEngaged(sampleMs))
			{
				colorTemperatureOut = Grab::WinNightLight::kMaxColorTemperature;
				return false;
			}
			colorTemperatureOut = smoother.colorTemperature(sampleMs);
			return true;
		}

	private:
		void closeHandles()
		{
			for (WatchEntry& entry : entries)
			{
				if (entry.keyHandle)
				{
					RegCloseKey(entry.keyHandle);
					entry.keyHandle = NULL;
				}
				if (entry.eventHandle)
				{
					CloseHandle(entry.eventHandle);
					entry.eventHandle = NULL;
				}
				entry.armed = false;
				entry.nextRetryMs = 0;
			}
			if (stopEvent)
			{
				CloseHandle(stopEvent);
				stopEvent = NULL;
			}
		}

		static void armEntry(WatchEntry& entry, std::int64_t nowMs)
		{
			if (entry.armed || nowMs < entry.nextRetryMs)
				return;
			if (!entry.keyHandle)
			{
				HKEY hKey = NULL;
				if (RegOpenKeyExW(HKEY_CURRENT_USER, entry.subKey, 0, KEY_READ | KEY_NOTIFY, &hKey) != ERROR_SUCCESS)
				{
					entry.nextRetryMs = nowMs + static_cast<std::int64_t>(kNightLightReopenDelayMs);
					return;
				}
				entry.keyHandle = hKey;
			}
			const LONG rc = RegNotifyChangeKeyValue(
				entry.keyHandle, FALSE, REG_NOTIFY_CHANGE_LAST_SET, entry.eventHandle, TRUE);
			if (rc == ERROR_SUCCESS)
			{
				entry.armed = true;
				entry.nextRetryMs = 0;
			}
			else
			{
				RegCloseKey(entry.keyHandle);
				entry.keyHandle = NULL;
				entry.nextRetryMs = nowMs + static_cast<std::int64_t>(kNightLightReopenDelayMs);
			}
		}

		void refreshSnapshot(bool readState, bool readSettings)
		{
			{
				std::lock_guard<std::mutex> lock(mutex);
				if (!hasInitialState)
					readState = true;
				if (!hasInitialSettings)
					readSettings = true;
			}

			Grab::WinNightLight::State nextState;
			Grab::WinNightLight::Settings nextSettings;
			bool stateOk = false;
			bool settingsOk = false;

			if (readState)
				stateOk = readStateFromKey(paths, nextState);
			if (readSettings)
				settingsOk = readSettingsFromKey(paths, nextSettings);
			if (!stateOk && !settingsOk)
				return;

			std::lock_guard<std::mutex> lock(mutex);
			if (stateOk)
			{
				lastState = nextState;
				hasInitialState = true;
			}
			if (settingsOk)
			{
				lastSettings = nextSettings;
				hasInitialSettings = true;
			}
			if (hasInitialState && hasInitialSettings)
			{
				smoother.update(
					lastState.active && lastState.usable,
					lastSettings.previewing,
					lastState.trigger,
					lastSettings.colorTemperature,
					steadyNowMs());
			}
		}

		void watchLoop()
		{
			// Arm before reading so updates occurring during startup are not missed.
			const std::int64_t startMs = steadyNowMs();
			armEntry(entries[0], startMs);
			armEntry(entries[1], startMs);
			refreshSnapshot(true, true);

			for (;;)
			{
				const std::int64_t loopMs = steadyNowMs();
				HANDLE waitHandles[3] = { stopEvent, NULL, NULL };
				int handleToEntry[3] = { -1, -1, -1 };
				DWORD handleCount = 1;
				bool allArmed = true;
				bool shouldRefresh[2] = { false, false };
				std::int64_t minRetryDelayMs = static_cast<std::int64_t>(kNightLightReopenDelayMs);

				for (int i = 0; i < 2; ++i)
				{
					if (!entries[i].armed)
					{
						const bool retryDue = (loopMs >= entries[i].nextRetryMs);
						armEntry(entries[i], loopMs);
						shouldRefresh[i] = retryDue || entries[i].armed;
					}
					if (entries[i].armed)
					{
						handleToEntry[handleCount] = i;
						waitHandles[handleCount] = entries[i].eventHandle;
						++handleCount;
					}
					else
					{
						allArmed = false;
						const std::int64_t remaining = entries[i].nextRetryMs - loopMs;
						minRetryDelayMs = std::min(
							minRetryDelayMs,
							std::clamp<std::int64_t>(remaining, 1, static_cast<std::int64_t>(kNightLightReopenDelayMs)));
					}
				}

				if (shouldRefresh[0] || shouldRefresh[1])
					refreshSnapshot(shouldRefresh[0], shouldRefresh[1]);

				const DWORD timeoutMs = allArmed ? INFINITE : static_cast<DWORD>(minRetryDelayMs);
				const DWORD waitResult = WaitForMultipleObjects(handleCount, waitHandles, FALSE, timeoutMs);
				if (waitResult == WAIT_OBJECT_0)
					break;
				if (waitResult == WAIT_FAILED)
				{
					const DWORD err = GetLastError();
					qWarning() << Q_FUNC_INFO << "Night Light watcher wait failed:" << err;
					watcherActive.store(false, std::memory_order_release);
					break;
				}

				if (waitResult == WAIT_TIMEOUT)
					continue;

				const DWORD signaledIndex = waitResult - WAIT_OBJECT_0;
				if (signaledIndex > 0 && signaledIndex < handleCount)
				{
					const int entryIndex = handleToEntry[signaledIndex];
					if (entryIndex >= 0 && entryIndex < 2)
					{
						entries[entryIndex].armed = false;
						entries[entryIndex].nextRetryMs = 0;
						// Re-arm immediately before reading to avoid missing rapid slider updates.
						armEntry(entries[entryIndex], steadyNowMs());
						refreshSnapshot(entryIndex == 0, entryIndex == 1);
					}
				}
			}
		}

		const NightLightKeyPaths& paths;
		HANDLE stopEvent = NULL;
		WatchEntry entries[2];
		std::thread watchThread;
		std::atomic<bool> watcherActive{ false };
		std::mutex mutex;
		Grab::WinNightLight::State lastState;
		Grab::WinNightLight::Settings lastSettings;
		bool hasInitialState = false;
		bool hasInitialSettings = false;
		std::int64_t lastFallbackPollMs = 0;
		bool hasFallbackPoll = false;
		Grab::WinNightLight::TransitionSmoother smoother;
	};

	NightLight::NightLight() : _client(nullptr)
	{
		if (const NightLightKeyPaths* paths = detectNightLightKeyPaths())
		{
			auto client = std::make_unique<Impl>(*paths);
			client->startWatching();
			_client = client.release();
		}
	}

	NightLight::~NightLight()
	{
		delete _client;
		_client = nullptr;
	}

	bool NightLight::isSupported()
	{
		return detectNightLightKeyPaths() != nullptr;
	}

	void NightLight::apply(QList<QRgb>& colors, const double gamma)
	{
		_gammaRamp.apply(colors, gamma);
		std::uint16_t colorTemp = Grab::WinNightLight::kMaxColorTemperature;
		if (_client && _client->sample(colorTemp))
			PrismatikMath::applyBlueLightReduction(colors, colorTemp, gamma);
	}
#endif // NIGHTLIGHT_SUPPORT

	bool GammaRamp::isSupported()
	{
		HDC dc = NULL;
		WORD GammaArray[3][256];
		const bool supported = loadGamma(&GammaArray, &dc);
		if (dc != NULL)
			DeleteDC(dc);
		return supported;
	}

	bool GammaRamp::loadGamma(LPVOID gamma, HDC* dc, bool logFailure)
	{
		POINT p;
		MONITORINFOEX monInfo;
		p.x = 0;
		p.y = 0;
		monInfo.cbSize = sizeof(MONITORINFOEX);

		HMONITOR mon = MonitorFromPoint(p, MONITOR_DEFAULTTOPRIMARY);
		if (!GetMonitorInfo(mon, &monInfo)) {
			const DWORD err = GetLastError();
			if (logFailure)
				qWarning() << Q_FUNC_INFO << "Unable to get monitor info:" << err;
			return false;
		}

		*dc = CreateDC(TEXT("DISPLAY"), monInfo.szDevice, NULL, NULL);
		if (*dc == NULL) {
			const DWORD err = GetLastError();
			if (logFailure)
				qWarning() << Q_FUNC_INFO << "Unable to create DC:" << err;
			return false;
		}
		if (!GetDeviceGammaRamp(*dc, gamma)) {
			const DWORD err = GetLastError();
			if (logFailure)
				qWarning() << Q_FUNC_INFO << "Unable to get device gamma ramp:" << err;
			DeleteDC(*dc);
			*dc = NULL;
			return false;
		}

		return true;
	}

	void GammaRamp::apply(QList<QRgb>& colors, const double/*gamma*/)
	{
		// Reload the gamma ramp every 15 seconds only.
		// There seems to be a memory leak somewhere in the API and we don't
		// expect the ramp to change every frame.
		const std::int64_t nowMs = steadyNowMs();
		if (!_hasLoadedGamma || (nowMs - _gammaAgeMs) >= kGammaRampReloadIntervalMs) {
			HDC dc = NULL;
			_gammaAgeMs = nowMs;
			_hasLoadedGamma = true;
			_hasGamma = loadGamma(&_gammaArray, &dc, !_loadFailed);
			_loadFailed = !_hasGamma;
			if (dc != NULL)
				DeleteDC(dc);
		}

		if (!_hasGamma)
			return;

		for (QRgb& color : colors) {
			int red = qRed(color);
			int green = qGreen(color);
			int blue = qBlue(color);

			red = _gammaArray[0][red] >> 8;
			green = _gammaArray[1][green] >> 8;
			blue = _gammaArray[2][blue] >> 8;

			color = qRgb(red, green, blue);
		}
	}

} // namespace WinUtils
