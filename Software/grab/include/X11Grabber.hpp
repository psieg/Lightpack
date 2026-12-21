/*
 * X11Grabber.hpp
 *
 *  Created on: 25.06.11
 *     Project: Lightpack
 *
 *  Copyright (c) 2011 Andrey Isupov, Timur Sattarov, Mike Shatohin
 *
 *  Lightpack a USB content-driving ambient lighting system
 *
 *  Lightpack is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  Lightpack is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 */

#pragma once

#include "GrabberBase.hpp"
#include "../src/enums.hpp"

#ifdef X11_GRAB_SUPPORT

#include "X11RecoveryPolicy.hpp"
#include <QElapsedTimer>
#include <QScopedPointer>
#include <cstdint>
#include "../src/debug.h"

struct X11GrabberData;
struct _XDisplay;

using namespace Grab;

class X11Grabber : public GrabberBase
{
public:
    X11Grabber(QObject *parent, GrabberContext *context);
    ~X11Grabber() override;

    const char * name() const override {
        static const char * static_grabber_name = "X11Grabber";
        return static_grabber_name;
    }

    void startGrabbing() override;
    void stopGrabbing() override;
    void onDisplayChange();

protected:
    GrabResult grabScreens() override;
    bool reallocate(const QList<ScreenInfo> &screens) override;
    QList<ScreenInfo> * screensWithWidgets(QList<ScreenInfo> *result, const QList<GrabWidget *> &grabWidgets) override;
    bool isReallocationNeeded(const QList<ScreenInfo> &grabScreens) const override;

private:
    bool ensureDisplay();
    void closeDisplay();
    void freeScreens();
    void destroyScreenData(X11GrabberData *data);
    std::uint64_t currentTimeMs() const;

private:
    _XDisplay *_display;
    QElapsedTimer _clock;
    X11Recovery::RetryBackoff _displayBackoff;
    X11Recovery::RetryBackoff _reallocBackoff;
    std::uint32_t _consecutiveGrabFailures;
    bool _loggedDisplayOpenError;
    bool _loggedShmUnsupported;
    bool _loggedScreenQueryError;
};
#endif // X11_GRAB_SUPPORT
