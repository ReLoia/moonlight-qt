#include "systemproperties.h"
#include "utils.h"

#include <QGuiApplication>
#include <QLibraryInfo>
#include <QProcess>
#include <QTimer>
#include <QSysInfo>
#include <QThread>

#include "streaming/session.h"
#include "streaming/streamutils.h"

#ifdef Q_OS_WIN32
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#endif

class SystemPropertyQueryThread : public QThread
{
public:
    SystemPropertyQueryThread(SDL_Window* testWindow, QObject* parent)
        : QThread(parent), m_TestWindow(testWindow)
    {
        setObjectName("System Properties Async Query Thread");
    }

    bool hasHardwareAcceleration = true;
    bool rendererAlwaysFullScreen = false;
    bool supportsHdr = true;
    QSize maximumResolution = QSize(0, 0);

private:
    void run() override
    {
        Session::getDecoderInfo(m_TestWindow, hasHardwareAcceleration, rendererAlwaysFullScreen, supportsHdr, maximumResolution);
    }

private:
    SDL_Window* m_TestWindow;
};

SystemProperties::SystemProperties()
{
    versionString = QString(VERSION_STR);
    hasDesktopEnvironment = WMUtils::isRunningDesktopEnvironment();
    isRunningWayland = WMUtils::isRunningWayland();
    isRunningXWayland = isRunningWayland && QGuiApplication::platformName() == "xcb";
    usesMaterial3Theme = QLibraryInfo::version() >= QVersionNumber(6, 5, 0);

#ifdef Q_OS_DARWIN
    isDarwin = true;
#else
    isDarwin = false;
#endif

    QString nativeArch = QSysInfo::currentCpuArchitecture();

#ifdef Q_OS_WIN32
    {
        USHORT processArch, machineArch;

        // Use IsWow64Process2() because it doesn't lie on ARM64
        if (IsWow64Process2(GetCurrentProcess(), &processArch, &machineArch)) {
            switch (machineArch) {
            case IMAGE_FILE_MACHINE_I386:
                nativeArch = "i386";
                break;
            case IMAGE_FILE_MACHINE_AMD64:
                nativeArch = "x86_64";
                break;
            case IMAGE_FILE_MACHINE_ARM64:
                nativeArch = "arm64";
                break;
            }
        }

        isWow64 = nativeArch != QSysInfo::buildCpuArchitecture();
    }
#else
    isWow64 = false;
#endif

    if (nativeArch == "i386") {
        friendlyNativeArchName = "x86";
    }
    else if (nativeArch == "x86_64") {
        friendlyNativeArchName = "x64";
    }
    else {
        friendlyNativeArchName = nativeArch.toUpper();
    }

    // Assume we can probably launch a browser if we're in a GUI environment
    hasBrowser = hasDesktopEnvironment;

#ifdef HAVE_DISCORD
    hasDiscordIntegration = true;
#else
    hasDiscordIntegration = false;
#endif

    // These will be queried asynchronously to avoid blocking the UI
    hasHardwareAcceleration = true;
    rendererAlwaysFullScreen = false;
    supportsHdr = true;
    maximumResolution = QSize(0, 0);
}

SystemProperties::~SystemProperties()
{
    if (systemPropertyQueryThread) {
        systemPropertyQueryThread->wait();
    }

    if (testWindow) {
        SDL_DestroyWindow(testWindow);
        testWindow = nullptr;
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }
}

void SystemProperties::updateDecoderProperties()
{
    if (!testWindow) {
        // Already applied
        return;
    }

    systemPropertyQueryThread->wait();

    SDL_DestroyWindow(testWindow);
    testWindow = nullptr;
    SDL_QuitSubSystem(SDL_INIT_VIDEO);

    if (systemPropertyQueryThread->hasHardwareAcceleration != this->hasHardwareAcceleration) {
        this->hasHardwareAcceleration = systemPropertyQueryThread->hasHardwareAcceleration;
        emit hasHardwareAccelerationChanged();
    }

    if (systemPropertyQueryThread->rendererAlwaysFullScreen != this->rendererAlwaysFullScreen) {
        this->rendererAlwaysFullScreen = systemPropertyQueryThread->rendererAlwaysFullScreen;
        emit rendererAlwaysFullScreenChanged();
    }

    if (systemPropertyQueryThread->maximumResolution != this->maximumResolution) {
        this->maximumResolution = systemPropertyQueryThread->maximumResolution;
        emit maximumResolutionChanged();
    }

    if (systemPropertyQueryThread->supportsHdr != this->supportsHdr) {
        this->supportsHdr = systemPropertyQueryThread->supportsHdr;
        emit supportsHdrChanged();
    }
}

