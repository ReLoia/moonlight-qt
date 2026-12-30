#include "sdlgamepadkeynavigation.h"

#include <QKeyEvent>
#include <QGuiApplication>
#include <QWindow>
#include <QtGlobal>

#include <utility>

#include "settings/mappingmanager.h"
#include "streaming/input/gamepadidentity.h"

#define AXIS_NAVIGATION_REPEAT_DELAY 150

SdlGamepadKeyNavigation::SdlGamepadKeyNavigation(StreamingPreferences* prefs)
    : m_Prefs(prefs),
      m_Enabled(false),
      m_UiNavMode(false),
      m_FirstPoll(false),
      m_HasFocus(false),
      m_LastAxisNavigationEventTime(0)
{
    m_PollingTimer = new QTimer(this);
    connect(m_PollingTimer, &QTimer::timeout, this, &SdlGamepadKeyNavigation::onPollingTimerFired);
}

SdlGamepadKeyNavigation::~SdlGamepadKeyNavigation()
{
    disable();
}

void SdlGamepadKeyNavigation::enable()
{
    if (m_Enabled) {
        return;
    }

    // We have to initialize and uninitialize this in enable()/disable()
    // because we need to get out of the way of the Session class. If it
    // doesn't get to reinitialize the GC subsystem, it won't get initial
    // arrival events. Additionally, there's a race condition between
    // our QML objects being destroyed and SDL being deinitialized that
    // this solves too.
    if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) != 0) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) failed: %s",
                     SDL_GetError());
        return;
    }

    MappingManager mappingManager;
    mappingManager.applyMappings();

    // Drop all pending gamepad add events. SDL will generate these for us
    // on first init of the GC subsystem. We can't depend on them due to
    // overlapping lifetimes of SdlGamepadKeyNavigation instances, so we
    // will attach ourselves.
    pumpGamepadEvents();
    SDL_FlushEvent(SDL_CONTROLLERDEVICEADDED);

    // Open all currently attached game controllers
    int numJoysticks = SDL_NumJoysticks();
    for (int i = 0; i < numJoysticks; i++) {
        if (SDL_IsGameController(i)) {
            SDL_GameController* gc = SDL_GameControllerOpen(i);
            if (gc != nullptr) {
                m_Gamepads.append(gc);
            }
        }
    }

    m_Enabled = true;

    // Start the polling timer if the window is focused
    updateTimerState();
}

void SdlGamepadKeyNavigation::disable()
{
    if (!m_Enabled) {
        return;
    }

    m_Enabled = false;
    updateTimerState();
    Q_ASSERT(!m_PollingTimer->isActive());

    m_ActiveButtonKeys.clear();

    while (!m_Gamepads.isEmpty()) {
        SDL_GameControllerClose(m_Gamepads[0]);
        m_Gamepads.removeAt(0);
    }

    SDL_QuitSubSystem(SDL_INIT_GAMECONTROLLER);
}

void SdlGamepadKeyNavigation::notifyWindowFocus(bool hasFocus)
{
    m_HasFocus = hasFocus;
    updateTimerState();
}

