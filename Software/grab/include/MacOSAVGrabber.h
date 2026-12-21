//
//  MacOSAVGrabber.h
//  grab
//
//  Created by zomfg on 18/12/2018.
//
#pragma once

#include "../common/defs.h"

#ifdef MAC_OS_AV_GRAB_SUPPORT

#include "MacOSGrabberBase.hpp"
#include "MacOSAVRecoveryPolicy.hpp"
#include <QMap>
#include <cstdint>
#include <vector>
// http://philjordan.eu/article/mixing-objective-c-c++-and-objective-c++
#include <objc/objc-runtime.h>
#ifdef __OBJC__
@class MacOSNativeAVCapture;
#else
typedef struct objc_object MacOSNativeAVCapture;
#endif

class MacOSAVGrabber : public MacOSGrabberBase
{
public:
	MacOSAVGrabber(QObject *parent, GrabberContext *context);
	~MacOSAVGrabber() override;

	const char * name() const override {
		static const char * static_grabber_name = "MacOSAVGrabber";
		return static_grabber_name;
	}

	void setGrabInterval(int msec) override;
	void startGrabbing() override;
	void stopGrabbing() override;
	void onSessionChange(SystemSession::Status change);
	void onDisplayChange();

	static std::uint64_t monotonicNowMs();

protected slots:
	QList<ScreenInfo> * screensWithWidgets(QList<ScreenInfo> * result, const QList<GrabWidget *> &grabWidgets) override;
	GrabResult grabScreens() override;
	bool reallocate(const QList<ScreenInfo> &grabScreens) override;
	GrabResult grabDisplay(const CGDirectDisplayID display, GrabbedScreen& screen) override;

protected:
	bool isReallocationNeeded(const QList<ScreenInfo> &grabScreens) const override;

private:
	void clearAllCaptures();
	void teardownCapture(CGDirectDisplayID display);
	bool createAndStartCapture(CGDirectDisplayID display);
	std::vector<MacOSAVRecovery::ExistingCaptureInfo> buildExistingCaptureInfos() const;

	QMap<CGDirectDisplayID, MacOSNativeAVCapture*> _captures;
	MacOSAVRecovery::RecoveryTracker _recoveryTracker;
	bool _grabbingActive{false};
	bool _buffersClearedInReallocate{false};
};

#endif /* MAC_OS_AV_GRAB_SUPPORT */
