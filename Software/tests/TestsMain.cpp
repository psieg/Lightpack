#include <QtTest>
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