void SdlGamepadKeyNavigation::onPollingTimerFired()
{
    SDL_Event event;

    // Pump all gamepad events before processing
    pumpGamepadEvents();

    // Discard any pending button events on the first poll to avoid picking up
    // stale input data from the stream session (like the quit combo).
    if (m_FirstPoll) {
        SDL_FlushEvent(SDL_CONTROLLERBUTTONDOWN);
        SDL_FlushEvent(SDL_CONTROLLERBUTTONUP);
        m_ActiveButtonKeys.clear();
        m_FirstPoll = false;
    }

    // Peep events rather than polling to avoid calling SDL_PumpEvents()
    while (SDL_PeepEvents(&event, 1, SDL_GETEVENT, SDL_FIRSTEVENT, SDL_LASTEVENT) == 1) {
        switch (event.type) {
        case SDL_QUIT:
            // SDL may send us a quit event since we initialize
            // the video subsystem on startup. If we get one,
            // forward it on for Qt to take care of.
            QCoreApplication::instance()->quit();
            break;
        case SDL_CONTROLLERBUTTONDOWN:
        {
            Uint8 rawButton = event.cbutton.button;
            Uint8 mappedButton = rawButton;

            // Swap face buttons if needed
            if (m_Prefs->swapFaceButtons) {
                switch (mappedButton) {
                case SDL_CONTROLLER_BUTTON_A:
                    mappedButton = SDL_CONTROLLER_BUTTON_B;
                    break;
                case SDL_CONTROLLER_BUTTON_B:
                    mappedButton = SDL_CONTROLLER_BUTTON_A;
                    break;
                case SDL_CONTROLLER_BUTTON_X:
                    mappedButton = SDL_CONTROLLER_BUTTON_Y;
                    break;
                case SDL_CONTROLLER_BUTTON_Y:
                    mappedButton = SDL_CONTROLLER_BUTTON_X;
                    break;
                }
            }

            Qt::Key key = Qt::Key_unknown;
            Qt::KeyboardModifiers modifiers = Qt::NoModifier;

            switch (mappedButton) {
            case SDL_CONTROLLER_BUTTON_DPAD_UP:
                if (m_UiNavMode) {
                    // Back-tab
                    key = Qt::Key_Tab;
                    modifiers = Qt::ShiftModifier;
                }
                else {
                    key = Qt::Key_Up;
                }
                break;
            case SDL_CONTROLLER_BUTTON_DPAD_DOWN:
                key = m_UiNavMode ? Qt::Key_Tab : Qt::Key_Down;
                break;
            case SDL_CONTROLLER_BUTTON_DPAD_LEFT:
                key = Qt::Key_Left;
                break;
            case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:
                key = Qt::Key_Right;
                break;
            case SDL_CONTROLLER_BUTTON_A:
                key = m_UiNavMode ? Qt::Key_Space : Qt::Key_Return;
                break;
            case SDL_CONTROLLER_BUTTON_B:
                key = Qt::Key_Escape;
                break;
            case SDL_CONTROLLER_BUTTON_LEFTSTICK:
                emit leftStickButtonPressed();
                break;
            case SDL_CONTROLLER_BUTTON_X:
                key = Qt::Key_Menu;
                break;
            case SDL_CONTROLLER_BUTTON_Y:
            case SDL_CONTROLLER_BUTTON_START:
                // HACK: We use this keycode to inform main.qml
                // to show the settings when Key_Menu is handled
                // by the control in focus.
                key = Qt::Key_Hangup;
                break;
            default:
                break;
            }

            if (key != Qt::Key_unknown) {
                m_ActiveButtonKeys.insert(qMakePair(event.cbutton.which, rawButton),
                                          qMakePair(key, modifiers));
                sendKey(QEvent::Type::KeyPress, key, modifiers);
            }
            break;
        }
        case SDL_CONTROLLERBUTTONUP:
        {
            auto it = m_ActiveButtonKeys.find(qMakePair(event.cbutton.which, event.cbutton.button));
            if (it != m_ActiveButtonKeys.end()) {
                Qt::Key key = it.value().first;
                Qt::KeyboardModifiers modifiers = it.value().second;
                m_ActiveButtonKeys.erase(it);
                sendKey(QEvent::Type::KeyRelease, key, modifiers);
            }
            break;
        }
        case SDL_CONTROLLERDEVICEADDED:
        {
            SDL_GameController* gc = SDL_GameControllerOpen(event.cdevice.which);
            if (gc != nullptr) {
                // SDL_CONTROLLERDEVICEADDED can be reported multiple times for the same
                // gamepad in rare cases, because SDL doesn't fixup the device index in
                // the SDL_CONTROLLERDEVICEADDED event if an unopened gamepad disappears
                // before we've processed the add event.
                if (!m_Gamepads.contains(gc)) {
                    m_Gamepads.append(gc);
                }
                else {
                    // We already have this game controller open
                    SDL_GameControllerClose(gc);
                }
            }
            break;
        }
        case SDL_CONTROLLERDEVICEREMOVED:
        {
            for (auto it = m_ActiveButtonKeys.begin(); it != m_ActiveButtonKeys.end();) {
                if (it.key().first == event.cdevice.which) {
                    Qt::Key key = it.value().first;
                    Qt::KeyboardModifiers modifiers = it.value().second;
                    it = m_ActiveButtonKeys.erase(it);
                    sendKey(QEvent::Type::KeyRelease, key, modifiers);
                }
                else {
                    ++it;
                }
            }

            SDL_GameController* gc = SDL_GameControllerFromInstanceID(event.cdevice.which);
            if (gc != nullptr && m_Gamepads.removeOne(gc)) {
                SDL_GameControllerClose(gc);
            }
            break;
        }
        }
    }

    // Handle analog sticks by polling
    for (auto gc : std::as_const(m_Gamepads)) {
        short leftX = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTX);
        short leftY = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTY);
        if (SDL_GetTicks() - m_LastAxisNavigationEventTime < AXIS_NAVIGATION_REPEAT_DELAY) {
            // Do nothing
        }
        else if (leftY < -30000) {
            if (m_UiNavMode) {
                // Back-tab
                sendKey(QEvent::Type::KeyPress, Qt::Key_Tab, Qt::ShiftModifier);
                sendKey(QEvent::Type::KeyRelease, Qt::Key_Tab, Qt::ShiftModifier);
            }
            else {
                sendKey(QEvent::Type::KeyPress, Qt::Key_Up);
                sendKey(QEvent::Type::KeyRelease, Qt::Key_Up);
            }

            m_LastAxisNavigationEventTime = SDL_GetTicks();
        }
        else if (leftY > 30000) {
            if (m_UiNavMode) {
                sendKey(QEvent::Type::KeyPress, Qt::Key_Tab);
                sendKey(QEvent::Type::KeyRelease, Qt::Key_Tab);
            }
            else {
                sendKey(QEvent::Type::KeyPress, Qt::Key_Down);
                sendKey(QEvent::Type::KeyRelease, Qt::Key_Down);
            }

            m_LastAxisNavigationEventTime = SDL_GetTicks();
        }
        else if (leftX < -30000) {
            sendKey(QEvent::Type::KeyPress, Qt::Key_Left);
            sendKey(QEvent::Type::KeyRelease, Qt::Key_Left);
            m_LastAxisNavigationEventTime = SDL_GetTicks();
        }
        else if (leftX > 30000) {
            sendKey(QEvent::Type::KeyPress, Qt::Key_Right);
            sendKey(QEvent::Type::KeyRelease, Qt::Key_Right);
            m_LastAxisNavigationEventTime = SDL_GetTicks();
        }
    }
}

