#include "gamepadidentity.h"

#include <QtGlobal>

#if defined(Q_OS_LINUX)
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/input.h>
#include <QFile>
#endif

// Reads the evdev "uniq" attribute for the given device node (/dev/input/eventN).
// For Bluetooth devices (notably Xbox controllers using the xpadneo driver),
// this is the Bluetooth MAC address of the pad: a value that identifies the
// physical device even though the kernel presents every controller with the
// same fake VID/PID, causing SDL to build identical GUIDs for all of them.
static QString readGamepadUniq(const char* path)
{
#if defined(Q_OS_LINUX)
    if (path == nullptr || !QString::fromLatin1(path).startsWith("/dev/input/")) {
        return QString();
    }

    // Prefer the EVIOCGUNIQ ioctl on the event node
    int fd = ::open(path, O_RDONLY | O_NONBLOCK);
    if (fd >= 0) {
        char uniq[256] = {};
        if (::ioctl(fd, EVIOCGUNIQ(sizeof(uniq)), uniq) >= 0 && uniq[0] != '\0') {
            ::close(fd);
            return QString::fromLatin1(uniq);
        }
        ::close(fd);
    }

    // Fall back to the sysfs uniq attribute of the same device
    QString name = QString::fromLatin1(path).section('/', -1);
    QFile file("/sys/class/input/" + name + "/device/uniq");
    if (file.open(QIODevice::ReadOnly)) {
        QString uniq = QString::fromLatin1(file.readAll()).trimmed();
        if (!uniq.isEmpty()) {
            return uniq;
        }
    }
#else
    Q_UNUSED(path);
#endif

    return QString();
}

GamepadIdentityValues GamepadIdentity::query(SDL_Joystick* joystick)
{
    GamepadIdentityValues values;

#if SDL_VERSION_ATLEAST(2, 0, 14)
    const char* serialStr = SDL_JoystickGetSerial(joystick);
    if (serialStr != nullptr && serialStr[0] != '\0') {
        values.serial = QString::fromLatin1(serialStr);
    }
#endif

#if SDL_VERSION_ATLEAST(2, 28, 0)
    const char* pathStr = SDL_JoystickPath(joystick);
    if (pathStr != nullptr && pathStr[0] != '\0') {
        values.path = QString::fromLatin1(pathStr);
    }
#endif

    values.uniq = readGamepadUniq(values.path.isEmpty() ?
                                      nullptr : values.path.toLatin1().constData());
    return values;
}

QString GamepadIdentity::buildKey(const GamepadIdentityValues& values,
                                  const QSet<QString>& usedKeys,
                                  const QString& guid)
{
    QStringList candidates;
    if (!values.serial.isEmpty()) {
        candidates.append("serial:" + values.serial);
    }
    if (!values.uniq.isEmpty()) {
        candidates.append("uniq:" + values.uniq);
    }
    if (!values.path.isEmpty()) {
        candidates.append("path:" + values.path);
    }

    for (int i = 0; i < candidates.count(); i++) {
        if (!usedKeys.contains(candidates[i])) {
            return candidates[i];
        }
    }

    // No unique value available (or every candidate was already claimed by
    // another gamepad). Fall back to GUID-based identity.
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                "No unique identifier available for gamepad; using GUID-based identity");
    return "guid:" + guid;
}

QString GamepadIdentity::keyForDeviceIndex(int deviceIndex,
                                           const QSet<QString>& usedKeys)
{
    char guidStr[33];
    SDL_JoystickGetGUIDString(SDL_JoystickGetDeviceGUID(deviceIndex),
                              guidStr, sizeof(guidStr));
    QString guid = QString::fromLatin1(guidStr);

    SDL_Joystick* joystick = SDL_JoystickOpen(deviceIndex);
    if (joystick == nullptr) {
        return "guid:" + guid;
    }

    QString key = buildKey(query(joystick), usedKeys, guid);
    SDL_JoystickClose(joystick);
    return key;
}
