#include "LightpackCommandLineParserTest.hpp"
#include "LightpackCommandLineParser.hpp"
#include "WizardWaitHelper.hpp"
#include <QtTest>
#include <cstdint>

LightpackCommandLineParserTest::LightpackCommandLineParserTest(QObject *parent)
	: QObject(parent)
{
}

void LightpackCommandLineParserTest::initTestCase() {}
void LightpackCommandLineParserTest::init() {}
void LightpackCommandLineParserTest::cleanup() {}

void LightpackCommandLineParserTest::testCase_parseVersion()
{
	LightpackCommandLineParser parser;
	const QStringList arguments = QStringList() << "app.binary" << "--version";

	QVERIFY(parser.parse(arguments));
	QVERIFY(parser.isSetVersion());

	const QStringList arguments2 = QStringList() << "app.binary" << "-v";
	QVERIFY(parser.parse(arguments2));
	QVERIFY(parser.isSetVersion());
}

void LightpackCommandLineParserTest::testCase_parseHelp()
{
	LightpackCommandLineParser parser;
	const QStringList arguments = QStringList() << "app.binary" << "--help";

	QVERIFY(parser.parse(arguments));
	QVERIFY(parser.isSetHelp());

	const QStringList arguments2 = QStringList() << "app.binary" << "-h";
	QVERIFY(parser.parse(arguments2));
	QVERIFY(parser.isSetHelp());
}

void LightpackCommandLineParserTest::testCase_parseWizard()
{
	LightpackCommandLineParser parser;
	const QStringList arguments = QStringList() << "app.binary" << "--wizard";

	QVERIFY(parser.parse(arguments));
	QVERIFY(parser.isSetWizard());
}

void LightpackCommandLineParserTest::testCase_parseBacklightOff()
{
	LightpackCommandLineParser parser;
	const QStringList arguments = QStringList() << "app.binary" << "--off";

	QVERIFY(parser.parse(arguments));
	QVERIFY(parser.isSetBacklightOff());
}

void LightpackCommandLineParserTest::testCase_parseBacklightOn()
{
	LightpackCommandLineParser parser;
	const QStringList arguments = QStringList() << "app.binary" << "--on";

	QVERIFY(parser.parse(arguments));
	QVERIFY(parser.isSetBacklightOn());
}

void LightpackCommandLineParserTest::testCase_parseBacklightOnAndOff()
{
	LightpackCommandLineParser parser;
	const QStringList arguments = QStringList() << "app.binary" << "--on" << "--off";

	QVERIFY(!parser.parse(arguments));
	QVERIFY(parser.isSetBacklightOn());
	QVERIFY(parser.isSetBacklightOff());
}

void LightpackCommandLineParserTest::testCase_parseDebuglevel()
{
	const QString levelNames[] = {
		QString("high"), QString("mid"), QString("low"), QString("zero")
	};
	const Debug::DebugLevels levelValues[] = {
		Debug::HighLevel, Debug::MidLevel, Debug::LowLevel, Debug::ZeroLevel
	};

	QCOMPARE(sizeof(levelNames)/sizeof(levelNames[0]), sizeof(levelValues)/sizeof(levelValues[0]));
	for (size_t i = 0; i < sizeof(levelNames)/sizeof(levelNames[0]); ++i)
	{
		LightpackCommandLineParser parser;
		QStringList arguments = QStringList() << "app.binary" << QString("--debug=") + levelNames[i];
		QVERIFY(parser.parse(arguments));
		QVERIFY(parser.isSetDebuglevel());
		QCOMPARE(parser.debugLevel(), levelValues[i]);
	}

	for (size_t i = 0; i < sizeof(levelNames)/sizeof(levelNames[0]); ++i)
	{
		LightpackCommandLineParser parser;
		QStringList arguments = QStringList() << "app.binary" << QString("--debug-") + levelNames[i];
		QVERIFY(parser.parse(arguments));
		QVERIFY(parser.isSetDebuglevel());
		QCOMPARE(parser.debugLevel(), levelValues[i]);
	}
}

namespace {

struct MockWaitResult {
	bool exited = false;
	int pollCount = 0;
	int sleepCount = 0;
	std::int64_t elapsedMs = 0;
	bool allSleepIntervalsMatched = true;
};

MockWaitResult runMockWait(
	int pollsBeforeExit,
	std::int64_t timeoutMs = WizardWaitHelper::kDefaultQuitTimeoutMs,
	std::int64_t pollIntervalMs = WizardWaitHelper::kDefaultPollIntervalMs)
{
	MockWaitResult result;
	result.exited = WizardWaitHelper::waitForInstanceQuit(
		[&result, pollsBeforeExit]() {
			++result.pollCount;
			return pollsBeforeExit < 0 || result.pollCount <= pollsBeforeExit;
		},
		[&result]() {
			return result.elapsedMs;
		},
		[&result, pollIntervalMs](std::int64_t ms) {
			if (ms != pollIntervalMs)
				result.allSleepIntervalsMatched = false;
			++result.sleepCount;
			result.elapsedMs += ms;
		},
		timeoutMs,
		pollIntervalMs);
	return result;
}

} // namespace

void LightpackCommandLineParserTest::testCase_wizardWaitImmediateExit()
{
	const MockWaitResult result = runMockWait(0);

	QVERIFY(result.exited);
	QCOMPARE(result.pollCount, 1);
	QCOMPARE(result.sleepCount, 0);
	QCOMPARE(result.elapsedMs, static_cast<std::int64_t>(0));
}

void LightpackCommandLineParserTest::testCase_wizardWaitExitAfterPolls()
{
	const MockWaitResult result = runMockWait(3);

	QVERIFY(result.exited);
	QVERIFY(result.allSleepIntervalsMatched);
	QCOMPARE(result.pollCount, 4);
	QCOMPARE(result.sleepCount, 3);
	QCOMPARE(result.elapsedMs, 3 * WizardWaitHelper::kDefaultPollIntervalMs);

	// Exiting during the final sleep interval at exact timeout boundary must still succeed
	const MockWaitResult boundaryResult = runMockWait(3, 600, 200);

	QVERIFY(boundaryResult.exited);
	QVERIFY(boundaryResult.allSleepIntervalsMatched);
	QCOMPARE(boundaryResult.pollCount, 4);
	QCOMPARE(boundaryResult.sleepCount, 3);
	QCOMPARE(boundaryResult.elapsedMs, static_cast<std::int64_t>(600));
}

void LightpackCommandLineParserTest::testCase_wizardWaitTimeout()
{
	constexpr int kExpectedSleeps = static_cast<int>(
		WizardWaitHelper::kDefaultQuitTimeoutMs / WizardWaitHelper::kDefaultPollIntervalMs);
	const MockWaitResult result = runMockWait(-1);

	QVERIFY(!result.exited);
	QVERIFY(result.allSleepIntervalsMatched);
	QCOMPARE(result.sleepCount, kExpectedSleeps);
	QCOMPARE(result.pollCount, kExpectedSleeps + 1);
	QCOMPARE(result.elapsedMs, WizardWaitHelper::kDefaultQuitTimeoutMs);

	// Zero timeout expires immediately without sleeping
	const MockWaitResult zeroTimeoutResult = runMockWait(-1, 0, WizardWaitHelper::kDefaultPollIntervalMs);

	QVERIFY(!zeroTimeoutResult.exited);
	QCOMPARE(zeroTimeoutResult.pollCount, 1);
	QCOMPARE(zeroTimeoutResult.sleepCount, 0);
	QCOMPARE(zeroTimeoutResult.elapsedMs, static_cast<std::int64_t>(0));
}
