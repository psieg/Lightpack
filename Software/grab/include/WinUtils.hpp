/*
 * WinUtils.hpp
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

#ifndef WINUTILS_HPP
#define WINUTILS_HPP

#pragma once

#if !defined NOMINMAX
#define NOMINMAX
#endif

#if !defined WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <QList>
#include <QRgb>
#include <cstdint>
#include "BlueLightReduction.hpp"

namespace WinUtils
{
extern const WCHAR lightpackHooksDllName[];
extern const WCHAR lightpackUnhookDllName[];
#ifdef _WIN64
extern const WCHAR lightpackHooksDllName32[];
extern const WCHAR lightpackOffsetFinderName[];
#endif

BOOL SetPrivilege(HANDLE hToken, LPCTSTR szPrivName, BOOL fEnable);

BOOL AcquirePrivileges();

BOOL IsUserAdmin(VOID);

QList<DWORD> * getDxProcessesIDs(QList<DWORD> * processes, LPCWSTR wstrSystemRootPath);
QList<DWORD> * getDxgiProcessesIDs(QList<DWORD> * processes, LPCWSTR wstrSystemRootPath);
QList<DWORD> * getHookedProcessesIDs(QList<DWORD> * processes, LPCWSTR wstrSystemRootPath);

PSECURITY_DESCRIPTOR BuildHookObjectSD(DWORD interactiveUserAccessMask, bool highIntegrityNoWriteUp);
VOID FreeHookObjectSD(PSECURITY_DESCRIPTOR pSD);

	class GammaRamp : public BlueLightReduction::Client
	{
	public:
		GammaRamp() = default;
		~GammaRamp() override = default;
		void apply(QList<QRgb>& colors, const double/*gamma*/) override;
		static bool isSupported();
	private:
		std::int64_t _gammaAgeMs = 0;
		bool _hasLoadedGamma = false;
		bool _hasGamma = false;
		bool _loadFailed = false;
		WORD _gammaArray[3][256] = {};
		static bool loadGamma(LPVOID gamma, HDC* dc, bool logFailure = true);
	};

#if defined(NIGHTLIGHT_SUPPORT)
	class NightLight : public BlueLightReduction::Client
	{
	public:
		NightLight();
		~NightLight() override;
		void apply(QList<QRgb>& colors, const double gamma) override;
		static bool isSupported();
	private:
		struct Impl;
		Impl* _client;
		GammaRamp _gammaRamp;
	};
#endif // NIGHTLIGHT_SUPPORT
}

#endif // WINUTILS_HPP
