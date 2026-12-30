#pragma once

#include "settings/streamingpreferences.h"
#include "backend/computermanager.h"

#include "SDL_compat.h"

#include <QSet>
#include <QStringList>

struct GamepadState {
    SDL_GameController* controller;
    SDL_JoystickID jsId;
    short index;

    // Stable per-device identity key (built by GamepadIdentity in
    // gamepadidentity.h). Unlike the SDL GUID, this can distinguish two
    // controllers of the same model that report identical VID/PID (e.g.
    // Bluetooth Xbox controllers on xpadneo), so every part of the app
    // (player order, sidebar, slot assignment) agrees on which physical
    // pad is which. Keys are capped at GamepadIdentity::MaxKeyLength.
    char identityKey[256];

#if !SDL_VERSION_ATLEAST(2, 0, 9)
    SDL_Haptic* haptic;
    int hapticMethod;
    int hapticEffectId;
#endif

    bool mouseEmulation;
    float mouseCursorX, mouseCursorY;
    int mouseButtons;
    int windowSwitchButton;
    bool startButtonDown;
    uint32_t lastStartDownTime;

    bool clickpadButtonEmulationEnabled;
    bool emulatedClickpadButtonDown;

#if SDL_VERSION_ATLEAST(2, 0, 14)
    uint16_t gyroReportPeriodMs;
    float lastGyroEventData[SDL_arraysize(SDL_ControllerSensorEvent::data)];
    uint32_t lastGyroEventTime;

    uint16_t accelReportPeriodMs;
    float lastAccelEventData[SDL_arraysize(SDL_ControllerSensorEvent::data)];
    uint32_t lastAccelEventTime;
#endif

    int buttons;
    short lsX, lsY;
    short rsX, rsY;
    unsigned char lt, rt;
};


struct DualSenseOutputReport{
    uint8_t validFlag0;
    uint8_t validFlag1;

    /* For DualShock 4 compatibility mode. */
    uint8_t motorRight;
    uint8_t motorLeft;

    /* Audio controls */
    uint8_t reserved[4];
    uint8_t muteButtonLed;

    uint8_t powerSaveControl;
    uint8_t rightTriggerEffectType;
    uint8_t rightTriggerEffect[DS_EFFECT_PAYLOAD_SIZE];
    uint8_t leftTriggerEffectType;
    uint8_t leftTriggerEffect[DS_EFFECT_PAYLOAD_SIZE];
    uint8_t reserved2[6];

    /* LEDs and lightbar */
    uint8_t validFlag2;
    uint8_t reserved3[2];
    uint8_t lightbarSetup;
    uint8_t ledBrightness;
    uint8_t playerLeds;
    uint8_t lightbarRed;
    uint8_t lightbarGreen;
    uint8_t lightbarBlue;
};

// activeGamepadMask is a short, so we're bounded by the number of mask bits
#define MAX_GAMEPADS 16

#define MAX_TRACKED_FINGERS 10

#define GAMEPAD_HAPTIC_METHOD_NONE 0
#define GAMEPAD_HAPTIC_METHOD_LEFTRIGHT 1
#define GAMEPAD_HAPTIC_METHOD_SIMPLERUMBLE 2

#define GAMEPAD_HAPTIC_SIMPLE_HIFREQ_MOTOR_WEIGHT 0.33
#define GAMEPAD_HAPTIC_SIMPLE_LOWFREQ_MOTOR_WEIGHT 0.8

#define SDL_CODE_TOUCH_TIMER 201

struct TouchTimer {
    SDL_TimerID id;
    uintptr_t token;
};

struct AbsTouchState {
    bool active;
    SDL_TouchID touchId;
    SDL_FingerID fingerId;
    float downX;
    float downY;

    bool hasLastUp;
    Uint32 lastUpTime;
    float lastUpX;
    float lastUpY;

    char pressedButton;
    TouchTimer longPressTimer;
};

enum class RelTouchGestureState {
    Idle = 0,
    PendingTapOrDrag,
    Dragging,
    Completed,
};

struct RelTouchFinger {
    bool active;
    SDL_TouchID touchId;
    SDL_FingerID fingerId;
    float downX;
    float downY;
};

struct RelTouchState {
    RelTouchGestureState gestureState;
    RelTouchFinger fingers[MAX_TRACKED_FINGERS];
    int activeFingerCount;
    Uint32 lastFingerDownTime;
    char dragButton;
    char tapReleaseButton;
    TouchTimer dragTimer;
    TouchTimer tapReleaseTimer;
};

class SdlInputHandler
{
public:
    explicit SdlInputHandler(StreamingPreferences& prefs, int streamWidth, int streamHeight);

