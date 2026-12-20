/*
 * WinNightLightParserTest.cpp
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

#include "WinNightLightParserTest.hpp"
#include "WinNightLightParser.hpp"

#include <QtTest>
#include <cstdint>
#include <vector>

namespace
{

using namespace Grab::WinNightLight;

// Real blobs captured on Windows 11 Pro 26H2 (build 26300.10251)
constexpr std::uint8_t kStateBaselineOff[] = {
	0x43, 0x42, 0x01, 0x00, 0x0A, 0x02, 0x01, 0x00, 0x2A, 0x06, 0xAD, 0xFD, 0x9E, 0xD9, 0x06,
	0x2A, 0x2B, 0x0E, 0x10,
	0x43, 0x42, 0x01, 0x00, 0xC6, 0x14, 0xC3, 0xFE, 0xE0, 0xCC, 0xEE, 0x8E, 0xE4, 0xEE, 0x01, 0x00,
	0x00, 0x00, 0x00
};

constexpr std::uint8_t kStateManualOn[] = {
	0x43, 0x42, 0x01, 0x00, 0x0A, 0x02, 0x01, 0x00, 0x2A, 0x06, 0x86, 0x97, 0xA0, 0xD9, 0x06,
	0x2A, 0x2B, 0x0E, 0x15,
	0x43, 0x42, 0x01, 0x00, 0x10, 0x00, 0xD0, 0x0A, 0x02,
	0xC6, 0x14, 0x90, 0x9A, 0xA9, 0xBE, 0xCB, 0x94, 0xE4, 0xEE, 0x01, 0x00,
	0x00, 0x00, 0x00
};

constexpr std::uint8_t kStateManualOff[] = {
	0x43, 0x42, 0x01, 0x00, 0x0A, 0x02, 0x01, 0x00, 0x2A, 0x06, 0xDB, 0x97, 0xA0, 0xD9, 0x06,
	0x2A, 0x2B, 0x0E, 0x13,
	0x43, 0x42, 0x01, 0x00, 0xD0, 0x0A, 0x02,
	0xC6, 0x14, 0xD3, 0x95, 0xD7, 0xD0, 0xCC, 0x94, 0xE4, 0xEE, 0x01, 0x00,
	0x00, 0x00, 0x00
};

constexpr std::uint8_t kSettingsBaseline4963[] = {
	0x43, 0x42, 0x01, 0x00, 0x0A, 0x02, 0x01, 0x00, 0x2A, 0x06, 0x99, 0xCD, 0xD0, 0xBF, 0x06,
	0x2A, 0x2B, 0x0E, 0x1E,
	0x43, 0x42, 0x01, 0x00, 0x02, 0x01, 0xC2, 0x0A, 0x00, 0xCA, 0x14, 0x0E, 0x14, 0x00,
	0xCA, 0x1E, 0x0E, 0x07, 0x00, 0xCF, 0x28, 0xC6, 0x4D, 0xCA, 0x32, 0x00, 0xCA, 0x3C, 0x00, 0x00,
	0x00, 0x00, 0x00
};

constexpr std::uint8_t kSettingsCool6023[] = {
	0x43, 0x42, 0x01, 0x00, 0x0A, 0x02, 0x01, 0x00, 0x2A, 0x06, 0xBE, 0x97, 0xA0, 0xD9, 0x06,
	0x2A, 0x2B, 0x0E, 0x1E,
	0x43, 0x42, 0x01, 0x00, 0x02, 0x01, 0xC2, 0x0A, 0x00, 0xCA, 0x14, 0x0E, 0x14, 0x00,
	0xCA, 0x1E, 0x0E, 0x07, 0x00, 0xCF, 0x28, 0x8E, 0x5E, 0xCA, 0x32, 0x00, 0xCA, 0x3C, 0x00, 0x00,
	0x00, 0x00, 0x00
};

constexpr std::uint8_t kSettingsWarm2737Previewing[] = {
	0x43, 0x42, 0x01, 0x00, 0x0A, 0x02, 0x01, 0x00, 0x2A, 0x06, 0xD6, 0x99, 0xA0, 0xD9, 0x06,
	0x2A, 0x2B, 0x0E, 0x21,
	0x43, 0x42, 0x01, 0x00, 0x02, 0x01, 0xC2, 0x0A, 0x00, 0xCA, 0x14, 0x0E, 0x14, 0x00,
	0xCA, 0x1E, 0x0E, 0x07, 0x00, 0xCF, 0x28, 0xE2, 0x2A, 0xCA, 0x32, 0x00, 0xCA, 0x3C, 0x00,
	0xC2, 0x46, 0x01, 0x00,
	0x00, 0x00, 0x00
};

constexpr std::uint8_t kSettingsReleased4910[] = {
	0x43, 0x42, 0x01, 0x00, 0x0A, 0x02, 0x01, 0x00, 0x2A, 0x06, 0xAA, 0x9A, 0xA0, 0xD9, 0x06,
	0x2A, 0x2B, 0x0E, 0x1E,
	0x43, 0x42, 0x01, 0x00, 0x02, 0x01, 0xC2, 0x0A, 0x00, 0xCA, 0x14, 0x0E, 0x14, 0x00,
	0xCA, 0x1E, 0x0E, 0x07, 0x00, 0xCF, 0x28, 0xDC, 0x4C, 0xCA, 0x32, 0x00, 0xCA, 0x3C, 0x00, 0x00,
	0x00, 0x00, 0x00
};

constexpr std::uint8_t kSettingsScheduleDisabled4910[] = {
	0x43, 0x42, 0x01, 0x00, 0x0A, 0x02, 0x01, 0x00, 0x2A, 0x06, 0xAC, 0x9A, 0xA0, 0xD9, 0x06,
	0x2A, 0x2B, 0x0E, 0x1C,
	0x43, 0x42, 0x01, 0x00, 0xC2, 0x0A, 0x00, 0xCA, 0x14, 0x0E, 0x14, 0x00,
	0xCA, 0x1E, 0x0E, 0x07, 0x00, 0xCF, 0x28, 0xDC, 0x4C, 0xCA, 0x32, 0x00, 0xCA, 0x3C, 0x00, 0x00,
	0x00, 0x00, 0x00
};

void appendVarint(std::vector<std::uint8_t> &buf, std::uint64_t v)
{
	do
	{
		std::uint8_t byte = static_cast<std::uint8_t>(v & 0x7Fu);
		v >>= 7;
		if (v != 0)
			byte |= 0x80u;
		buf.push_back(byte);
	} while (v != 0);
}

std::uint64_t zigZagEncode(std::int64_t v)
{
	const auto u = static_cast<std::uint64_t>(v);
	return (u << 1) ^ static_cast<std::uint64_t>(v >> 63);
}

std::vector<std::uint8_t> wrapOuterEnvelope(const std::vector<std::uint8_t> &inner, std::uint8_t listElemType = 0x0E)
{
	std::vector<std::uint8_t> out = {
		0x43, 0x42, 0x01, 0x00,
		0x0A, 0x02, 0x01, 0x00,
		0x2A, 0x06, 0x01,
		0x2A, 0x2B, listElemType
	};
	appendVarint(out, inner.size());
	out.insert(out.end(), inner.begin(), inner.end());
	out.push_back(0x00);
	out.push_back(0x00);
	out.push_back(0x00);
	return out;
}

std::vector<std::uint8_t> wrapLegacyHeader(const std::vector<std::uint8_t> &inner)
{
	std::vector<std::uint8_t> out = {
		0x02, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00
	};
	out.insert(out.end(), inner.begin(), inner.end());
	return out;
}

} // namespace

void WinNightLightParserTest::testCapturedStateBlobs()
{
	State state;

	QVERIFY(parseStateBlob(kStateBaselineOff, sizeof(kStateBaselineOff), state, false));
	QCOMPARE(state.active, false);
	QCOMPARE(state.trigger, 0);
	QCOMPARE(state.usable, true);
	QVERIFY(state.changedOn != 0);

	QVERIFY(parseStateBlob(kStateManualOn, sizeof(kStateManualOn), state, false));
	QCOMPARE(state.active, true);
	QCOMPARE(state.trigger, 1);
	QCOMPARE(state.usable, true);
	QVERIFY(state.changedOn != 0);

	QVERIFY(parseStateBlob(kStateManualOff, sizeof(kStateManualOff), state, false));
	QCOMPARE(state.active, false);
	QCOMPARE(state.trigger, 1);
	QCOMPARE(state.usable, true);
	QVERIFY(state.changedOn != 0);
}

void WinNightLightParserTest::testCapturedSettingsBlobs()
{
	Settings settings;

	QVERIFY(parseSettingsBlob(kSettingsBaseline4963, sizeof(kSettingsBaseline4963), settings, false));
	QCOMPARE(settings.enabled, true);
	QCOMPARE(settings.onSunSchedule, false);
	QCOMPARE(settings.colorTemperature, static_cast<std::uint16_t>(4963));
	QCOMPARE(settings.previewing, false);

	QVERIFY(parseSettingsBlob(kSettingsCool6023, sizeof(kSettingsCool6023), settings, false));
	QCOMPARE(settings.enabled, true);
	QCOMPARE(settings.onSunSchedule, false);
	QCOMPARE(settings.colorTemperature, static_cast<std::uint16_t>(6023));
	QCOMPARE(settings.previewing, false);

	QVERIFY(parseSettingsBlob(kSettingsWarm2737Previewing, sizeof(kSettingsWarm2737Previewing), settings, false));
	QCOMPARE(settings.enabled, true);
	QCOMPARE(settings.onSunSchedule, false);
	QCOMPARE(settings.colorTemperature, static_cast<std::uint16_t>(2737));
	QCOMPARE(settings.previewing, true);

	QVERIFY(parseSettingsBlob(kSettingsReleased4910, sizeof(kSettingsReleased4910), settings, false));
	QCOMPARE(settings.enabled, true);
	QCOMPARE(settings.onSunSchedule, false);
	QCOMPARE(settings.colorTemperature, static_cast<std::uint16_t>(4910));
	QCOMPARE(settings.previewing, false);

	QVERIFY(parseSettingsBlob(kSettingsScheduleDisabled4910, sizeof(kSettingsScheduleDisabled4910), settings, false));
	QCOMPARE(settings.enabled, false);
	QCOMPARE(settings.onSunSchedule, false);
	QCOMPARE(settings.colorTemperature, static_cast<std::uint16_t>(4910));
	QCOMPARE(settings.previewing, false);
}

void WinNightLightParserTest::testDefaultsClampingAndFlags()
{
	// Empty inner settings struct -> all defaults
	const std::vector<std::uint8_t> emptyInner = { 0x43, 0x42, 0x01, 0x00, 0x00 };
	const auto emptySettings = wrapOuterEnvelope(emptyInner, 0x03 /* BT_UINT8 */);
	Settings settings;
	QVERIFY(parseSettingsBlob(emptySettings.data(), emptySettings.size(), settings, false));
	QCOMPARE(settings.enabled, false);
	QCOMPARE(settings.onSunSchedule, true);
	QCOMPARE(settings.colorTemperature, kMaxColorTemperature);
	QCOMPARE(settings.previewing, false);

	// Out-of-range low temperature clamped to 1200 K
	std::vector<std::uint8_t> lowTempInner = { 0x43, 0x42, 0x01, 0x00, 0xCF, 0x28 };
	appendVarint(lowTempInner, zigZagEncode(500));
	lowTempInner.push_back(0x00);
	const auto lowTempBlob = wrapOuterEnvelope(lowTempInner);
	QVERIFY(parseSettingsBlob(lowTempBlob.data(), lowTempBlob.size(), settings, false));
	QCOMPARE(settings.colorTemperature, kMinColorTemperature);

	// Out-of-range high temperature clamped to 6500 K
	std::vector<std::uint8_t> highTempInner = { 0x43, 0x42, 0x01, 0x00, 0xCF, 0x28 };
	appendVarint(highTempInner, zigZagEncode(9000));
	highTempInner.push_back(0x00);
	const auto highTempBlob = wrapOuterEnvelope(highTempInner);
	QVERIFY(parseSettingsBlob(highTempBlob.data(), highTempBlob.size(), settings, false));
	QCOMPARE(settings.colorTemperature, kMaxColorTemperature);

	// State with non-zero status (not active) and usable=false
	std::vector<std::uint8_t> stateInner = {
		0x43, 0x42, 0x01, 0x00,
		0x10, 0x02,       // field 0 BT_INT32 = 1 (not 0 -> inactive)
		0xC2, 0x1E, 0x00, // field 30 BT_BOOL = false (usable=false)
		0x00
	};
	const auto stateBlob = wrapOuterEnvelope(stateInner);
	State state;
	QVERIFY(parseStateBlob(stateBlob.data(), stateBlob.size(), state, false));
	QCOMPARE(state.active, false);
	QCOMPARE(state.usable, false);
}

