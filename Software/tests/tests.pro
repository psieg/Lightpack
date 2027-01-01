#-------------------------------------------------
#
# Project created by QtCreator 2011-09-09T12:09:24
#
#-------------------------------------------------

QT         += widgets network testlib serialport

TARGET      = LightpackTests
DESTDIR     = bin

CONFIG     += console c++17
CONFIG     -= app_bundle

include(../build-config.prf)

CONFIG(clang) {
    QMAKE_CXXFLAGS += -stdlib=libc++
    LIBS += -stdlib=libc++
}

# Enable Qt and C++ stdlib runtime assertions in test builds (including Release builds)
DEFINES += QT_FORCE_ASSERTS
unix:!macx {
    !CONFIG(clang) {
        DEFINES += _GLIBCXX_ASSERTIONS
    }
    QMAKE_CXXFLAGS += -fno-omit-frame-pointer
}
macx {
    DEFINES += _LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_EXTENSIVE
    QMAKE_CXXFLAGS += -fno-omit-frame-pointer
}

# QMake and GCC produce a lot of stuff
OBJECTS_DIR = stuff
MOC_DIR     = stuff
UI_DIR      = stuff
RCC_DIR     = stuff


DEFINES += SRCDIR=\\\"$$PWD/\\\"

LIBS += -L../lib -lgrab -lprismatik-math
CONFIG(msvc) {
    PRE_TARGETDEPS += ../lib/prismatik-math.lib ../lib/grab.lib
} else {
    PRE_TARGETDEPS += ../lib/libprismatik-math.a ../lib/libgrab.a
}

win32 {
    CONFIG(msvc):DEFINES += _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE
    LIBS += -ladvapi32 -lsetupapi -luser32 -lgdi32 -lshlwapi
}

INCLUDEPATH += . \
               ../src \
               ../src/qtsingleapplication/src \
               ../src/wizard \
               ../src/hidapi \
               ../alienfx \
               ../hooks \
               ../grab/include \
               ../math/include \
               ..


HEADERS += \
    ../common/defs.h \
    ../src/enums.hpp \
    ../src/ApiServerSetColorTask.hpp \
    ../src/ApiServer.hpp \
    ../src/debug.h \
    ../src/Settings.hpp \
    ../src/Plugin.hpp \
    ../src/LightpackPluginInterface.hpp \
    ../src/LightpackCommandLineParser.hpp \
    ../src/WizardWaitHelper.hpp \
    ../src/qtsingleapplication/src/qtlocalpeer.h \
    ../src/qtsingleapplication/src/qtlockedfile.h \
    ../grab/include/calculations.hpp \
    ../grab/include/DDuplRecoveryPolicy.hpp \
    ../grab/include/X11RecoveryPolicy.hpp \
    ../grab/include/MacOSAVRecoveryPolicy.hpp \
    ../grab/include/WinAPIRecoveryPolicy.hpp \
    ../grab/include/D3D10GrabberPolicy.hpp \
    ../grab/include/HdrToneMapping.hpp \
    ../grab/include/WinNightLightParser.hpp \
    ../math/include/PrismatikMath.hpp \
    SettingsWindowMockup.hpp \
    GrabCalculationTest.hpp \
    LightpackApiTest.hpp \
    lightpackmathtest.hpp \
    AppVersionTest.hpp \
    ../src/UpdatesProcessor.hpp \
    ../src/AbstractLedDevice.hpp \
    ../src/AbstractLedDeviceSerial.hpp \
    ../src/AbstractLedDeviceUdp.hpp \
    ../src/LedDeviceLightpack.hpp \
    ../src/LedDeviceAdalight.hpp \
    ../src/LedDeviceArdulight.hpp \
    ../src/LedDeviceDrgb.hpp \
    ../src/LedDeviceDnrgb.hpp \
    ../src/LedDeviceWarls.hpp \
    ../src/LedDeviceVirtual.hpp \
    ../src/LedDeviceManager.hpp \
    ../src/SystemSession.hpp \
    ../src/SessionStateTracker.hpp \
    ../src/GrabManagerPolicy.hpp \
    ../src/GrabWidget.hpp \
    ../src/GrabConfigWidget.hpp \
    ../src/wizard/SettingsAwareTrait.hpp \
    ../src/wizard/WizardThemeHelper.hpp \
    ../src/wizard/Wizard.hpp \
    ../src/wizard/WizardPageUsingDevice.hpp \
    ../src/wizard/MonitorIdForm.hpp \
    ../src/wizard/AreaDistributor.hpp \
    ../src/wizard/CustomDistributor.hpp \
    ../src/wizard/LightpackDiscoveryPage.hpp \
    ../src/wizard/SelectDevicePage.hpp \
    ../src/wizard/ConfigureDevicePage.hpp \
    ../src/wizard/ConfigureUdpDevicePage.hpp \
    ../src/wizard/ConfigureDevicePowerPage.hpp \
    ../src/wizard/SelectProfilePage.hpp \
    ../src/wizard/ZonePlacementPage.hpp \
    ../src/wizard/GlobalColorCoefPage.hpp \
    ../src/TimeEvaluations.hpp \
    ../src/WindowsPowerThrottling.hpp \
    ../src/SoundVisualizer.hpp \
    ../src/LiquidColorGenerator.hpp \
    ../src/WindowsSoundManagerPolicy.hpp \
    ../src/MacOSSoundManagerPolicy.hpp \
    ../math/include/PrismatikFft.hpp \
    LightpackCommandLineParserTest.hpp \
    SettingsMigrationTest.hpp \
    LedDeviceManagerTest.hpp \
    LedDeviceSerialTest.hpp \
    PluginHardeningTest.hpp \
    WindowsPowerThrottlingTest.hpp \
    SoundVisualizerTest.hpp \
    PrismatikFftTest.hpp \
    SessionStateTrackerTest.hpp \
    DDuplRecoveryTest.hpp \
    X11GrabberRecoveryTest.hpp \
    MacOSAVRecoveryTest.hpp \
    WinAPIRecoveryTest.hpp \
    GrabManagerRecoveryTest.hpp \
    HdrToneMappingTest.hpp \
    WinNightLightParserTest.hpp \
    WizardUiTest.hpp