    ~SdlInputHandler();

    void setWindow(SDL_Window* window);

    void handleKeyEvent(SDL_KeyboardEvent* event);

    void handleMouseButtonEvent(SDL_MouseButtonEvent* event);

    void handleMouseMotionEvent(SDL_MouseMotionEvent* event);

    void handleMouseWheelEvent(SDL_MouseWheelEvent* event);

    void handleControllerAxisEvent(SDL_ControllerAxisEvent* event);

    void handleControllerButtonEvent(SDL_ControllerButtonEvent* event);

    void handleControllerDeviceEvent(SDL_ControllerDeviceEvent* event);

#if SDL_VERSION_ATLEAST(2, 0, 14)
    void handleControllerSensorEvent(SDL_ControllerSensorEvent* event);

    void handleControllerTouchpadEvent(SDL_ControllerTouchpadEvent* event);
#endif

#if SDL_VERSION_ATLEAST(2, 24, 0)
    void handleJoystickBatteryEvent(SDL_JoyBatteryEvent* event);
#endif

    void handleJoystickArrivalEvent(SDL_JoyDeviceEvent* event);

    void sendText(QString& string);

    void rumble(uint16_t controllerNumber, uint16_t lowFreqMotor, uint16_t highFreqMotor);

    void rumbleTriggers(uint16_t controllerNumber, uint16_t leftTrigger, uint16_t rightTrigger);

    void setMotionEventState(uint16_t controllerNumber, uint8_t motionType, uint16_t reportRateHz);

    void setControllerLED(uint16_t controllerNumber, uint8_t r, uint8_t g, uint8_t b);

    void setAdaptiveTriggers(uint16_t controllerNumber, DualSenseOutputReport *report);

    void handleTouchFingerEvent(SDL_TouchFingerEvent* event);

    void handleTouchTimerExpired(uintptr_t token);

    int getAttachedGamepadMask();

    void refreshAttachedGamepads();

    int updateGamepadMouse();

    void raiseAllKeys();

    void releaseAllEmulatedMouseButtons();

    void notifyMouseLeave();

    void notifyFocusLost();

    void notifyFocusGained();

    bool isCaptureActive();

    bool isSystemKeyCaptureActive();

    void setCaptureActive(bool active);

    bool isMouseInVideoRegion(int mouseX, int mouseY, int windowWidth = -1, int windowHeight = -1);

    void updateKeyboardGrabState();

    void updatePointerRegionLock();

    static
    QString getUnmappedGamepads();

private:
    enum KeyCombo {
        KeyComboQuit,
        KeyComboUngrabInput,
        KeyComboToggleFullScreen,
        KeyComboToggleStatsOverlay,
        KeyComboToggleMouseMode,
        KeyComboToggleCursorHide,
        KeyComboToggleMinimize,
        KeyComboPasteText,
        KeyComboTogglePointerRegionLock,
        KeyComboQuitAndExit,
        KeyComboToggleKeyboardGrab,
        KeyComboMax
    };

    GamepadState*
    findStateForGamepad(SDL_JoystickID id);

    // Picks the player slot (index into m_GamepadState) for a gamepad with the
    // given identity key and GUID, honouring the user-configured player order,
    // the sticky slot mapping from a previous connection of the same physical
    // device, the learned slot bindings persisted from previous sessions and
    // finally arrival order. takenSlots describes which slots are already
    // occupied. This is the single source of truth for player assignment:
    // getAttachedGamepadMask() uses it to compute the mask we send
    // to the host at launch, and handleControllerDeviceEvent() uses it when a
    // device actually arrives, so both always agree on who is player 1/2/3/4.
    // Returns MAX_GAMEPADS if no slot is available.
    int chooseGamepadSlot(const QString& deviceKey, const QString& guid,
                          const bool takenSlots[MAX_GAMEPADS]) const;

    // Remembers (and persists) that the controller with the given identity
    // key was assigned the given slot, so future sessions can restore the
    // same player index without manual configuration. Does nothing if the
    // binding is already up to date. Only call from the session thread.
    void recordSlotBinding(const QString& deviceKey, int slot);

    void sendGamepadState(GamepadState* state);

    void sendGamepadBatteryState(GamepadState* state, SDL_JoystickPowerLevel level);

    void handleControllerDeviceAdded(SDL_ControllerDeviceEvent* event);

    void handleControllerDeviceRemoved(SDL_ControllerDeviceEvent* event);

    void reconcileGamepadMask();

    void handleAbsoluteFingerEvent(SDL_TouchFingerEvent* event);