void SdlGamepadKeyNavigation::sendKey(QEvent::Type type, Qt::Key key, Qt::KeyboardModifiers modifiers)
{
    QGuiApplication* app = static_cast<QGuiApplication*>(QGuiApplication::instance());
    QWindow* focusWindow = app->focusWindow();
    if (focusWindow != nullptr) {
        QKeyEvent keyPressEvent(type, key, modifiers);
        app->sendEvent(focusWindow, &keyPressEvent);
    }
}

void SdlGamepadKeyNavigation::updateTimerState()
{
    if (m_PollingTimer->isActive() && (!m_HasFocus || !m_Enabled)) {
        m_PollingTimer->stop();
    }
    else if (!m_PollingTimer->isActive() && m_HasFocus && m_Enabled) {
        // Flush events on the first poll
        m_FirstPoll = true;

        // Poll every 50 ms for a new joystick event
        m_PollingTimer->start(50);
    }
}

void SdlGamepadKeyNavigation::pumpGamepadEvents()
{
#if !defined(STEAM_LINK) && !defined(Q_OS_WIN32)
    // We avoid using SDL_PumpEvents() when the video subsystem is initialized,
    // because the SystemPropertyQueryThread might post a queued callback to
    // shut down the video subsystem. If that runs inside SDL_PumpEvents(),
    // it can cause a crash. This can happen with libdecor-gtk, which pumps
    // the same Glib main loop that Qt uses for queued connections.
    //
    // NB: We exempt Steam Link and Windows because both platforms keep the
    // video subsystem initialized all the time, so the race cannot happen.
    if (SDL_WasInit(SDL_INIT_VIDEO)) {
        SDL_JoystickUpdate();
    }
    else
#endif
    {
        SDL_PumpEvents();
    }
}

void SdlGamepadKeyNavigation::setUiNavMode(bool uiNavMode)
{
    m_UiNavMode = uiNavMode;
}

int SdlGamepadKeyNavigation::getConnectedGamepads()
{
    Q_ASSERT(m_Enabled);

    int count = 0;
    int numJoysticks = SDL_NumJoysticks();
    for (int i = 0; i < numJoysticks; i++) {
        if (SDL_IsGameController(i)) {
            count++;
        }
    }

    return count;
}