QRect SystemProperties::getNativeResolution(int displayIndex)
{
    // Returns default constructed QRect if out of bounds
    return monitorNativeResolutions.value(displayIndex);
}

QRect SystemProperties::getSafeAreaResolution(int displayIndex)
{
    // Returns default constructed QRect if out of bounds
    return monitorSafeAreaResolutions.value(displayIndex);
}

int SystemProperties::getRefreshRate(int displayIndex)
{
    // Returns 0 if out of bounds
    return monitorRefreshRates.value(displayIndex);
}

void SystemProperties::startAsyncLoad()
{
    if (systemPropertyQueryThread) {
        // Already started/completed
        return;
    }

    // This isn't actually asynchronous (due to the need to synchronize with
    // SdlGamepadKeyNavigation), but we don't query it in the constructor
    // because it's expensive.
    unmappedGamepads = SdlInputHandler::getUnmappedGamepads();
    if (!unmappedGamepads.isEmpty()) {
        emit unmappedGamepadsChanged();
    }

    // We initialize the video subsystem and test window on the main thread
    // because some platforms (macOS) do not support window creation on
    // non-main threads.
    if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "SDL_InitSubSystem(SDL_INIT_VIDEO) failed: %s",
                     SDL_GetError());
        return;
    }

    testWindow = StreamUtils::createTestWindow();
    if (!testWindow) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "Failed to create window for hardware decode test: %s",
                     SDL_GetError());
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        return;
    }

    // Update display related attributes (max FPS, native resolution, etc).
    //
    // NB: SDL3 will forcefully refresh displays when a window is created,
    // so we place this after the window creation to ensure we don't pay
    // the penalty for mode enumeration twice.
    refreshDisplays();

    systemPropertyQueryThread = new SystemPropertyQueryThread(testWindow, this);
    connect(systemPropertyQueryThread, &QThread::finished,
            this, &SystemProperties::updateDecoderProperties,
            Qt::QueuedConnection);
    systemPropertyQueryThread->start();
}

void SystemProperties::waitForAsyncLoad()
{
    if (systemPropertyQueryThread) {
        updateDecoderProperties();
    }
}

void SystemProperties::powerOff()
{
    startPowerAction(false);
}

void SystemProperties::reboot()
{
    startPowerAction(true);
}

// Some attempts (systemctl with a polkit agent running) only complete once
// the user has answered an authentication prompt, so an attempt is allowed to
// take long enough for a password to be typed before it is abandoned.
static const int kPowerActionStepTimeoutMs = 60 * 1000;

QString SystemProperties::findPowerProgram(const QString& name)
{
    return Utils::findProgram(name);
}