    void emulateAbsoluteFingerEvent(SDL_TouchFingerEvent* event);

    void disableTouchFeedback();

    void handleRelativeFingerEvent(SDL_TouchFingerEvent* event);

    void releasePendingMouseCapture();

    bool startTouchTimer(TouchTimer& timer, Uint32 delayMs);

    void cancelTouchTimer(TouchTimer& timer);

    bool consumeTouchTimer(TouchTimer& timer, uintptr_t token);

    void resetTouchState();

    void handleLongPressTimerExpired();

    void handleDragTimerExpired();

    void handleTapReleaseTimerExpired();

    void triggerRelativeTapClick(char button);

    bool hasLostRelativeTouchFinger() const;

    void performSpecialKeyCombo(KeyCombo combo);

    static
    bool isTouchFingerLost(SDL_TouchID touchId, SDL_FingerID fingerId);

    void setGamepadMouseMode(GamepadState& state, bool enabled);
    void updateGamepadMouseButton(GamepadState& state, int button, bool pressed);
    void handleGamepadMouseButton(GamepadState& state, int button, bool pressed);
    void closeGamepadMouseMenu();
    void updateGamepadMouseMenu(float progress);
    void switchHostWindow(bool reverse);
    void releaseWindowSwitchAlt();
    void sendGamepadShortcut(short key, char modifiers);

    static SDL_Point gamepadMouseDelta(const GamepadState& state);

    static
    Uint32 touchTimerCallback(Uint32 interval, void* param);

    SDL_Window* m_Window;
    bool m_MultiController;
    bool m_GamepadMouse;
    bool m_SwapMouseButtons;
    bool m_ReverseScrollDirection;
    bool m_SwapFaceButtons;

    bool m_NeedsManualCaptureOnLeave;
    bool m_MouseWasInVideoRegion;
    bool m_PendingMouseButtonsAllUpOnVideoRegionLeave;
    bool m_PointerRegionLockActive;
    bool m_PointerRegionLockToggledByUser;

    int m_GamepadMask;
    GamepadState m_GamepadState[MAX_GAMEPADS];
    GamepadState* m_GamepadMouseMenuOwner = nullptr;
    int m_GamepadMouseMenuSelection = 0;
    Uint32 m_GamepadMouseMenuStarted = 0;
    bool m_GamepadMouseMenuAnimating = false;
    int m_GamepadMouseCount = 0;
    Uint32 m_NextGamepadMouseTick = 0;
    Uint32 m_LastGamepadCursorTick = 0;
    bool m_WindowSwitchAltDown = false;
    Uint32 m_WindowSwitchDeadline = 0;
    QSet<uint32_t> m_KeysDown;
    bool m_FakeMouseCaptureActive;
    bool m_KeyboardCaptureActive;
    QString m_OldIgnoreDevices;
    QString m_OldIgnoreDevicesExcept;
    bool m_OverrodeIgnoreDevices;
    bool m_OverrodeIgnoreDevicesExcept;
    QStringList m_IgnoreDeviceGuids;
    QStringList m_PlayerOrder;
    // Identity keys of controllers the user disconnected from the controller
    // sidebar. They are excluded from slot assignment, so they are never
    // reported to the host. Checked after the GUID ignore list and after the
    // identity key has been computed, in the same order in both
    // getAttachedGamepadMask() and handleControllerDeviceEvent().
    QStringList m_DisconnectedKeys;
    // Maps the per-device identity key of an attached gamepad to its slot,
    // so a physical controller keeps its player index across reconnects even
    // when several controllers share the same SDL GUID.
    QMap<QString, int> m_DeviceKeyToSlot;
    // Learned slot assignments ("identityKey<US>slot") persisted across
    // sessions by the controller sidebar and the input handler itself, so a
    // physical controller keeps its player index even after an app restart.
    // Explicit player order takes precedence over these.
    QStringList m_SlotBindings;
    StreamingPreferences* m_Preferences;
    StreamingPreferences::CaptureSysKeysMode m_CaptureSystemKeysMode;
    int m_MouseCursorCapturedVisibilityState;

    struct {
        KeyCombo keyCombo;
        SDL_Keycode keyCode;
        SDL_Scancode scanCode;
        bool enabled;
    } m_SpecialKeyCombos[KeyComboMax];

    int m_StreamWidth;
    int m_StreamHeight;
    bool m_AbsoluteMouseMode;
    bool m_AbsoluteTouchMode;
    bool m_DisabledTouchFeedback;

    AbsTouchState m_AbsTouch;
    RelTouchState m_RelTouch;

    static const int k_ButtonMap[];
};