void WinNightLightParserTest::testUnknownFieldsSkipped()
{
	// Inner settings containing unknown fields of multiple Bond types plus field 40
	std::vector<std::uint8_t> inner = {
		0x43, 0x42, 0x01, 0x00,
		0xC7, 0x50, 0x00, 0x00, 0x00, 0x00, // field 80 BT_FLOAT
		0xC8, 0x51, 0, 0, 0, 0, 0, 0, 0, 0, // field 81 BT_DOUBLE
		0xC9, 0x52, 0x02, 'h', 'i',         // field 82 BT_STRING
		0xCA, 0x53, 0x02, 0x01, 0x00,       // field 83 BT_STRUCT { f0: true }
		0xCB, 0x54, 0x03, 0x02, 0xAA, 0xBB, // field 84 BT_LIST<UINT8>[2]
		0xCD, 0x55, 0x03, 0x02, 0x01, 0x01, 0x02, // field 85 BT_MAP<UINT8,BOOL>[1]
		0xE2, 0x00, 0x01, 0x01,             // field 256 (16-bit id) BT_BOOL = true
		0xCF, 0x28                          // field 40 BT_INT16 = 3200 K
	};
	appendVarint(inner, zigZagEncode(3200));
	inner.push_back(0x00);

	// Outer envelope with an unknown field 5 before field 1
	std::vector<std::uint8_t> blob = {
		0x43, 0x42, 0x01, 0x00,
		0xA9, 0x01, 'x', // field 5 BT_STRING "x"
		0x2A, 0x06, 0x01,
		0x2A,
		0xA2, 0x01, // unknown field 5 inside f1.1: BT_BOOL = true
		0x2B, 0x0E
	};
	appendVarint(blob, inner.size());
	blob.insert(blob.end(), inner.begin(), inner.end());
	blob.push_back(0x00);
	blob.push_back(0x00);
	blob.push_back(0x00);

	Settings settings;
	QVERIFY(parseSettingsBlob(blob.data(), blob.size(), settings, false));
	QCOMPARE(settings.colorTemperature, static_cast<std::uint16_t>(3200));
}