void SystemProperties::startPowerAction(bool reboot)
{
    if (powerActionRunning) {
        // Already in flight (the button can be pressed again before the
        // first attempt has finished)
        return;
    }

    powerActionRunning = true;
    powerActionStep = 0;
    powerActionError.clear();
    powerActionSteps.clear();

#ifdef Q_OS_WIN32
    const QString winShutdown = findPowerProgram("shutdown");
    if (winShutdown.isEmpty()) {
        powerActionError += tr("shutdown.exe could not be found.") + QLatin1Char('\n');
    }
    else {
        powerActionSteps.append(QStringList() << winShutdown << (reboot ? QStringLiteral("/r") : QStringLiteral("/s"))
                                              << QStringLiteral("/t") << QStringLiteral("0"));
    }
#elif defined(Q_OS_DARWIN)
    const QString osascript = findPowerProgram("osascript");
    if (osascript.isEmpty()) {
        powerActionError += tr("osascript could not be found.") + QLatin1Char('\n');
    }
    else {
        powerActionSteps.append(QStringList() << osascript << QStringLiteral("-e")
                                              << QString("tell app \"System Events\" to %1")
                                                     .arg(reboot ? QStringLiteral("restart") : QStringLiteral("shut down")));
    }
#else
    const QString systemctl = findPowerProgram("systemctl");
    const QString shutdown = findPowerProgram("shutdown");
    const QString pkexec = findPowerProgram("pkexec");

    if (systemctl.isEmpty()) {
        powerActionError += tr("systemctl could not be found.") + QLatin1Char('\n');
    }
    if (shutdown.isEmpty()) {
        powerActionError += tr("shutdown could not be found.") + QLatin1Char('\n');
    }

    // 1. Ask systemd from the session. This works without extra privileges
    //    when a polkit agent is running; without one it fails immediately
    //    with "Interactive authentication required." and we fall through.
    if (!systemctl.isEmpty()) {
        powerActionSteps.append(QStringList() << systemctl
                                              << (reboot ? QStringLiteral("reboot") : QStringLiteral("poweroff"))
                                              << QStringLiteral("--no-block"));
    }

    // 2. The traditional shutdown command, for systems where logind allows
    //    it without authentication (or where we happen to have privileges).
    if (!shutdown.isEmpty()) {
        powerActionSteps.append(QStringList() << shutdown
                                              << (reboot ? QStringLiteral("-r") : QStringLiteral("-h"))
                                              << QStringLiteral("now"));
    }

    // 3. pkexec asks for a password with a graphical prompt. This is the
    //    attempt that makes the buttons work on machines where the session
    //    itself is not allowed to power the system off.
    if (!pkexec.isEmpty() && !systemctl.isEmpty()) {
        powerActionSteps.append(QStringList() << pkexec << systemctl
                                              << (reboot ? QStringLiteral("reboot") : QStringLiteral("poweroff")));
    }

    // 4. Same, for systems that only ship the shutdown command.
    if (!pkexec.isEmpty() && !shutdown.isEmpty()) {
        powerActionSteps.append(QStringList() << pkexec << shutdown
                                              << (reboot ? QStringLiteral("-r") : QStringLiteral("-h"))
                                              << QStringLiteral("now"));
    }
#endif

    if (powerActionSteps.isEmpty()) {
        finishPowerAction(false, powerActionError.isEmpty() ?
                             tr("No program capable of powering off this system was found.") :
                             powerActionError);
        return;
    }

    runNextPowerStep();
}

void SystemProperties::runNextPowerStep()
{
    if (powerActionStep >= powerActionSteps.size()) {
        finishPowerAction(false, powerActionError);
        return;
    }

    const QStringList step = powerActionSteps.at(powerActionStep);
    powerActionStep++;

    const QString stepText = step.join(QLatin1Char(' '));

    if (powerActionProcess) {
        powerActionProcess->disconnect(this);
        powerActionProcess->deleteLater();
        powerActionProcess = nullptr;
    }

    if (!powerActionTimeout) {
        powerActionTimeout = new QTimer(this);
        powerActionTimeout->setSingleShot(true);
    }

    auto* process = new QProcess(this);
    powerActionProcess = process;
    process->setProcessChannelMode(QProcess::MergedChannels);
    process->start(step.first(), step.mid(1));

    // Completes the attempt currently running: either it was accepted by the
    // system, or its failure is recorded and the next candidate is tried.
    auto advance = [this, process, stepText](bool succeeded, const QString& failure) {
        if (process != powerActionProcess) {
            return; // Already handled by another signal or by the timeout
        }
        powerActionProcess = nullptr;
        powerActionTimeout->stop();
        powerActionTimeout->disconnect(this);
        process->deleteLater();

        if (succeeded) {
            finishPowerAction(true, QString());
            return;
        }

        powerActionError += stepText + QLatin1String(": ") + failure + QLatin1Char('\n');
        runNextPowerStep();
    };

    connect(process, &QProcess::finished, this,
            [advance, process](int exitCode, QProcess::ExitStatus status) {
                const QString output = QString::fromLocal8Bit(process->readAll()).trimmed();
                if (status == QProcess::NormalExit && exitCode == 0) {
                    advance(true, QString());
                }
                else if (output.isEmpty()) {
                    advance(false, tr("the command failed with exit code %1").arg(exitCode));
                }
                else {
                    advance(false, output);
                }
            });

    connect(process, &QProcess::errorOccurred, this,
            [advance, process](QProcess::ProcessError error) {
                if (error == QProcess::FailedToStart) {
                    advance(false, process->errorString());
                }
                // Crashes and early exits are also reported through
                // finished(); advance() ignores the duplicate notification.
            });

    powerActionTimeout->disconnect(this);
    connect(powerActionTimeout, &QTimer::timeout, this,
            [this, process, stepText]() {
                if (process != powerActionProcess) {
                    return;
                }
                powerActionProcess = nullptr;
                process->disconnect(this);
                process->kill();
                process->deleteLater();

                powerActionError += stepText + QLatin1String(": ") +
                        tr("no response, the attempt was abandoned") + QLatin1Char('\n');
                runNextPowerStep();
            });
    powerActionTimeout->start(kPowerActionStepTimeoutMs);
}

