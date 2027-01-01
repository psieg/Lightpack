#include <QtTest>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QThread>
#include <QTimer>
#include <cstdio>
#include "qtlocalpeer.h"
#include "WizardWaitHelper.hpp"
#include "LightpackApiTest.hpp"
#include "GrabCalculationTest.hpp"
#include "lightpackmathtest.hpp"
#include "AppVersionTest.hpp"
#ifdef Q_OS_WIN
#include "HooksTest.h"
#endif
#if !defined(Q_OS_WIN) && !defined(Q_OS_MACOS) && defined(PULSEAUDIO_SUPPORT)
#include "PulseAudioSoundManagerTest.hpp"
#endif
#include "LightpackCommandLineParserTest.hpp"
#include "SettingsMigrationTest.hpp"
#include "LedDeviceManagerTest.hpp"
#include "LedDeviceSerialTest.hpp"
#include "PluginHardeningTest.hpp"
#include "WindowsPowerThrottlingTest.hpp"
#include "SoundVisualizerTest.hpp"
#include "PrismatikFftTest.hpp"
#include "SessionStateTrackerTest.hpp"
#include "DDuplRecoveryTest.hpp"
#include "X11GrabberRecoveryTest.hpp"
#include "MacOSAVRecoveryTest.hpp"
#include "WinAPIRecoveryTest.hpp"
#include "GrabManagerRecoveryTest.hpp"
#include "HdrToneMappingTest.hpp"
#include "WinNightLightParserTest.hpp"
#include "WizardUiTest.hpp"
#include "debug.h"

#include <iostream>

using namespace std;

unsigned g_debugLevel = Debug::LowLevel;

int main(int argc, char *argv[])
{
	if (qgetenv("PRISMATIK_TEST_QTLOCALPEER_HELPER") == "send_and_takeover") {
		QCoreApplication helperApp(argc, argv);
		const QString appId = QString::fromUtf8(qgetenv("PRISMATIK_TEST_QTLOCALPEER_APPID"));
		if (appId.isEmpty())
			return 2;

		QtLocalPeer peer(nullptr, appId);
		if (!peer.isClient())
			return 10;
		if (!peer.sendMessage(QStringLiteral("quitForWizard"), 3000))
			return 11;

		QElapsedTimer waitTimer;
		waitTimer.start();
		const bool acquired = WizardWaitHelper::waitForInstanceQuit(
			[&peer]() { return peer.isClient(); },
			[&waitTimer]() { return waitTimer.elapsed(); },
			[](std::int64_t ms) {
				QThread::msleep(ms > 0 ? static_cast<unsigned long>(ms) : 0UL);
			},
			5000,
			10);
		if (!acquired)
			return 12;

		QString receivedMsg;
		QEventLoop loop;
		QObject::connect(&peer, &QtLocalPeer::messageReceived, &loop,
			[&receivedMsg, &loop](const QString &msg) {
				receivedMsg = msg;
				loop.quit();
			});
		QTimer::singleShot(5000, &loop, &QEventLoop::quit);
		std::fputs("READY\n", stdout);
		std::fflush(stdout);
		loop.exec();
		return (receivedMsg == QStringLiteral("ping")) ? 0 : 13;
	}

#ifdef QTEST_DISABLE_KEYPAD_NAVIGATION
	QTEST_DISABLE_KEYPAD_NAVIGATION
#endif
	QApplication app(argc, argv);

	QList<QObject *> tests;
	QStringList summary;

	tests.append(new GrabCalculationTest());
	tests.append(new SettingsMigrationTest());

#ifdef Q_OS_WIN
	tests.append(new HooksTest());
#endif

	tests.append(new LightpackMathTest());
	tests.append(new LightpackApiTest());
	tests.append(new AppVersionTest());
	tests.append(new LightpackCommandLineParserTest());
	tests.append(new LedDeviceManagerTest());
	tests.append(new LedDeviceSerialTest());
	tests.append(new PluginHardeningTest());
	tests.append(new WindowsPowerThrottlingTest());
	tests.append(new SoundVisualizerTest());
	tests.append(new PrismatikFftTest());
	tests.append(new SessionStateTrackerTest());
	tests.append(new DDuplRecoveryTest());
	tests.append(new X11GrabberRecoveryTest());
	tests.append(new MacOSAVRecoveryTest());
	tests.append(new WinAPIRecoveryTest());
	tests.append(new GrabManagerRecoveryTest());
	tests.append(new HdrToneMappingTest());
	tests.append(new WinNightLightParserTest());
	tests.append(new WizardUiTest());
#if !defined(Q_OS_WIN) && !defined(Q_OS_MACOS) && defined(PULSEAUDIO_SUPPORT)
	tests.append(new PulseAudioSoundManagerTest());
#endif

	int exitCode = 0;
	for(int i=0; i < tests.size(); i++) {
		if (QTest::qExec(tests[i], argc, argv)) {
			summary << QString(tests[i]->metaObject()->className()).append("\tFAILED");
			exitCode = 1;
		} else {
			summary << QString(tests[i]->metaObject()->className()).append("\tPASSED");
		}
		delete tests[i];
	}

	for (int i = 0; i < summary.size(); ++i)
		cout << endl << summary.at(i).toLocal8Bit().constData() << endl;

	return exitCode;
}