void WinNightLightParserTest::testLegacyHeaderHandling()
{
	std::vector<std::uint8_t> legacyStateInner = {
		0x43, 0x42, 0x01, 0x00,
		0x10, 0x00,
		0xD0, 0x0A, 0x02,
		0x00
	};
	const auto legacyState = wrapLegacyHeader(legacyStateInner);
	State state;
	QVERIFY(!parseStateBlob(legacyState.data(), legacyState.size(), state, false));
	QVERIFY(parseStateBlob(legacyState.data(), legacyState.size(), state, true));
	QCOMPARE(state.active, true);
	QCOMPARE(state.trigger, 1);

	std::vector<std::uint8_t> legacySettingsInner = {
		0x43, 0x42, 0x01, 0x00,
		0xCF, 0x28
	};
	appendVarint(legacySettingsInner, zigZagEncode(2790));
	legacySettingsInner.push_back(0x00);
	const auto legacySettings = wrapLegacyHeader(legacySettingsInner);
	Settings settings;
	QVERIFY(!parseSettingsBlob(legacySettings.data(), legacySettings.size(), settings, false));
	QVERIFY(parseSettingsBlob(legacySettings.data(), legacySettings.size(), settings, true));
	QCOMPARE(settings.colorTemperature, static_cast<std::uint16_t>(2790));
}

