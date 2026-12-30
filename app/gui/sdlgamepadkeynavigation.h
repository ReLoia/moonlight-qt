#pragma once

#include <QTimer>
#include <QEvent>
#include <QVariantList>
#include <QHash>
#include <QPair>

#include "SDL_compat.h"

#include "settings/streamingpreferences.h"

class SdlGamepadKeyNavigation : public QObject
{
    Q_OBJECT

public:
    SdlGamepadKeyNavigation(StreamingPreferences* prefs);

    ~SdlGamepadKeyNavigation();

    Q_INVOKABLE void enable();

    Q_INVOKABLE void disable();

    Q_INVOKABLE void notifyWindowFocus(bool hasFocus);

    Q_INVOKABLE void setUiNavMode(bool settingsMode);

    Q_INVOKABLE int getConnectedGamepads();

    // Returns a list of maps describing all currently attached game
    // controllers: { "name": QString, "guid": QString, "key": QString,
    // "type": int }. The key is the per-device identity key (see
    // GamepadIdentity) that distinguishes controllers sharing the same
    // SDL GUID. Used by the controller sidebar to display and order
    // controllers.
    Q_INVOKABLE QVariantList getConnectedGamepadsDetailed();

    // Triggers a rumble effect on the physical gamepad identified by its
    // identity key (as reported by getConnectedGamepadsDetailed())
    // durationMs: how long the rumble should last
    // lowFreq/HighFreq: motor intensities (0-65535)
    Q_INVOKABLE void rumble(QString identityKey, int durationMs, int lowFreq, int highFreq);

signals:
    // Emitted when the left stick button (L3) is pressed. Used by the
    // controller sidebar to toggle logo row positioning.
    void leftStickButtonPressed();

private:
    void sendKey(QEvent::Type type, Qt::Key key, Qt::KeyboardModifiers modifiers = Qt::NoModifier);

    void updateTimerState();

    void pumpGamepadEvents();

private slots:
    void onPollingTimerFired();

private:
    StreamingPreferences* m_Prefs;
    QTimer* m_PollingTimer;
    QList<SDL_GameController*> m_Gamepads;
    QHash<QPair<SDL_JoystickID, Uint8>, QPair<Qt::Key, Qt::KeyboardModifiers>> m_ActiveButtonKeys;
    bool m_Enabled;
    bool m_UiNavMode;
    bool m_FirstPoll;
    bool m_HasFocus;
    Uint32 m_LastAxisNavigationEventTime;
};
