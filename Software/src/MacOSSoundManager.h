//
//  MacOSSoundManager.h
//  Prismatik
//
//  Created by zomfg on 07/01/2019.
//

#pragma once

#include "SoundManagerBase.hpp"
#include "MacOSSoundManagerPolicy.hpp"

#include <cstdint>
#include <memory>
#include <objc/objc-runtime.h>
#ifdef __OBJC__
@class MacOSNativeSoundCapture;
#else
typedef struct objc_object MacOSNativeSoundCapture;
#endif

class MacOSSoundManager : public SoundManagerBase
{
	Q_OBJECT

public:
	explicit MacOSSoundManager(QObject *parent = 0);
	~MacOSSoundManager() override;
	void start(bool isEnabled) override;

	void onAudioFrameReady(uint64_t generation);
	void onCaptureRuntimeError(uint64_t generation);
	void onAuthorizationCompleted(bool granted);

protected:
	bool init() override;
	void populateDeviceList(QList<SoundManagerDeviceInfo>& devices, int& recommended) override;
	void updateFft() override;

private:
	bool m_isAuthorized{false};
	bool m_awaitingAuthorization{false};
	std::shared_ptr<MacOSSoundManagerPolicy::SharedCaptureState> m_sharedState;
	MacOSNativeSoundCapture* _capture{nullptr};
};