void SystemProperties::finishPowerAction(bool success, const QString& detail)
{
    if (powerActionTimeout) {
        powerActionTimeout->stop();
        powerActionTimeout->disconnect(this);
    }
    if (powerActionProcess) {
        powerActionProcess->disconnect(this);
        powerActionProcess->deleteLater();
        powerActionProcess = nullptr;
    }

    powerActionSteps.clear();
    powerActionStep = 0;
    powerActionRunning = false;

    if (!success) {
        emit powerActionFailed(detail.trimmed());
    }
}

void SystemProperties::refreshDisplays()
{
    // Wait for any in-flight async decoder probe to finish using SDL video
    waitForAsyncLoad();

    if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "SDL_InitSubSystem(SDL_INIT_VIDEO) failed: %s",
                     SDL_GetError());
        return;
    }

    monitorNativeResolutions.clear();
    monitorSafeAreaResolutions.clear();
    monitorRefreshRates.clear();

    SDL_DisplayMode bestMode;
    for (int displayIndex = 0; displayIndex < SDL_GetNumVideoDisplays(); displayIndex++) {
        SDL_DisplayMode desktopMode;
        SDL_Rect safeArea;

        if (StreamUtils::getNativeDesktopMode(displayIndex, &desktopMode, &safeArea)) {
            if (desktopMode.w <= 8192 && desktopMode.h <= 8192) {
                // Keep these lists compact because their QML consumers iterate until
                // the first empty entry. Inserting by SDL display index is invalid if
                // an earlier display was skipped (for example, a >8K virtual display).
                monitorNativeResolutions.append(QRect(0, 0, desktopMode.w, desktopMode.h));
                monitorSafeAreaResolutions.append(QRect(0, 0, safeArea.w, safeArea.h));
            }
            else {
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                            "Skipping resolution over 8K: %dx%d",
                            desktopMode.w, desktopMode.h);
            }

            // Start at desktop mode and work our way up
            bestMode = desktopMode;
            int numDisplayModes = SDL_GetNumDisplayModes(displayIndex);
            for (int i = 0; i < numDisplayModes; i++) {
                SDL_DisplayMode mode;
                if (SDL_GetDisplayMode(displayIndex, i, &mode) == 0) {
                    if (mode.w == desktopMode.w && mode.h == desktopMode.h) {
                        if (mode.refresh_rate > bestMode.refresh_rate) {
                            bestMode = mode;
                        }
                    }
                }
            }

            // Try to normalize values around our our standard refresh rates.
            // Some displays/OSes report values that are slightly off.
            if (bestMode.refresh_rate >= 58 && bestMode.refresh_rate <= 62) {
                monitorRefreshRates.append(60);
            }
            else if (bestMode.refresh_rate >= 28 && bestMode.refresh_rate <= 32) {
                monitorRefreshRates.append(30);
            }
            else if (bestMode.refresh_rate > 0) {
                monitorRefreshRates.append(bestMode.refresh_rate);
            }
        }
    }

    SDL_QuitSubSystem(SDL_INIT_VIDEO);
}