SOURCES += \
    ../src/ApiServerSetColorTask.cpp \
    ../src/ApiServer.cpp \
    ../src/Settings.cpp \
    ../src/Plugin.cpp \
    ../src/LightpackPluginInterface.cpp \
    ../src/LightpackCommandLineParser.cpp \
    ../src/qtsingleapplication/src/qtlocalpeer.cpp \
    ../src/AbstractLedDevice.cpp \
    ../src/AbstractLedDeviceSerial.cpp \
    ../src/AbstractLedDeviceUdp.cpp \
    ../src/LedDeviceLightpack.cpp \
    ../src/LedDeviceAdalight.cpp \
    ../src/LedDeviceArdulight.cpp \
    ../src/LedDeviceDrgb.cpp \
    ../src/LedDeviceDnrgb.cpp \
    ../src/LedDeviceWarls.cpp \
    ../src/LedDeviceVirtual.cpp \
    ../src/LedDeviceManager.cpp \
    ../src/GrabWidget.cpp \
    ../src/GrabConfigWidget.cpp \
    ../src/wizard/Wizard.cpp \
    ../src/wizard/WizardPageUsingDevice.cpp \
    ../src/wizard/MonitorIdForm.cpp \
    ../src/wizard/CustomDistributor.cpp \
    ../src/wizard/LightpackDiscoveryPage.cpp \
    ../src/wizard/SelectDevicePage.cpp \
    ../src/wizard/ConfigureDevicePage.cpp \
    ../src/wizard/ConfigureUdpDevicePage.cpp \
    ../src/wizard/ConfigureDevicePowerPage.cpp \
    ../src/wizard/SelectProfilePage.cpp \
    ../src/wizard/ZonePlacementPage.cpp \
    ../src/wizard/GlobalColorCoefPage.cpp \
    ../src/TimeEvaluations.cpp \
    ../src/SoundVisualizer.cpp \
    ../src/LiquidColorGenerator.cpp \
    LightpackApiTest.cpp \
    SettingsWindowMockup.cpp \
    GrabCalculationTest.cpp \
    lightpackmathtest.cpp \
    TestsMain.cpp \
    AppVersionTest.cpp \
    ../src/UpdatesProcessor.cpp \
    LightpackCommandLineParserTest.cpp \
    SettingsMigrationTest.cpp \
    LedDeviceManagerTest.cpp \
    LedDeviceSerialTest.cpp \
    WindowsPowerThrottlingTest.cpp \
    SoundVisualizerTest.cpp \
    PrismatikFftTest.cpp \
    SessionStateTrackerTest.cpp \
    DDuplRecoveryTest.cpp \
    X11GrabberRecoveryTest.cpp \
    MacOSAVRecoveryTest.cpp \
    WinAPIRecoveryTest.cpp \
    GrabManagerRecoveryTest.cpp \
    HdrToneMappingTest.cpp \
    WinNightLightParserTest.cpp \
    WizardUiTest.cpp

