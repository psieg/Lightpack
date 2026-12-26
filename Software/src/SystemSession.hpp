//
//  SystemSession.hpp
//  Prismatik
//
//  Created by zomfg on 27/12/2018.
//
#pragma once
#ifndef SYSTEM_SESSION_HPP
#define SYSTEM_SESSION_HPP

#include <QMetaType>
#include "QObject"
#include "QAbstractNativeEventFilter"

namespace SystemSession {
    
    enum Status : int {
        Ending,
        EndingCancelled,
        Locking,
        Unlocking,
        Sleeping,
        Resuming,
        ResumingAutomatic,
        DisplayOn,
        DisplayOff,
        DisplayDimmed
    };
    
    class EventFilter :
    public QObject,
    public QAbstractNativeEventFilter
    {
        Q_OBJECT
    public:
        EventFilter() = default;
        virtual ~EventFilter() = default;
        
        static EventFilter* create();
        virtual bool isInitiallyLocked() const { return false; }

    signals:
        void sessionChangeDetected(Status status);
    };
}

Q_DECLARE_METATYPE(SystemSession::Status)

#endif /* SYSTEM_SESSION_HPP */