void WinNightLightParserTest::testTruncatedAndMalformedBlobs()
{
	State state;
	Settings settings;

	QVERIFY(!parseStateBlob(nullptr, 0, state));
	QVERIFY(!parseSettingsBlob(nullptr, 0, settings));

	const std::uint8_t badMagic[] = { 0x43, 0x42, 0x02, 0x00, 0x00 };
	QVERIFY(!parseStateBlob(badMagic, sizeof(badMagic), state));
	QVERIFY(!parseSettingsBlob(badMagic, sizeof(badMagic), settings));

	// Every prefix truncation of captured blobs must fail cleanly
	for (std::size_t len = 0; len < sizeof(kStateManualOn); ++len)
		QVERIFY(!parseStateBlob(kStateManualOn, len, state, false));
	for (std::size_t len = 0; len < sizeof(kSettingsWarm2737Previewing); ++len)
		QVERIFY(!parseSettingsBlob(kSettingsWarm2737Previewing, len, settings, false));

	// Missing BT_STOP inside inner payload
	const std::vector<std::uint8_t> noStopInner = { 0x43, 0x42, 0x01, 0x00, 0x02, 0x01 };
	const auto noStopBlob = wrapOuterEnvelope(noStopInner);
	QVERIFY(!parseSettingsBlob(noStopBlob.data(), noStopBlob.size(), settings, false));

	// Wrong list element type in outer envelope
	const std::vector<std::uint8_t> validInner = { 0x43, 0x42, 0x01, 0x00, 0x00 };
	const auto wrongElemBlob = wrapOuterEnvelope(validInner, 0x05 /* BT_UINT32 */);
	QVERIFY(!parseSettingsBlob(wrongElemBlob.data(), wrongElemBlob.size(), settings, false));

	// Outer envelope with no inner payload list
	const std::uint8_t emptyOuter[] = { 0x43, 0x42, 0x01, 0x00, 0x00 };
	QVERIFY(!parseStateBlob(emptyOuter, sizeof(emptyOuter), state, false));

	// Wrong wire type for colorTemperature (BT_BOOL instead of BT_INT16) is skipped as unknown -> default 6500 K
	const std::vector<std::uint8_t> wrongFieldTypeInner = { 0x43, 0x42, 0x01, 0x00, 0xC2, 0x28, 0x01, 0x00 };
	const auto wrongFieldTypeBlob = wrapOuterEnvelope(wrongFieldTypeInner);
	QVERIFY(parseSettingsBlob(wrongFieldTypeBlob.data(), wrongFieldTypeBlob.size(), settings, false));
	QCOMPARE(settings.colorTemperature, kMaxColorTemperature);
}