QVariantList SdlGamepadKeyNavigation::getConnectedGamepadsDetailed()
{
    QVariantList gamepads;

    // If the joystick subsystem isn't running (no UI navigation and no
    // active stream session), there is nothing to enumerate.
    if (!SDL_WasInit(SDL_INIT_JOYSTICK)) {
        return gamepads;
    }

    // Let SDL scan for hotplugged/removed devices so the device list is
    // up to date. This does not pump video or other event categories.
    SDL_JoystickUpdate();

    int numJoysticks = SDL_NumJoysticks();
    QSet<QString> usedKeys;
    for (int i = 0; i < numJoysticks; i++) {
        if (!SDL_IsGameController(i)) {
            continue;
        }

        char guidStr[33];
        SDL_JoystickGetGUIDString(SDL_JoystickGetDeviceGUID(i),
                                  guidStr, sizeof(guidStr));

        const char* name = nullptr;
#if SDL_VERSION_ATLEAST(2, 0, 12)
        name = SDL_GameControllerNameForIndex(i);
#endif
        if (name == nullptr) {
            name = SDL_JoystickNameForIndex(i);
        }

        QVariantMap gamepad;
        gamepad["name"] = name != nullptr ? QString::fromUtf8(name) : tr("Unknown controller");
        gamepad["guid"] = QString::fromLatin1(guidStr);

        // Open the joystick once to build the identity key and query the
        // battery level. Opening by index triggers SDL's hotplug detection,
        // so the data reflects the current state of the device list.
        SDL_Joystick* joystick = SDL_JoystickOpen(i);
        QString key;
        int battery = -1; // SDL_JOYSTICK_POWER_UNKNOWN
        if (joystick != nullptr) {
            key = GamepadIdentity::buildKey(GamepadIdentity::query(joystick),
                                            usedKeys, QString::fromLatin1(guidStr));
#if SDL_VERSION_ATLEAST(2, 0, 9)
            battery = static_cast<int>(SDL_JoystickCurrentPowerLevel(joystick));
#endif
            SDL_JoystickClose(joystick);
        }
        else {
            key = "guid:" + QString::fromLatin1(guidStr);
        }
        usedKeys.insert(key);
        gamepad["key"] = key;
        gamepad["battery"] = battery;

        int type = 0;
#if SDL_VERSION_ATLEAST(2, 0, 12)
        type = static_cast<int>(SDL_GameControllerTypeForIndex(i));
#endif
        gamepad["type"] = type;

        gamepads.append(gamepad);
    }

    return gamepads;
}

void SdlGamepadKeyNavigation::rumble(QString identityKey, int durationMs, int lowFreq, int highFreq)
{
#if SDL_VERSION_ATLEAST(2, 0, 9)
    // Look up the physical gamepad by identity key, building the keys in the
    // same order as getConnectedGamepadsDetailed(). This ensures the correct
    // pad vibrates even when several gamepads share the same SDL GUID or the
    // panel order differs from the SDL attach order.
    QSet<QString> usedKeys;
    int numJoysticks = SDL_NumJoysticks();
    for (int i = 0; i < numJoysticks; i++) {
        if (!SDL_IsGameController(i)) {
            continue;
        }

        char guidStr[33];
        SDL_JoystickGetGUIDString(SDL_JoystickGetDeviceGUID(i),
                                  guidStr, sizeof(guidStr));

        SDL_Joystick* joystick = SDL_JoystickOpen(i);
        if (joystick == nullptr) {
            continue;
        }

        QString key = GamepadIdentity::buildKey(GamepadIdentity::query(joystick),
                                                usedKeys, QString::fromLatin1(guidStr));
        SDL_JoystickClose(joystick);
        usedKeys.insert(key);

        if (key.compare(identityKey, Qt::CaseInsensitive) == 0) {
            SDL_GameController* controller = SDL_GameControllerOpen(i);
            if (controller != nullptr) {
                SDL_GameControllerRumble(controller, lowFreq, highFreq, durationMs);
                SDL_GameControllerClose(controller);
            }
            return;
        }
    }
#else
    // For older SDL versions, we'd need haptic support which isn't initialized here
    Q_UNUSED(identityKey);
    Q_UNUSED(durationMs);
    Q_UNUSED(lowFreq);
    Q_UNUSED(highFreq);
#endif
}