FORMS += \
    ../src/GrabWidget.ui \
    ../src/GrabConfigWidget.ui \
    ../src/wizard/Wizard.ui \
    ../src/wizard/MonitorIdForm.ui \
    ../src/wizard/LightpackDiscoveryPage.ui \
    ../src/wizard/SelectDevicePage.ui \
    ../src/wizard/ConfigureDevicePage.ui \
    ../src/wizard/ConfigureUdpDevicePage.ui \
    ../src/wizard/ConfigureDevicePowerPage.ui \
    ../src/wizard/SelectProfilePage.ui \
    ../src/wizard/ZonePlacementPage.ui \
    ../src/wizard/GlobalColorCoefPage.ui

RESOURCES += WizardTestResources.qrc

win32{
    HEADERS += \
        ../src/LedDeviceAlienFx.hpp \
        HooksTest.h \
        ../hooks/ProxyFuncJmp.hpp \
        ../hooks/ProxyFunc.hpp \
        ../hooks/hooksutils.h \
        ../hooks/ProxyFuncVFTable.hpp \
        ../hooks/Logger.hpp

    SOURCES += \
        ../src/LedDeviceAlienFx.cpp \
        ../src/hidapi/windows/hid.c \
        HooksTest.cpp \
        ../hooks/ProxyFuncJmp.cpp \
        ../hooks/hooksutils.cpp \
        ../hooks/ProxyFuncVFTable.cpp \
        ../hooks/Logger.cpp

    contains(DEFINES, BASS_SOUND_SUPPORT) {
        DEFINES += WASAPI_SOUND_SUPPORT
    }
    contains(DEFINES, WASAPI_SOUND_SUPPORT) {
        DEFINES += SOUNDVIZ_SUPPORT
        LIBS    += -lole32
        HEADERS += \
            ../src/SoundManagerBase.hpp \
            ../src/WindowsSoundManager.hpp
        SOURCES += \
            ../src/SoundManagerBase.cpp \
            ../src/WindowsSoundManager.cpp
    }
}

unix:!macx {
    PKGCONFIG_BIN = $$system(which pkg-config)
    isEmpty(PKGCONFIG_BIN) {
        error("pkg-config not found")
    }
    CONFIG    += link_pkgconfig
    PKGCONFIG += libusb-1.0
    SOURCES   += ../src/hidapi/linux/hid-libusb.c

    include(../grab/configure-grabbers.prf)
    DEFINES   += $${SUPPORTED_GRABBERS}
    contains(DEFINES, X11_GRAB_SUPPORT) {
        INCLUDEPATH    += ./stuff
        LIBS           += -lXext -lX11
    }
}

unix:!macx:contains(DEFINES, PULSEAUDIO_SUPPORT) {
    DEFINES   += SOUNDVIZ_SUPPORT
    INCLUDEPATH += $${PULSEAUDIO_INC_DIR} \
                   $${FFTW3_INC_DIR}
    defined(PULSEAUDIO_LIB_DIR, var):!isEmpty(PULSEAUDIO_LIB_DIR) {
        LIBS += -L$${PULSEAUDIO_LIB_DIR}
    }
    defined(FFTW3_LIB_DIR, var):!isEmpty(FFTW3_LIB_DIR) {
        LIBS += -L$${FFTW3_LIB_DIR}
    }
    packagesExist(libpulse fftw3f) {
        CONFIG    += link_pkgconfig
        PKGCONFIG += libpulse fftw3f
    } else {
        LIBS += -lpulse -lfftw3f
    }
    HEADERS += \
        ../src/SoundManagerBase.hpp \
        ../src/PulseAudioSoundManager.hpp \
        PulseAudioSoundManagerTest.hpp
    SOURCES += \
        ../src/SoundManagerBase.cpp \
        ../src/PulseAudioSoundManager.cpp \
        PulseAudioSoundManagerTest.cpp
}

macx {
    # AGL.framework was removed in Xcode 26 / macOS 26 SDK (QTBUG-137687)
    QMAKE_LIBS_OPENGL = -framework OpenGL
    LIBS    += -framework IOKit -framework CoreFoundation
    SOURCES += ../src/hidapi/mac/hid.c
}