void WinNightLightParserTest::testHostileVarintsCountsAndNesting()
{
	State state;
	Settings settings;

	// Overflowing 64-bit varint in state changedOn (10th byte = 0x02 -> bit 64 overflow)
	const std::vector<std::uint8_t> overflowInner = {
		0x43, 0x42, 0x01, 0x00,
		0xC6, 0x14,
		0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x02,
		0x00
	};
	const auto overflowBlob = wrapOuterEnvelope(overflowInner);
	QVERIFY(!parseStateBlob(overflowBlob.data(), overflowBlob.size(), state, false));

	// Huge list count (UINT64_MAX) in unknown field
	std::vector<std::uint8_t> hugeListInner = {
		0x43, 0x42, 0x01, 0x00,
		0xCB, 0x50, 0x03 // field 80 BT_LIST<UINT8>
	};
	appendVarint(hugeListInner, UINT64_MAX);
	hugeListInner.push_back(0x00);
	const auto hugeListBlob = wrapOuterEnvelope(hugeListInner);
	QVERIFY(!parseSettingsBlob(hugeListBlob.data(), hugeListBlob.size(), settings, false));

	// Deeply nested structs (> kMaxNestingDepth = 32)
	std::vector<std::uint8_t> deepInner = { 0x43, 0x42, 0x01, 0x00 };
	for (int i = 0; i < 40; ++i)
	{
		deepInner.push_back(0xCA);
		deepInner.push_back(0x50);
	}
	for (int i = 0; i < 41; ++i)
		deepInner.push_back(0x00);
	const auto deepBlob = wrapOuterEnvelope(deepInner);
	QVERIFY(!parseSettingsBlob(deepBlob.data(), deepBlob.size(), settings, false));
}

