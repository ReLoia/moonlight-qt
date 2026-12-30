#pragma once

#include <QFileInfo>
#include <QString>
#include <QStandardPaths>
#include <QStringList>
#include <QtGlobal>

#include <new>

#define THROW_BAD_ALLOC_IF_NULL(x) \
    if ((x) == nullptr) throw std::bad_alloc()

namespace WMUtils {
    bool isRunningX11();
    bool isRunningNvidiaProprietaryDriverX11();
    bool supportsDesktopGLWithEGL();
    bool isRunningWayland();
    bool isRunningWindowManager();
    bool isRunningDesktopEnvironment();
    bool hasDisplayUsableBounds();
    QString getDrmCardOverride();
    bool isGpuSlow();
}

namespace Utils {
    template <typename T>
    bool getEnvironmentVariableOverride(const char* name, T* value) {
        bool ok;
        *value = (T)qEnvironmentVariableIntValue(name, &ok);
        return ok;
    }

    // Locates an executable in PATH. Minimal environments (embedded devices,
    // restricted sessions, apps started with a stripped down environment)
    // often ship a PATH that does not contain the system tools we need, so
    // the standard system directories are checked as a fallback.
    inline QString findProgram(const QString& name) {
        const QString fromPath = QStandardPaths::findExecutable(name);
        if (!fromPath.isEmpty()) {
            return fromPath;
        }

        static const QStringList kFallbackDirs = { "/usr/bin", "/bin", "/usr/sbin", "/sbin" };
        for (const QString& dir : kFallbackDirs) {
            const QString candidate = dir + QLatin1Char('/') + name;
            const QFileInfo info(candidate);
            if (info.exists() && info.isFile() && info.isExecutable()) {
                return candidate;
            }
        }

        return QString();
    }
}
