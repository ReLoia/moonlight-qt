#pragma once

#include "SDL_compat.h"

#include <QSet>
#include <QString>

// Values that can identify a physical gamepad, in order of preference.
struct GamepadIdentityValues {
    QString serial; // SDL serial number (provided by HIDAPI drivers; often the Bluetooth MAC)
    QString uniq;   // evdev uniq attribute (the Bluetooth MAC for xpadneo devices)
    QString path;   // device path (unique within this session only)
};

// Helpers to build a stable per-device identity key for a gamepad. Unlike the
// SDL GUID, the key can tell two controllers of the same model apart when the
// kernel reports identical fake VID/PID for all of them (which happens with
// Bluetooth Xbox controllers using the xpadneo driver on Linux).
namespace GamepadIdentity {

// Queries the identifying values of an opened joystick
GamepadIdentityValues query(SDL_Joystick* joystick);

// Builds the identity key from the given values, skipping candidates that are
// already claimed by another gamepad (usedKeys). Falls back to "guid:<guid>"
// when no unique value is available.
QString buildKey(const GamepadIdentityValues& values,
                 const QSet<QString>& usedKeys = QSet<QString>(),
                 const QString& guid = QString());

// Convenience variant of query() + buildKey() for a device index. The joystick
// is opened briefly and closed again. Callers that enumerate several devices
// should accumulate usedKeys across calls to guarantee unique keys.
QString keyForDeviceIndex(int deviceIndex,
                          const QSet<QString>& usedKeys = QSet<QString>());

} // namespace GamepadIdentity