void WinNightLightParserTest::testTransitionSmoother()
{
	TransitionSmoother smoother;
	QCOMPARE(smoother.colorTemperature(0), kMaxColorTemperature);
	QCOMPARE(smoother.isEngaged(0), false);

	// Reset snaps directly
	smoother.reset(false, false, 4500, 1000);
	QCOMPARE(smoother.colorTemperature(1000), kMaxColorTemperature);
	QCOMPARE(smoother.isEngaged(1000), false);

	// Manual toggle ON: 2000 ms fade 6500 -> 4500
	smoother.update(true, false, kTriggerManual, 4500, 1000);
	QCOMPARE(smoother.isEngaged(1000), true);
	QCOMPARE(smoother.colorTemperature(1000), static_cast<std::uint16_t>(6500));
	QCOMPARE(smoother.colorTemperature(2000), static_cast<std::uint16_t>(5500));

	// Unrelated settings update mid-fade must not cancel the fade
	smoother.update(true, false, kTriggerManual, 4500, 2000);
	QCOMPARE(smoother.colorTemperature(2500), static_cast<std::uint16_t>(5000));
	QCOMPARE(smoother.colorTemperature(3000), static_cast<std::uint16_t>(4500));

	// Reverse mid-fade: manual toggle OFF starting from 5500 back to 6500
	smoother.reset(false, false, 4500, 0);
	smoother.update(true, false, kTriggerManual, 4500, 0);
	QCOMPARE(smoother.colorTemperature(1000), static_cast<std::uint16_t>(5500));
	smoother.update(false, false, kTriggerManual, 4500, 1000);
	QCOMPARE(smoother.isEngaged(1000), true);
	QCOMPARE(smoother.colorTemperature(1000), static_cast<std::uint16_t>(5500));
	QCOMPARE(smoother.colorTemperature(2000), static_cast<std::uint16_t>(6000));
	QCOMPARE(smoother.colorTemperature(3000), static_cast<std::uint16_t>(6500));
	QCOMPARE(smoother.isEngaged(3000), false);

	// Scheduled/auto toggle ON: 120000 ms fade
	smoother.reset(false, false, 2500, 0);
	smoother.update(true, false, kTriggerAuto, 2500, 0);
	QCOMPARE(smoother.colorTemperature(60000), static_cast<std::uint16_t>(4500));
	QCOMPARE(smoother.colorTemperature(120000), static_cast<std::uint16_t>(2500));

	// Previewing snaps immediately even when Night Light is off
	smoother.reset(false, false, 4500, 0);
	smoother.update(false, true, kTriggerManual, 2737, 100);
	QCOMPARE(smoother.isEngaged(100), true);
	QCOMPARE(smoother.colorTemperature(100), static_cast<std::uint16_t>(2737));
	smoother.update(false, false, kTriggerManual, 2737, 200);
	QCOMPARE(smoother.colorTemperature(200), kMaxColorTemperature);
	QCOMPARE(smoother.isEngaged(200), false);

	// Active at 6500 K (0% strength) is not engaged
	smoother.reset(true, false, 6500, 0);
	QCOMPARE(smoother.isEngaged(0), false);
}
