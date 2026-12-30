#pragma once

#include <QSettings>

namespace PlayTime {
inline QString key(const QString& hostId, int appId)
{
    return QStringLiteral("playTimeMs/%1/%2").arg(hostId).arg(appId);
}

inline qint64 milliseconds(const QString& hostId, int appId)
{
    return QSettings().value(key(hostId, appId), 0).toLongLong();
}

inline void record(const QString& hostId, int appId, qint64 duration)
{
    if (!hostId.isEmpty() && appId > 0 && duration > 0) {
        QSettings().setValue(key(hostId, appId), milliseconds(hostId, appId) + duration);
    }
}
}
