#include "streaming/session.h"

#include <Limelight.h>
#include "SDL_compat.h"
#include "settings/mappingmanager.h"
#include "streaming/input/gamepadidentity.h"
#include "utils.h"

#include <QtMath>
#include <cmath>
#include <algorithm>
#include <stdlib.h>
#include <string.h>

// How long the Start button must be pressed to toggle mouse emulation
#define MOUSE_EMULATION_LONG_PRESS_TIME 750

// How long between polling the gamepad to send virtual mouse input
#define MOUSE_EMULATION_POLLING_INTERVAL 50

namespace {
constexpr int MouseMenuAnimationMs = 220;
constexpr int MouseMenuFrameMs = 16;
constexpr int GamepadCursorFrameMs = 16;
constexpr int WindowSwitchDelayMs = 700;
static_assert(MAX_GAMEPADS == Overlay::MaxGamepadCursors);

QString controllerName(const GamepadState& state)
{
    const char* name = SDL_GameControllerName(state.controller);
    return name && *name ? QString::fromUtf8(name) : QObject::tr("Controller");
}

void requestStreamExit()
{
    SDL_Event event = {};
    event.type = SDL_QUIT;
    event.quit.timestamp = SDL_GetTicks();
    SDL_PushEvent(&event);
}
}

// Determines how fast the mouse will move each interval
#define MOUSE_EMULATION_MOTION_MULTIPLIER 4

// Determines the maximum motion amount before allowing movement
#define MOUSE_EMULATION_DEADZONE 2

// Haptic capabilities (in addition to those from SDL_HapticQuery())
#define ML_HAPTIC_GC_RUMBLE         (1U << 16)
#define ML_HAPTIC_SIMPLE_RUMBLE     (1U << 17)
#define ML_HAPTIC_GC_TRIGGER_RUMBLE (1U << 18)

const int SdlInputHandler::k_ButtonMap[] = {
    A_FLAG, B_FLAG, X_FLAG, Y_FLAG,
    BACK_FLAG, SPECIAL_FLAG, PLAY_FLAG,
    LS_CLK_FLAG, RS_CLK_FLAG,
    LB_FLAG, RB_FLAG,
    UP_FLAG, DOWN_FLAG, LEFT_FLAG, RIGHT_FLAG,
    MISC_FLAG,
    PADDLE1_FLAG, PADDLE2_FLAG, PADDLE3_FLAG, PADDLE4_FLAG,
    TOUCHPAD_FLAG,
};

GamepadState*
SdlInputHandler::findStateForGamepad(SDL_JoystickID id)
{
    int i;

    for (i = 0; i < MAX_GAMEPADS; i++) {
        // Instance ID 0 is valid and also the zero-initialized value of an empty slot.
        if (m_GamepadState[i].controller != nullptr && m_GamepadState[i].jsId == id) {
            SDL_assert(!m_MultiController || m_GamepadState[i].index == i);
            return &m_GamepadState[i];
        }
    }

    // We can get a spurious removal event if the device is removed
    // before or during SDL_GameControllerOpen(). This is fine to ignore.
    return nullptr;
}

void SdlInputHandler::releaseAllEmulatedMouseButtons()
{
    for (auto& pad : m_GamepadState) {
        if (pad.mouseEmulation) {
            for (int button = BUTTON_LEFT; button <= BUTTON_MIDDLE; button++) {
                updateGamepadMouseButton(pad, button, false);
            }
        }
    }
    resetTouchState();
}

static int getGamepadButtons(GamepadState* state)
{
    // Handle Select+PS as the clickpad button on PS4/5 controllers without a clickpad mapping
    int buttons = state->buttons;
    if (state->clickpadButtonEmulationEnabled) {
        if (state->buttons == (BACK_FLAG | SPECIAL_FLAG)) {
            buttons = TOUCHPAD_FLAG;
            state->emulatedClickpadButtonDown = true;
        }
        else if (state->emulatedClickpadButtonDown) {
            buttons &= ~TOUCHPAD_FLAG;
            state->emulatedClickpadButtonDown = false;
        }
    }

    return buttons;
}

static void mergeStick(short& x, short& y, short otherX, short otherY)
{
    // Compare squared deflection in 64-bit math to avoid overflow on -32768
    // and avoid letting minor drift on one axis override larger deflection on the other.
    if ((int64_t)x * x + (int64_t)y * y < (int64_t)otherX * otherX + (int64_t)otherY * otherY) {
        x = otherX;
        y = otherY;
    }
}

void SdlInputHandler::sendGamepadState(GamepadState* state)
{
    SDL_assert(m_GamepadMask == 0x1 || m_MultiController);

    int buttons = 0;
    unsigned char lt = 0;
    unsigned char rt = 0;
    short lsX = 0;
    short lsY = 0;
    short rsX = 0;
    short rsY = 0;

    if (m_MultiController) {
        if (!state->mouseEmulation) {
            buttons = getGamepadButtons(state);
            lt = state->lt;
            rt = state->rt;
            lsX = state->lsX;
            lsY = state->lsY;
            rsX = state->rsX;
            rsY = state->rsY;
        }
    }
    else {
        // When in single controller mode, merge all active gamepad state together
        for (int i = 0; i < MAX_GAMEPADS; i++) {
            GamepadState* other = &m_GamepadState[i];
            if (other->controller == nullptr || other->mouseEmulation) {
                continue;
            }

            if (other->index == state->index) {
                buttons |= getGamepadButtons(other);
                lt = qMax(lt, other->lt);
                rt = qMax(rt, other->rt);
                mergeStick(lsX, lsY, other->lsX, other->lsY);
                mergeStick(rsX, rsY, other->rsX, other->rsY);
            }
        }
    }

    LiSendMultiControllerEvent(state->index,
                               m_GamepadMask,
                               buttons,
                               lt,
                               rt,
                               lsX,
                               lsY,
                               rsX,
                               rsY);
}

void SdlInputHandler::sendGamepadBatteryState(GamepadState* state, SDL_JoystickPowerLevel level)
{
    uint8_t batteryPercentage;
    uint8_t batteryState;

    // SDL's battery reporting capabilities are quite limited. Notably, we cannot
    // tell the battery level while charging (or even if a battery is present).
    // We also cannot tell the percentage of charge exactly in any case.
    switch (level)
    {
    case SDL_JOYSTICK_POWER_UNKNOWN:
        batteryState = LI_BATTERY_STATE_UNKNOWN;
        batteryPercentage = LI_BATTERY_PERCENTAGE_UNKNOWN;
        break;
    case SDL_JOYSTICK_POWER_WIRED:
        batteryState = LI_BATTERY_STATE_CHARGING;
        batteryPercentage = LI_BATTERY_PERCENTAGE_UNKNOWN;
        break;
    case SDL_JOYSTICK_POWER_EMPTY:
        batteryState = LI_BATTERY_STATE_DISCHARGING;
        batteryPercentage = 5;
        break;
    case SDL_JOYSTICK_POWER_LOW:
        batteryState = LI_BATTERY_STATE_DISCHARGING;
        batteryPercentage = 20;
        break;
    case SDL_JOYSTICK_POWER_MEDIUM:
        batteryState = LI_BATTERY_STATE_DISCHARGING;
        batteryPercentage = 50;
        break;
    case SDL_JOYSTICK_POWER_FULL:
        batteryState = LI_BATTERY_STATE_DISCHARGING;
        batteryPercentage = 90;
        break;
    default:
        return;
    }

    LiSendControllerBatteryEvent(state->index, batteryState, batteryPercentage);
}

SDL_Point SdlInputHandler::gamepadMouseDelta(const GamepadState& gamepad)
{
    int rawX;
    int rawY;

    // Determine which analog stick is currently receiving the strongest input
    if (abs(gamepad.lsX) + abs(gamepad.lsY) > abs(gamepad.rsX) + abs(gamepad.rsY)) {
        rawX = gamepad.lsX;
        rawY = -gamepad.lsY;
    }
    else {
        rawX = gamepad.rsX;
        rawY = -gamepad.rsY;
    }

    float deltaX;
    float deltaY;

    // Produce a base vector for mouse movement with increased speed as we deviate further from center
    deltaX = qPow(rawX / 32766.0f * MOUSE_EMULATION_MOTION_MULTIPLIER, 3);
    deltaY = qPow(rawY / 32766.0f * MOUSE_EMULATION_MOTION_MULTIPLIER, 3);

    // Enforce deadzones
    deltaX = qAbs(deltaX) > MOUSE_EMULATION_DEADZONE ? deltaX - std::copysign(MOUSE_EMULATION_DEADZONE, deltaX) : 0;
    deltaY = qAbs(deltaY) > MOUSE_EMULATION_DEADZONE ? deltaY - std::copysign(MOUSE_EMULATION_DEADZONE, deltaY) : 0;

    return {int(deltaX), int(deltaY)};
}

static void updateAnalogStickAxis(short& value, short newValue, bool& dirty)
{
#ifdef STEAM_LINK
    // Use a deadzone on Steam Link to reduce CPU usage from idle joysticks
    newValue = abs(newValue) < 1500 ? 0 : newValue;
#endif
    dirty |= (newValue != value);
    value = newValue;
}

static void updateTriggerAxis(unsigned char& value, unsigned char newValue, bool& dirty)
{
#ifdef STEAM_LINK
    // Use a deadzone on Steam Link to reduce CPU usage from idle joysticks
    newValue = newValue < 10 ? 0 : newValue;
#endif
    dirty |= (newValue != value);
    value = newValue;
}

void SdlInputHandler::handleControllerAxisEvent(SDL_ControllerAxisEvent* event)
{
    SDL_JoystickID gameControllerId = event->which;
    GamepadState* state = findStateForGamepad(gameControllerId);
    if (state == NULL) {
        return;
    }

    // Batch all pending axis motion events for this gamepad to save CPU time
    SDL_Event nextEvent;
    bool dirty = false;
    for (;;) {
        switch (event->axis)
        {
            case SDL_CONTROLLER_AXIS_LEFTX:
                updateAnalogStickAxis(state->lsX, event->value, dirty);
                break;
            case SDL_CONTROLLER_AXIS_LEFTY:
                // Signed values have one more negative value than
                // positive value, so inverting the sign on -32768
                // could actually cause the value to overflow and
                // wrap around to be negative again. Avoid that by
                // capping the value at 32767.
                updateAnalogStickAxis(state->lsY, -qMax(event->value, (short)-32767), dirty);
                break;
            case SDL_CONTROLLER_AXIS_RIGHTX:
                updateAnalogStickAxis(state->rsX, event->value, dirty);
                break;
            case SDL_CONTROLLER_AXIS_RIGHTY:
                updateAnalogStickAxis(state->rsY, -qMax(event->value, (short)-32767), dirty);
                break;
            case SDL_CONTROLLER_AXIS_TRIGGERLEFT:
                updateTriggerAxis(state->lt, (unsigned char)(event->value * 255UL / 32767), dirty);
                break;
            case SDL_CONTROLLER_AXIS_TRIGGERRIGHT:
                updateTriggerAxis(state->rt, (unsigned char)(event->value * 255UL / 32767), dirty);
                break;
            default:
                SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                            "Unhandled controller axis: %d",
                            event->axis);
                break;
        }

        // Only batch consecutive axis motion events for this gamepad so we don't
        // reorder axis updates past intervening button or device events.
        if (SDL_PeepEvents(&nextEvent, 1, SDL_PEEKEVENT, SDL_FIRSTEVENT, SDL_LASTEVENT) <= 0 ||
                nextEvent.type != SDL_CONTROLLERAXISMOTION) {
            break;
        }

        event = &nextEvent.caxis;
        if (event->which != gameControllerId) {
            // Stop batching if a different gamepad interrupts us
            break;
        }

        // Remove the next event to batch
        SDL_PeepEvents(&nextEvent, 1, SDL_GETEVENT, SDL_FIRSTEVENT, SDL_LASTEVENT);
    }

    // Only send the gamepad state to the host if it's not in mouse emulation mode
    if (!state->mouseEmulation && dirty) {
        sendGamepadState(state);
    }
}

void SdlInputHandler::handleControllerButtonEvent(SDL_ControllerButtonEvent* event)
{
    if (event->button >= SDL_arraysize(k_ButtonMap)) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "No mapping for gamepad button: %u",
                    event->button);
        return;
    }

    GamepadState* state = findStateForGamepad(event->which);
    if (state == NULL) {
        return;
    }

    if (m_SwapFaceButtons) {
        switch (event->button) {
        case SDL_CONTROLLER_BUTTON_A:
            event->button = SDL_CONTROLLER_BUTTON_B;
            break;
        case SDL_CONTROLLER_BUTTON_B:
            event->button = SDL_CONTROLLER_BUTTON_A;
            break;
        case SDL_CONTROLLER_BUTTON_X:
            event->button = SDL_CONTROLLER_BUTTON_Y;
            break;
        case SDL_CONTROLLER_BUTTON_Y:
            event->button = SDL_CONTROLLER_BUTTON_X;
            break;
        }
    }

    const bool pressed = event->state == SDL_PRESSED;
    const int flag = k_ButtonMap[event->button];
    if (pressed) {
        state->buttons |= flag;
    }
    else {
        state->buttons &= ~flag;
    }

    // Handle Start+Select+L1+R1 as a gamepad quit combo
    if (state->buttons == (PLAY_FLAG | BACK_FLAG | LB_FLAG | RB_FLAG) && qgetenv("NO_GAMEPAD_QUIT") != "1") {
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Detected quit gamepad button combo");

        state->windowSwitchButton = 0;
        requestStreamExit();

        // Clear buttons down on this gamepad
        LiSendMultiControllerEvent(state->index, m_GamepadMask,
                                   0, 0, 0, 0, 0, 0, 0);
        return;
    }

    // Handle Select+L1+R1+X as a gamepad overlay combo
    if (state->buttons == (BACK_FLAG | LB_FLAG | RB_FLAG | X_FLAG)) {
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Detected stats toggle gamepad combo");

        state->windowSwitchButton = 0;

        // Toggle the stats overlay
        Session::get()->getOverlayManager().setOverlayState(Overlay::OverlayDebug,
                                                            !Session::get()->getOverlayManager().isOverlayEnabled(Overlay::OverlayDebug));

        // Clear buttons down on this gamepad
        LiSendMultiControllerEvent(state->index, m_GamepadMask,
                                   0, 0, 0, 0, 0, 0, 0);
        return;
    }

    if (event->button == SDL_CONTROLLER_BUTTON_START) {
        if (pressed) {
            state->startButtonDown = true;
            state->lastStartDownTime = event->timestamp;
        }
        else if (state->startButtonDown) {
            state->startButtonDown = false;
            if (m_GamepadMouse && event->timestamp - state->lastStartDownTime >= MOUSE_EMULATION_LONG_PRESS_TIME) {
                setGamepadMouseMode(*state, !state->mouseEmulation);
                return;
            }
        }
    }

    if (state->mouseEmulation) {
        handleGamepadMouseButton(*state, event->button, pressed);
    }
    else {
        sendGamepadState(state);
    }
}

void SdlInputHandler::setGamepadMouseMode(GamepadState& state, bool enabled)
{
    if (enabled) {
        // Center the host's virtual pad before routing this controller to the mouse.
        state.mouseEmulation = true;
        sendGamepadState(&state);
        if (m_GamepadMouseCount == 0) {
            m_NextGamepadMouseTick = SDL_GetTicks();
        }
        if (m_GamepadMouseCount == 1) {
            m_LastGamepadCursorTick = SDL_GetTicks();
        }
        const int slot = &state - m_GamepadState;
        constexpr float initialX[] = {0.42f, 0.58f, 0.29f, 0.71f};
        constexpr float initialY[] = {0.50f, 0.38f, 0.62f, 0.26f};
        state.mouseCursorX = initialX[slot % SDL_arraysize(initialX)];
        state.mouseCursorY = initialY[slot / SDL_arraysize(initialX)];
        m_GamepadMouseCount++;
    }
    else {
        for (int button = BUTTON_LEFT; button <= BUTTON_MIDDLE; button++) {
            updateGamepadMouseButton(state, button, false);
        }
        if (m_GamepadMouseMenuOwner == &state) {
            closeGamepadMouseMenu();
        }
        releaseWindowSwitchAlt();
        state.mouseEmulation = false;
        state.buttons = 0;
        state.windowSwitchButton = 0;
        m_GamepadMouseCount--;
    }

    QStringList names;
    auto& overlay = Session::get()->getOverlayManager();
    for (int slot = 0; slot < MAX_GAMEPADS; slot++) {
        const auto& pad = m_GamepadState[slot];
        if (pad.mouseEmulation) {
            names.append(controllerName(pad));
        }
        overlay.updateGamepadCursor(slot, pad.mouseEmulation && m_GamepadMouseCount > 1,
                                    pad.mouseCursorX, pad.mouseCursorY);
    }

    if (!names.isEmpty()) {
        overlay.updateOverlayText(Overlay::OverlayCursorUI, names.join(QStringLiteral(" · ")).toUtf8());
    }
    overlay.setOverlayState(Overlay::OverlayCursorUI, !names.isEmpty());
}

void SdlInputHandler::updateGamepadMouseButton(GamepadState& state, int button, bool pressed)
{
    const int flag = 1 << button;
    if (bool(state.mouseButtons & flag) == pressed) {
        return;
    }

    state.mouseButtons ^= flag;
    // Each controller holds its own button state, but the host has one mouse.
    for (const auto& pad : m_GamepadState) {
        if (&pad != &state && (pad.mouseButtons & flag)) {
            return;
        }
    }
    LiSendMouseButtonEvent(pressed ? BUTTON_ACTION_PRESS : BUTTON_ACTION_RELEASE, button);
}

void SdlInputHandler::handleGamepadMouseButton(GamepadState& state, int button, bool pressed)
{
    const int flag = k_ButtonMap[button];
    if (pressed) {
        // Trigger the shortcut on release only if the bumper was pressed alone.
        // This leaves the existing two-bumper quit and stats combinations intact.
        state.windowSwitchButton = (flag == LB_FLAG || flag == RB_FLAG) && state.buttons == flag ? flag : 0;
    }

    if (m_GamepadMouseMenuOwner == &state) {
        state.windowSwitchButton = 0;
        if (!pressed) {
            return;
        }

        switch (button) {
        case SDL_CONTROLLER_BUTTON_GUIDE:
        case SDL_CONTROLLER_BUTTON_B:
            closeGamepadMouseMenu();
            break;
        case SDL_CONTROLLER_BUTTON_DPAD_UP:
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: {
            const int step = button == SDL_CONTROLLER_BUTTON_DPAD_UP ? -1 : 1;
            m_GamepadMouseMenuSelection =
                    (m_GamepadMouseMenuSelection + step + Overlay::MouseMenuActionCount) % Overlay::MouseMenuActionCount;
            const auto elapsed = SDL_GetTicks() - m_GamepadMouseMenuStarted;
            updateGamepadMouseMenu(m_GamepadMouseMenuAnimating ? qMin(1.0f, float(elapsed) / MouseMenuAnimationMs) : 1.0f);
            break;
        }
        case SDL_CONTROLLER_BUTTON_A:
            switch (m_GamepadMouseMenuSelection) {
            case Overlay::MouseMenuDebug: {
                closeGamepadMouseMenu();
                auto& overlays = Session::get()->getOverlayManager();
                overlays.setOverlayState(Overlay::OverlayDebug, !overlays.isOverlayEnabled(Overlay::OverlayDebug));
                break;
            }
            case Overlay::MouseMenuReturnToMoonlight:
                closeGamepadMouseMenu();
                requestStreamExit();
                break;
            case Overlay::MouseMenuReturnToGamepad:
                setGamepadMouseMode(state, false);
                break;
            case Overlay::MouseMenuSendCtrlAltDelete:
                closeGamepadMouseMenu();
                sendGamepadShortcut(0x2E, MODIFIER_CTRL | MODIFIER_ALT | MODIFIER_EXTENDED);
                break;
            case Overlay::MouseMenuSendWinR:
                closeGamepadMouseMenu();
                sendGamepadShortcut('R', MODIFIER_META);
                break;
            }
            break;
        }
        return;
    }

    if (button == SDL_CONTROLLER_BUTTON_GUIDE && pressed && m_GamepadMouseMenuOwner == nullptr) {
        releaseWindowSwitchAlt();
        for (int mouseButton = BUTTON_LEFT; mouseButton <= BUTTON_MIDDLE; mouseButton++) {
            updateGamepadMouseButton(state, mouseButton, false);
        }
        m_GamepadMouseMenuOwner = &state;
        m_GamepadMouseMenuSelection = Overlay::MouseMenuReturnToGamepad;
        m_GamepadMouseMenuStarted = SDL_GetTicks();
        m_GamepadMouseMenuAnimating = true;
        updateGamepadMouseMenu(0.0f);
        return;
    }

    switch (button) {
    case SDL_CONTROLLER_BUTTON_A:
        updateGamepadMouseButton(state, BUTTON_LEFT, pressed);
        break;
    case SDL_CONTROLLER_BUTTON_B:
        updateGamepadMouseButton(state, BUTTON_RIGHT, pressed);
        break;
    case SDL_CONTROLLER_BUTTON_X:
        updateGamepadMouseButton(state, BUTTON_MIDDLE, pressed);
        break;
    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER:
    case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER:
        if (!pressed && state.windowSwitchButton == flag) {
            state.windowSwitchButton = 0;
            switchHostWindow(button == SDL_CONTROLLER_BUTTON_LEFTSHOULDER);
            m_WindowSwitchDeadline = SDL_GetTicks() + WindowSwitchDelayMs;
        }
        break;
    case SDL_CONTROLLER_BUTTON_DPAD_UP:
    case SDL_CONTROLLER_BUTTON_DPAD_DOWN:
        if (pressed) {
            LiSendScrollEvent(button == SDL_CONTROLLER_BUTTON_DPAD_UP ? 1 : -1);
        }
        break;
    case SDL_CONTROLLER_BUTTON_DPAD_LEFT:
    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:
        if (pressed) {
            LiSendHScrollEvent(button == SDL_CONTROLLER_BUTTON_DPAD_RIGHT ? 1 : -1);
        }
        break;
    }
}

void SdlInputHandler::closeGamepadMouseMenu()
{
    m_GamepadMouseMenuOwner = nullptr;
    m_GamepadMouseMenuAnimating = false;
    Session::get()->getOverlayManager().setOverlayState(Overlay::OverlayMouseMenu, false);
}

void SdlInputHandler::updateGamepadMouseMenu(float progress)
{
    Session::get()->getOverlayManager().updateMouseMenu(controllerName(*m_GamepadMouseMenuOwner),
                                                        Overlay::MouseMenuAction(m_GamepadMouseMenuSelection),
                                                        progress);
}

int SdlInputHandler::updateGamepadMouse()
{
    const Uint32 now = SDL_GetTicks();
    int waitMs = 1000;
    if (m_GamepadMouseCount != 0) {
        const bool hostTick = SDL_TICKS_PASSED(now, m_NextGamepadMouseTick);
        const Uint32 cursorElapsed = now - m_LastGamepadCursorTick;
        const bool cursorTick = m_GamepadMouseCount > 1 && cursorElapsed >= GamepadCursorFrameMs;
        if (hostTick || cursorTick) {
            // Use a 1080p reference size so local movement has the same range on a TV or a small window.
            const float cursorStep = float(qMin(cursorElapsed, Uint32(MOUSE_EMULATION_POLLING_INTERVAL))) /
                                     MOUSE_EMULATION_POLLING_INTERVAL;
            auto& overlay = Session::get()->getOverlayManager();
            for (int slot = 0; slot < MAX_GAMEPADS; slot++) {
                auto& pad = m_GamepadState[slot];
                if (pad.mouseEmulation && &pad != m_GamepadMouseMenuOwner) {
                    const auto delta = gamepadMouseDelta(pad);
                    if (hostTick && (delta.x || delta.y)) {
                        LiSendMouseMoveEvent(short(delta.x), short(delta.y));
                    }
                    if (cursorTick && (delta.x || delta.y)) {
                        pad.mouseCursorX = qBound(0.0f, pad.mouseCursorX + delta.x * cursorStep / 1920, 1.0f);
                        pad.mouseCursorY = qBound(0.0f, pad.mouseCursorY + delta.y * cursorStep / 1080, 1.0f);
                        overlay.updateGamepadCursor(slot, true, pad.mouseCursorX, pad.mouseCursorY);
                    }
                }
            }
        }
        if (hostTick) {
            m_NextGamepadMouseTick = now + MOUSE_EMULATION_POLLING_INTERVAL;
        }
        waitMs = int(m_NextGamepadMouseTick - now);
        if (m_GamepadMouseCount > 1) {
            if (cursorTick) {
                m_LastGamepadCursorTick = now;
            }
            waitMs = qMin(waitMs, GamepadCursorFrameMs - int(now - m_LastGamepadCursorTick));
        }
    }
    if (m_GamepadMouseMenuAnimating) {
        const Uint32 elapsed = now - m_GamepadMouseMenuStarted;
        const float progress = qMin(1.0f, float(elapsed / MouseMenuFrameMs * MouseMenuFrameMs) / MouseMenuAnimationMs);
        updateGamepadMouseMenu(progress);
        m_GamepadMouseMenuAnimating = progress < 1.0f;
        waitMs = qMin(waitMs, MouseMenuFrameMs - int(elapsed % MouseMenuFrameMs));
    }
    if (m_WindowSwitchAltDown) {
        if (SDL_TICKS_PASSED(now, m_WindowSwitchDeadline)) {
            releaseWindowSwitchAlt();
        }
        else {
            waitMs = qMin(waitMs, int(m_WindowSwitchDeadline - now));
        }
    }
    return waitMs;
}

#if SDL_VERSION_ATLEAST(2, 0, 14)

void SdlInputHandler::handleControllerSensorEvent(SDL_ControllerSensorEvent* event)
{
    GamepadState* state = findStateForGamepad(event->which);
    if (state == NULL) {
        return;
    }

    switch (event->sensor) {
    case SDL_SENSOR_ACCEL:
        if (state->accelReportPeriodMs &&
                SDL_TICKS_PASSED(event->timestamp, state->lastAccelEventTime + state->accelReportPeriodMs) &&
                memcmp(event->data, state->lastAccelEventData, sizeof(event->data)) != 0) {
            memcpy(state->lastAccelEventData, event->data, sizeof(event->data));
            state->lastAccelEventTime = event->timestamp;

            LiSendControllerMotionEvent((uint8_t)state->index, LI_MOTION_TYPE_ACCEL, event->data[0], event->data[1], event->data[2]);
        }
        break;
    case SDL_SENSOR_GYRO:
        if (state->gyroReportPeriodMs &&
                SDL_TICKS_PASSED(event->timestamp, state->lastGyroEventTime + state->gyroReportPeriodMs) &&
                memcmp(event->data, state->lastGyroEventData, sizeof(event->data)) != 0) {
            memcpy(state->lastGyroEventData, event->data, sizeof(event->data));
            state->lastGyroEventTime = event->timestamp;

            // Convert rad/s to deg/s
            LiSendControllerMotionEvent((uint8_t)state->index, LI_MOTION_TYPE_GYRO,
                                        event->data[0] * 57.2957795f,
                                        event->data[1] * 57.2957795f,
                                        event->data[2] * 57.2957795f);
        }
        break;
    }
}

void SdlInputHandler::handleControllerTouchpadEvent(SDL_ControllerTouchpadEvent* event)
{
    GamepadState* state = findStateForGamepad(event->which);
    if (state == NULL) {
        return;
    }

    uint8_t eventType;
    switch (event->type) {
    case SDL_CONTROLLERTOUCHPADDOWN:
        eventType = LI_TOUCH_EVENT_DOWN;
        break;
    case SDL_CONTROLLERTOUCHPADUP:
        eventType = LI_TOUCH_EVENT_UP;
        break;
    case SDL_CONTROLLERTOUCHPADMOTION:
        eventType = LI_TOUCH_EVENT_MOVE;
        break;
    default:
        return;
    }

    LiSendControllerTouchEvent2((uint8_t)state->index, eventType,
                                (uint8_t)event->touchpad, event->finger,
                                event->x, event->y, event->pressure);
}

#endif

#if SDL_VERSION_ATLEAST(2, 24, 0)

void SdlInputHandler::handleJoystickBatteryEvent(SDL_JoyBatteryEvent* event)
{
    GamepadState* state = findStateForGamepad(event->which);
    if (state == NULL) {
        return;
    }

    sendGamepadBatteryState(state, event->level);
}

#endif

void SdlInputHandler::reconcileGamepadMask()
{
    if (!m_MultiController) {
        return;
    }

    // Wait until all queued controller arrival events have been processed before
    // pruning any pre-populated bits from m_GamepadMask.
    SDL_Event pendingAdd;
    if (SDL_PeepEvents(&pendingAdd, 1, SDL_PEEKEVENT, SDL_CONTROLLERDEVICEADDED, SDL_CONTROLLERDEVICEADDED) != 0) {
        return;
    }

    int actualMask = 0;
    for (int i = 0; i < MAX_GAMEPADS; i++) {
        if (m_GamepadState[i].controller != nullptr) {
            actualMask |= (1 << m_GamepadState[i].index);
        }
    }

    int staleMask = m_GamepadMask & ~actualMask;
    if (staleMask != 0) {
        m_GamepadMask = actualMask;
        for (int i = 0; i < MAX_GAMEPADS; i++) {
            if (staleMask & (1 << i)) {
                SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                            "Clearing stale gamepad %d from mask",
                            i);
                LiSendMultiControllerEvent(i, m_GamepadMask,
                                           0, 0, 0, 0, 0, 0, 0);
            }
        }
    }
}

void SdlInputHandler::handleControllerDeviceAdded(SDL_ControllerDeviceEvent* event)
{
    GamepadState* state;
    int i;
    const char* name;
    SDL_GameController* controller;
    const char* mapping;
    char guidStr[33];
    uint32_t hapticCaps;

    controller = SDL_GameControllerOpen(event->which);
    if (controller == NULL) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "Failed to open gamepad: %s",
                     SDL_GetError());
        return;
    }

    // SDL_CONTROLLERDEVICEADDED can be reported multiple times for the same
    // gamepad in rare cases, because SDL doesn't fixup the device index in
    // the SDL_CONTROLLERDEVICEADDED event if an unopened gamepad disappears
    // before we've processed the add event.
    for (int i = 0; i < MAX_GAMEPADS; i++) {
        if (m_GamepadState[i].controller == controller) {
            // We already have this controller open in a slot. This can happen
            // if a stale device index in a queued ADD event resolves to a
            // different physical device that we've already opened. Reconcile
            // by closing the duplicate handle and keeping the existing slot.
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "Received duplicate add event for controller index: %d (already in slot %d)",
                        event->which, i);
            SDL_GameControllerClose(controller);
            return;
        }
    }

    // Get the device GUID for the ignore-list check and identity fallback
    SDL_JoystickGetGUIDString(SDL_JoystickGetGUID(SDL_GameControllerGetJoystick(controller)),
                              guidStr, sizeof(guidStr));
    QString guid = QString::fromLatin1(guidStr);

    // Devices on the ignore list are dropped before we build an identity
    // key for them, so they can never claim a key or a player slot.
    // NB: getAttachedGamepadMask() performs these checks in the same order
    // so both paths agree on the identity key and the slot of every pad.
    if (m_IgnoreDeviceGuids.contains(guid, Qt::CaseInsensitive))
    {
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Skipping ignored device with GUID: %s",
                    guidStr);
        SDL_GameControllerClose(controller);
        return;
    }

    // Build a per-device identity key. Unlike the GUID, this can tell two
    // controllers apart when they report identical VID/PID (for example,
    // Bluetooth Xbox controllers on xpadneo, where every pad has the same
    // fake IDs and SDL builds the same GUID for all of them).
    GamepadIdentityValues identity = GamepadIdentity::query(SDL_GameControllerGetJoystick(controller));
    QSet<QString> usedKeys;
    for (int j = 0; j < MAX_GAMEPADS; j++) {
        if (m_GamepadState[j].controller != NULL) {
            usedKeys.insert(QString::fromLatin1(m_GamepadState[j].identityKey));
        }
    }
    QString deviceKey = GamepadIdentity::buildKey(identity, usedKeys, guid);

    // Controllers the user disconnected from the controller sidebar must
    // never be assigned a player slot, because the host would otherwise
    // see them as an extra (unexpected) player.
    if (m_DisconnectedKeys.contains(deviceKey, Qt::CaseInsensitive)) {
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Skipping disconnected gamepad with key: %s",
                    deviceKey.toLatin1().constData());
        SDL_GameControllerClose(controller);
        return;
    }

    // Ask the shared slot assignment logic where this pad belongs. It uses
    // the same rules (player order -> sticky slot -> arrival order) as
    // getAttachedGamepadMask(), so the mask we reported to the host at
    // launch matches the player index we use from now on.
    bool takenSlots[MAX_GAMEPADS];
    for (int j = 0; j < MAX_GAMEPADS; j++) {
        takenSlots[j] = m_GamepadState[j].controller != NULL;
    }
    i = chooseGamepadSlot(deviceKey, guid, takenSlots);

    if (i >= MAX_GAMEPADS) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "No open gamepad slots found!");
        SDL_GameControllerClose(controller);
        return;
    }

    // Remember the identity key -> slot mapping for sticky assignment on re-add
    if (m_MultiController) {
        if (usedKeys.contains(deviceKey)) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "Player %d shares a device identity with another connected gamepad; reconnect order can affect assignment",
                        i + 1);
        }
        else {
            // A second pad with the same identity still gets its own active
            // slot. It must leave the first pad's remembered slot intact.
            m_DeviceKeyToSlot[deviceKey] = i;
            recordSlotBinding(deviceKey, i);
        }
    }

    state = &m_GamepadState[i];
    qstrncpy(state->identityKey, deviceKey.toLatin1().constData(), sizeof(state->identityKey));
    if (m_MultiController) {
        state->index = i;

#if SDL_VERSION_ATLEAST(2, 0, 12)
        // This will change indicators on the controller to show the assigned
        // player index. For Xbox 360 controllers, that means updating the LED
        // ring to light up the corresponding quadrant for this player.
        SDL_GameControllerSetPlayerIndex(controller, state->index);
#endif
    }
    else {
        // Always player 1 in single controller mode
        state->index = 0;
    }

    state->controller = controller;
    state->jsId = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(state->controller));

    hapticCaps = 0;
#if SDL_VERSION_ATLEAST(2, 0, 18)
    hapticCaps |= SDL_GameControllerHasRumble(controller) ? ML_HAPTIC_GC_RUMBLE : 0;
    hapticCaps |= SDL_GameControllerHasRumbleTriggers(controller) ? ML_HAPTIC_GC_TRIGGER_RUMBLE : 0;
#elif SDL_VERSION_ATLEAST(2, 0, 9)
    // Perform a tiny rumbles to see if haptics are supported.
    // NB: We cannot use zeros for rumble intensity or SDL will not actually call the JS driver
    // and we'll get a (potentially false) success value returned.
    hapticCaps |= SDL_GameControllerRumble(controller, 1, 1, 1) == 0 ? ML_HAPTIC_GC_RUMBLE : 0;
#if SDL_VERSION_ATLEAST(2, 0, 14)
    hapticCaps |= SDL_GameControllerRumbleTriggers(controller, 1, 1, 1) == 0 ? ML_HAPTIC_GC_TRIGGER_RUMBLE : 0;
#endif
#else
    state->haptic = SDL_HapticOpenFromJoystick(SDL_GameControllerGetJoystick(state->controller));
    state->hapticEffectId = -1;
    state->hapticMethod = GAMEPAD_HAPTIC_METHOD_NONE;
    if (state->haptic != nullptr) {
        // Query for supported haptic effects
        hapticCaps = SDL_HapticQuery(state->haptic);
        hapticCaps |= SDL_HapticRumbleSupported(state->haptic) ?
                        ML_HAPTIC_SIMPLE_RUMBLE : 0;

        if ((SDL_HapticQuery(state->haptic) & SDL_HAPTIC_LEFTRIGHT) == 0) {
            if (SDL_HapticRumbleSupported(state->haptic)) {
                if (SDL_HapticRumbleInit(state->haptic) == 0) {
                    state->hapticMethod = GAMEPAD_HAPTIC_METHOD_SIMPLERUMBLE;
                }
            }
            if (state->hapticMethod == GAMEPAD_HAPTIC_METHOD_NONE) {
                SDL_HapticClose(state->haptic);
                state->haptic = nullptr;
            }
        } else {
            state->hapticMethod = GAMEPAD_HAPTIC_METHOD_LEFTRIGHT;
        }
    }
    else {
        hapticCaps = 0;
    }
#endif

    mapping = SDL_GameControllerMapping(state->controller);
    name = SDL_GameControllerName(state->controller);

    uint16_t vendorId = SDL_GameControllerGetVendor(state->controller);
    uint16_t productId = SDL_GameControllerGetProduct(state->controller);
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "Gamepad %d (player %d) is: %s (VID/PID: 0x%.4x/0x%.4x) (haptic capabilities: 0x%x) (mapping: %s -> %s)",
                i,
                state->index + 1,
                name != nullptr ? name : "<null>",
                vendorId,
                productId,
                hapticCaps,
                guidStr,
                mapping != nullptr ? mapping : "<null>");
    if (mapping != nullptr) {
        SDL_free((void*)mapping);
    }

    // Log the identity details used to tell identical-GUID controllers apart.
    // The device path also reveals the driver in use: /dev/hidrawN means
    // SDL's HIDAPI driver claimed the pad, /dev/input/eventN means evdev
    // (which is what happens for xpadneo devices on Linux).
    uint16_t productVersion = 0;
#if SDL_VERSION_ATLEAST(2, 0, 9)
    productVersion = SDL_GameControllerGetProductVersion(state->controller);
#endif
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "Gamepad %d identity: key: %s | serial: %s | uniq: %s | path: %s | instance ID: %d | product version: 0x%.4x",
                i,
                deviceKey.toLatin1().constData(),
                identity.serial.isEmpty() ? "<empty>" : identity.serial.toLatin1().constData(),
                identity.uniq.isEmpty() ? "<empty>" : identity.uniq.toLatin1().constData(),
                identity.path.isEmpty() ? "<empty>" : identity.path.toLatin1().constData(),
                (int)state->jsId,
                productVersion);

    // Add this gamepad to the gamepad mask
    if (m_MultiController) {
        // NB: Don't assert that it's unset here because we will already
        // have the mask set for initially attached gamepads to avoid confusing
        // apps running on the host.
        m_GamepadMask |= (1 << state->index);
    }
    else {
        SDL_assert(m_GamepadMask == 0x1);
    }

    SDL_JoystickPowerLevel powerLevel = SDL_JoystickCurrentPowerLevel(SDL_GameControllerGetJoystick(state->controller));

#if SDL_VERSION_ATLEAST(2, 0, 14)
    // On SDL 2.0.14 and later, we can provide enhanced controller information to the host PC
    // for it to use as a hint for the type of controller to emulate.
    uint32_t supportedButtonFlags = 0;
    for (int i = 0; i < (int)SDL_arraysize(k_ButtonMap); i++) {
        if (SDL_GameControllerHasButton(state->controller, (SDL_GameControllerButton)i)) {
            supportedButtonFlags |= k_ButtonMap[i];
        }
    }

    uint32_t capabilities = 0;
    if (SDL_GameControllerGetBindForAxis(state->controller, SDL_CONTROLLER_AXIS_TRIGGERLEFT).bindType == SDL_CONTROLLER_BINDTYPE_AXIS ||
        SDL_GameControllerGetBindForAxis(state->controller, SDL_CONTROLLER_AXIS_TRIGGERRIGHT).bindType == SDL_CONTROLLER_BINDTYPE_AXIS) {
        // We assume these are analog triggers if the binding is to an axis rather than a button
        capabilities |= LI_CCAP_ANALOG_TRIGGERS;
    }
    if (hapticCaps & ML_HAPTIC_GC_RUMBLE) {
        capabilities |= LI_CCAP_RUMBLE;
    }
    if (hapticCaps & ML_HAPTIC_GC_TRIGGER_RUMBLE) {
        capabilities |= LI_CCAP_TRIGGER_RUMBLE;
    }
    if (SDL_GameControllerGetNumTouchpads(state->controller) > 0) {
        capabilities |= LI_CCAP_TOUCHPAD;
        if (SDL_GameControllerGetNumTouchpads(state->controller) > 1) {
            capabilities |= LI_CCAP_DUAL_TOUCHPAD;
        }
    }
    if (SDL_GameControllerHasSensor(state->controller, SDL_SENSOR_ACCEL)) {
        capabilities |= LI_CCAP_ACCEL;
    }
    if (SDL_GameControllerHasSensor(state->controller, SDL_SENSOR_GYRO)) {
        capabilities |= LI_CCAP_GYRO;
    }
    if (powerLevel != SDL_JOYSTICK_POWER_UNKNOWN || SDL_VERSION_ATLEAST(2, 24, 0)) {
        capabilities |= LI_CCAP_BATTERY_STATE;
    }
    if (SDL_GameControllerHasLED(state->controller)) {
        capabilities |= LI_CCAP_RGB_LED;
    }

    uint8_t type;
    switch (SDL_GameControllerGetType(state->controller)) {
    case SDL_CONTROLLER_TYPE_XBOX360:
    case SDL_CONTROLLER_TYPE_XBOXONE:
        type = LI_CTYPE_XBOX;
        break;
    case SDL_CONTROLLER_TYPE_PS3:
    case SDL_CONTROLLER_TYPE_PS4:
    case SDL_CONTROLLER_TYPE_PS5:
        type = LI_CTYPE_PS;
        break;
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO:
#if SDL_VERSION_ATLEAST(2, 24, 0)
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
#endif
        type = LI_CTYPE_NINTENDO;
        break;
    default:
        // These Steam Controller VID/PID combos come from SDL's controller_list.h
        // TODO: Use SDL_GAMEPAD_TYPE_STEAM on SDL 3.6+
        if (vendorId == 0x28de) {
            switch (productId) {
            case 0x1101:
            case 0x1102:
            case 0x1105:
            case 0x1106:
            case 0x1142:
            case 0x1201:
            case 0x1202:
            case 0x1205:
            case 0x1302:
            case 0x1303:
            case 0x1304:
            case 0x1305:
                type = LI_CTYPE_STEAM;
                break;
            default:
                type = LI_CTYPE_UNKNOWN;
                break;
            }
        }
        else {
            type = LI_CTYPE_UNKNOWN;
        }
        break;
    }

    // If this is a PlayStation controller that doesn't have a touchpad button mapped,
    // we'll allow the Select+PS button combo to act as the touchpad.
    state->clickpadButtonEmulationEnabled =
#if SDL_VERSION_ATLEAST(2, 0, 14)
        SDL_GameControllerGetBindForButton(state->controller, SDL_CONTROLLER_BUTTON_TOUCHPAD).bindType == SDL_CONTROLLER_BINDTYPE_NONE &&
#endif
        type == LI_CTYPE_PS;

    LiSendControllerArrivalEvent(state->index, m_GamepadMask, type, supportedButtonFlags, capabilities);
#else

    // Send an empty event to tell the PC we've arrived
    sendGamepadState(state);
#endif

    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "Gamepad assigned: SDL instance %d, player %d, active host mask 0x%04x",
                int(state->jsId), state->index + 1, m_GamepadMask);

    // Send a power level if it's known at this time
    if (powerLevel != SDL_JOYSTICK_POWER_UNKNOWN) {
        sendGamepadBatteryState(state, powerLevel);
    }

    // Show a transient "Xbox Controller -> Player 2" overlay so players
    // immediately know which physical pad was assigned which slot.
    if (Session::get() != nullptr) {
        Session::get()->notifyControllerSlotChanged(m_MultiController ? state->index : -1,
                                                    name != nullptr ? QString::fromUtf8(name) : QString(),
                                                    true);
    }
}

void SdlInputHandler::handleControllerDeviceRemoved(SDL_ControllerDeviceEvent* event)
{
    GamepadState* state = findStateForGamepad(event->which);
    if (state != NULL) {
        if (state->mouseEmulation) {
            setGamepadMouseMode(*state, false);
        }

        // Remember the identity key and name before closing the controller
        // so we can clear the sticky mapping and notify the overlay. The
        // key tells identical-GUID devices apart.
        QString deviceKey = QString::fromLatin1(state->identityKey);
        const char* removedName = SDL_GameControllerName(state->controller);
        QString removedNameString = removedName != nullptr ? QString::fromUtf8(removedName) : QString();
        int removedIndex = state->index;

        SDL_GameControllerClose(state->controller);

#if !SDL_VERSION_ATLEAST(2, 0, 9)
        if (state->haptic != nullptr) {
            SDL_HapticClose(state->haptic);
        }
#endif

        // Remove this from the gamepad mask in MC-mode
        if (m_MultiController) {
            SDL_assert(m_GamepadMask & (1 << state->index));
            m_GamepadMask &= ~(1 << state->index);

            // Clear the sticky identity key->slot mapping for this device.
            // Only remove the mapping if it points to the slot being freed,
            // in case a different device has since claimed that key's slot.
            if (m_DeviceKeyToSlot.value(deviceKey) == state->index) {
                m_DeviceKeyToSlot.remove(deviceKey);
            }
        }
        else {
            SDL_assert(m_GamepadMask == 0x1);
        }

        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Gamepad removed: SDL instance %d, player %d, active host mask 0x%04x",
                    int(state->jsId), state->index + 1, m_GamepadMask);

        // Send a final event to let the PC know this gamepad is gone
        LiSendMultiControllerEvent(state->index, m_GamepadMask,
                                   0, 0, 0, 0, 0, 0, 0);

        // Clear all remaining state from this slot
        SDL_memset(state, 0, sizeof(*state));

        // Show a transient notification so players know which pad went
        // away (and which player slot it held).
        if (Session::get() != nullptr) {
            Session::get()->notifyControllerSlotChanged(m_MultiController ? removedIndex : -1,
                                                        removedNameString,
                                                        false);
        }
    }
}

void SdlInputHandler::handleControllerDeviceEvent(SDL_ControllerDeviceEvent* event)
{
    if (event->type == SDL_CONTROLLERDEVICEADDED) {
        handleControllerDeviceAdded(event);
    }
    else if (event->type == SDL_CONTROLLERDEVICEREMAPPED) {
        auto state = findStateForGamepad(event->which);
        if (state != nullptr) {
            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Gamepad remapped: SDL instance %d, player %d",
                        int(state->jsId), state->index + 1);
        }
    }
    else if (event->type == SDL_CONTROLLERDEVICEREMOVED) {
        handleControllerDeviceRemoved(event);
    }

    reconcileGamepadMask();
}

void SdlInputHandler::handleJoystickArrivalEvent(SDL_JoyDeviceEvent* event)
{
    SDL_assert(event->type == SDL_JOYDEVICEADDED);

    if (!SDL_IsGameController(event->which)) {
        char guidStr[33];
        SDL_JoystickGetGUIDString(SDL_JoystickGetDeviceGUID(event->which),
                                  guidStr, sizeof(guidStr));
        const char* name = SDL_JoystickNameForIndex(event->which);
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "Joystick discovered with no mapping: %s %s",
                    name ? name : "<UNKNOWN>",
                    guidStr);
        SDL_Joystick* joy = SDL_JoystickOpen(event->which);
        if (joy != nullptr) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "Number of axes: %d | Number of buttons: %d | Number of hats: %d",
                        SDL_JoystickNumAxes(joy), SDL_JoystickNumButtons(joy),
                        SDL_JoystickNumHats(joy));
            SDL_JoystickClose(joy);
        }
        else {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "Unable to open joystick for query: %s",
                        SDL_GetError());
        }
    }
}

void SdlInputHandler::rumble(unsigned short controllerNumber, unsigned short lowFreqMotor, unsigned short highFreqMotor)
{
    // Make sure the controller number is within our supported count
    if (controllerNumber >= MAX_GAMEPADS) {
        return;
    }

    for (int i = 0; i < MAX_GAMEPADS; i++) {
        if (m_GamepadState[i].controller == nullptr || m_GamepadState[i].index != controllerNumber) {
            continue;
        }

#if SDL_VERSION_ATLEAST(2, 0, 9)
        SDL_GameControllerRumble(m_GamepadState[i].controller, lowFreqMotor, highFreqMotor, 30000);
#else
        // Check if the controller supports haptics (and if the controller exists at all)
        SDL_Haptic* haptic = m_GamepadState[i].haptic;
        if (haptic == nullptr) {
            continue;
        }

        // Stop the last effect we played
        if (m_GamepadState[i].hapticMethod == GAMEPAD_HAPTIC_METHOD_LEFTRIGHT) {
            if (m_GamepadState[i].hapticEffectId >= 0) {
                SDL_HapticDestroyEffect(haptic, m_GamepadState[i].hapticEffectId);
                m_GamepadState[i].hapticEffectId = -1;
            }
        } else if (m_GamepadState[i].hapticMethod == GAMEPAD_HAPTIC_METHOD_SIMPLERUMBLE) {
            SDL_HapticRumbleStop(haptic);
        }

        // If this callback is telling us to stop both motors, don't bother queuing a new effect
        if (lowFreqMotor == 0 && highFreqMotor == 0) {
            continue;
        }

        if (m_GamepadState[i].hapticMethod == GAMEPAD_HAPTIC_METHOD_LEFTRIGHT) {
            SDL_HapticEffect effect;
            SDL_memset(&effect, 0, sizeof(effect));
            effect.type = SDL_HAPTIC_LEFTRIGHT;

            // The effect should last until we are instructed to stop or change it
            effect.leftright.length = SDL_HAPTIC_INFINITY;

            // SDL haptics range from 0-32767 but XInput uses 0-65535, so divide by 2 to correct for SDL's scaling
            effect.leftright.large_magnitude = lowFreqMotor / 2;
            effect.leftright.small_magnitude = highFreqMotor / 2;

            // Play the new effect
            m_GamepadState[i].hapticEffectId = SDL_HapticNewEffect(haptic, &effect);
            if (m_GamepadState[i].hapticEffectId >= 0) {
                SDL_HapticRunEffect(haptic, m_GamepadState[i].hapticEffectId, 1);
            }
        } else if (m_GamepadState[i].hapticMethod == GAMEPAD_HAPTIC_METHOD_SIMPLERUMBLE) {
            SDL_HapticRumblePlay(haptic,
                                 std::min(1.0, (GAMEPAD_HAPTIC_SIMPLE_HIFREQ_MOTOR_WEIGHT*highFreqMotor +
                                                GAMEPAD_HAPTIC_SIMPLE_LOWFREQ_MOTOR_WEIGHT*lowFreqMotor) / 65535.0),
                                 SDL_HAPTIC_INFINITY);
        }
#endif
    }
}

void SdlInputHandler::rumbleTriggers(uint16_t controllerNumber, uint16_t leftTrigger, uint16_t rightTrigger)
{
    // Make sure the controller number is within our supported count
    if (controllerNumber >= MAX_GAMEPADS) {
        return;
    }

#if SDL_VERSION_ATLEAST(2, 0, 14)
    for (int i = 0; i < MAX_GAMEPADS; i++) {
        if (m_GamepadState[i].controller != nullptr && m_GamepadState[i].index == controllerNumber) {
            SDL_GameControllerRumbleTriggers(m_GamepadState[i].controller, leftTrigger, rightTrigger, 30000);
        }
    }
#endif
}

void SdlInputHandler::setMotionEventState(uint16_t controllerNumber, uint8_t motionType, uint16_t reportRateHz)
{
    // Make sure the controller number is within our supported count
    if (controllerNumber >= MAX_GAMEPADS) {
        return;
    }

    uint16_t reportRateHzLimit;
    if (Utils::getEnvironmentVariableOverride("SENSOR_REPORT_RATE_LIMIT_HZ", &reportRateHzLimit) &&
        reportRateHz > reportRateHzLimit) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "Sensor report rate limited to %u Hz by environment variable",
                    reportRateHzLimit);
        reportRateHz = reportRateHzLimit;
    }

#if SDL_VERSION_ATLEAST(2, 0, 14)
    SDL_SensorType sensorType;
    switch (motionType) {
    case LI_MOTION_TYPE_ACCEL:
        sensorType = SDL_SENSOR_ACCEL;
        break;
    case LI_MOTION_TYPE_GYRO:
        sensorType = SDL_SENSOR_GYRO;
        break;
    default:
        return;
    }

    uint32_t reportPeriodMs = reportRateHz ? SDL_max(1000U / reportRateHz, 1U) : 0;
    bool sensorEnabled = false;

    for (int i = 0; i < MAX_GAMEPADS; i++) {
        if (m_GamepadState[i].controller == nullptr || m_GamepadState[i].index != controllerNumber) {
            continue;
        }

        if (!SDL_GameControllerHasSensor(m_GamepadState[i].controller, sensorType)) {
            continue;
        }

        // Only enable motion sensors on a single controller per index to avoid
        // streaming conflicting interleaved sensor readings to the host.
        bool shouldEnable = reportRateHz != 0 && !sensorEnabled;
        if (shouldEnable && SDL_GameControllerSetSensorEnabled(m_GamepadState[i].controller, sensorType, SDL_TRUE) == 0) {
            if (motionType == LI_MOTION_TYPE_ACCEL) {
                m_GamepadState[i].accelReportPeriodMs = reportPeriodMs;
            }
            else {
                m_GamepadState[i].gyroReportPeriodMs = reportPeriodMs;
            }
            sensorEnabled = true;
        }
        else {
            if (motionType == LI_MOTION_TYPE_ACCEL) {
                m_GamepadState[i].accelReportPeriodMs = 0;
            }
            else {
                m_GamepadState[i].gyroReportPeriodMs = 0;
            }
            SDL_GameControllerSetSensorEnabled(m_GamepadState[i].controller, sensorType, SDL_FALSE);
        }
    }
#endif
}

void SdlInputHandler::setControllerLED(uint16_t controllerNumber, uint8_t r, uint8_t g, uint8_t b)
{
    // Make sure the controller number is within our supported count
    if (controllerNumber >= MAX_GAMEPADS) {
        return;
    }

#if SDL_VERSION_ATLEAST(2, 0, 14)
    for (int i = 0; i < MAX_GAMEPADS; i++) {
        if (m_GamepadState[i].controller != nullptr && m_GamepadState[i].index == controllerNumber) {
            SDL_GameControllerSetLED(m_GamepadState[i].controller, r, g, b);
        }
    }
#endif
}

void SdlInputHandler::setAdaptiveTriggers(uint16_t controllerNumber, DualSenseOutputReport *report){

#if SDL_VERSION_ATLEAST(2, 0, 16)
    // Make sure the controller number is within our supported count
    if (controllerNumber < MAX_GAMEPADS) {
        for (int i = 0; i < MAX_GAMEPADS; i++) {
            if (m_GamepadState[i].controller != nullptr &&
                m_GamepadState[i].index == controllerNumber &&
                SDL_GameControllerGetType(m_GamepadState[i].controller) == SDL_CONTROLLER_TYPE_PS5) {
                SDL_GameControllerSendEffect(m_GamepadState[i].controller, report, sizeof(*report));
            }
        }
    }
#endif

    SDL_free(report);
}

QString SdlInputHandler::getUnmappedGamepads()
{
    QString ret;

    // UI navigation already loaded the mapping database during normal startup.
    const bool alreadyInitialized = SDL_WasInit(SDL_INIT_GAMECONTROLLER) != 0;
    if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) != 0) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) failed: %s",
                     SDL_GetError());
        return ret;
    }

    if (!alreadyInitialized) {
        MappingManager mappingManager;
        mappingManager.applyMappings();
    }

    int numJoysticks = SDL_NumJoysticks();
    for (int i = 0; i < numJoysticks; i++) {
        if (!SDL_IsGameController(i)) {
            char guidStr[33];
            SDL_JoystickGetGUIDString(SDL_JoystickGetDeviceGUID(i),
                                      guidStr, sizeof(guidStr));
            const char* name = SDL_JoystickNameForIndex(i);
            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                        "Unmapped joystick: %s %s",
                        name ? name : "<UNKNOWN>",
                        guidStr);
            SDL_Joystick* joy = SDL_JoystickOpen(i);
            if (joy != nullptr) {
                int numButtons = SDL_JoystickNumButtons(joy);
                int numHats = SDL_JoystickNumHats(joy);
                int numAxes = SDL_JoystickNumAxes(joy);

                SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                            "Number of axes: %d | Number of buttons: %d | Number of hats: %d",
                            numAxes, numButtons, numHats);

                if ((numAxes >= 4 && numAxes <= 8) && numButtons >= 8 && numHats <= 1) {
                    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                                "Joystick likely to be an unmapped game controller");
                    if (!ret.isEmpty()) {
                        ret += ", ";
                    }

                    ret += name;
                }

                SDL_JoystickClose(joy);
            }
            else {
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                            "Unable to open joystick for query: %s",
                            SDL_GetError());
            }
        }
    }

    SDL_QuitSubSystem(SDL_INIT_GAMECONTROLLER);

    // Flush stale events so they aren't processed by the main session event loop
    SDL_FlushEvents(SDL_JOYDEVICEADDED, SDL_JOYDEVICEREMOVED);
    SDL_FlushEvents(SDL_CONTROLLERDEVICEADDED, SDL_CONTROLLERDEVICEREMAPPED);

    return ret;
}

// Looks up a learned slot binding ("identityKey<US>slot") for the given key
// and returns the slot, or -1 if no valid binding exists. Bindings created
// by older versions of this code used GUIDs as the key, so GUID-based
// fallback matching is handled by the caller via m_PlayerOrder.
static int slotForBinding(const QStringList& bindings, const QString& deviceKey)
{
    const QChar sep('\x1f');
    for (const QString& binding : bindings) {
        int idx = binding.lastIndexOf(sep);
        if (idx > 0 && binding.left(idx).compare(deviceKey, Qt::CaseInsensitive) == 0) {
            bool ok = false;
            int slot = binding.mid(idx + 1).toInt(&ok);
            if (ok && slot >= 0 && slot < MAX_GAMEPADS) {
                return slot;
            }
        }
    }

    return -1;
}

int SdlInputHandler::chooseGamepadSlot(const QString& deviceKey, const QString& guid,
                                       const bool takenSlots[MAX_GAMEPADS]) const
{
    if (m_MultiController) {
        // 1. Preferred slot from the user-configured player order. Entries are
        // stored as identity keys, but older data used GUIDs, so match those
        // too. Note that two pads can share a GUID: the first one to arrive
        // claims the slot and the second falls through to the next rule.
        int preferredIndex = m_PlayerOrder.indexOf(deviceKey, Qt::CaseInsensitive);
        if (preferredIndex < 0) {
            preferredIndex = m_PlayerOrder.indexOf(guid, Qt::CaseInsensitive);
        }
        if (preferredIndex >= 0 && preferredIndex < MAX_GAMEPADS &&
                !takenSlots[preferredIndex]) {
            return preferredIndex;
        }

        // 2. Sticky slot from a previous connection of this exact physical
        // device during this session (identity key -> slot mapping)
        if (m_DeviceKeyToSlot.contains(deviceKey)) {
            int stickySlot = m_DeviceKeyToSlot.value(deviceKey);
            if (stickySlot >= 0 && stickySlot < MAX_GAMEPADS &&
                    !takenSlots[stickySlot]) {
                return stickySlot;
            }
        }

        // 3. Slot learned in a previous session (persisted identity key ->
        // slot binding). This makes player indices stick across app restarts
        // with zero configuration.
        int learnedSlot = slotForBinding(m_SlotBindings, deviceKey);
        if (learnedSlot >= 0 && !takenSlots[learnedSlot]) {
            return learnedSlot;
        }
    }

    // 4. First free slot (arrival order fallback)
    for (int i = 0; i < MAX_GAMEPADS; i++) {
        if (!takenSlots[i]) {
            return i;
        }
    }

    return MAX_GAMEPADS;
}

void SdlInputHandler::recordSlotBinding(const QString& deviceKey, int slot)
{
    const QChar sep('\x1f');
    QString slotString = QString::number(slot);
    QString entry = deviceKey + sep + slotString;

    // If this binding is already known and up to date, keep everything as-is
    // (including its position in the eviction order) to avoid pointless
    // settings writes on every stream start.
    QStringList updated;
    for (const QString& binding : m_SlotBindings) {
        int idx = binding.lastIndexOf(sep);
        if (idx > 0 && binding.left(idx).compare(deviceKey, Qt::CaseInsensitive) == 0) {
            if (binding.mid(idx + 1) == slotString) {
                return;
            }

            // Drop the stale entry; the new binding is appended below so the
            // most recently used bindings survive eviction the longest.
            continue;
        }
        updated.append(binding);
    }
    updated.append(entry);

    // Keep the learned table small; evict the oldest bindings first
    while (updated.count() > 16) {
        updated.removeFirst();
    }

    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "Learning gamepad slot binding: key: %s -> slot %d",
                deviceKey.toLatin1().constData(),
                slot);

    m_SlotBindings = updated;
    m_Preferences->gamepadSlotBindings = updated;
    m_Preferences->save();
}

int SdlInputHandler::getAttachedGamepadMask()
{
    int mask;
    bool takenSlots[MAX_GAMEPADS];

    if (!m_MultiController) {
        // Player 1 is always present in non-MC mode
        return 0x1;
    }

    mask = 0;
    memset(takenSlots, 0, sizeof(takenSlots));

    // Let SDL scan for hotplugged/removed devices so the device list is
    // up to date. Controllers that were plugged in or unplugged while we
    // were connecting must be reflected in the mask we send to the host.
    // This mirrors getConnectedGamepadsDetailed() in the UI.
    SDL_JoystickUpdate();

    // Simulate the exact slot assignment that handleControllerDeviceEvent()
    // will perform when SDL delivers the device-added events, so the mask we
    // report for startup matches the player indices the pads will receive.
    int numJoysticks = SDL_NumJoysticks();
    QSet<QString> usedKeys;
    for (int i = 0; i < numJoysticks; i++) {
        if (SDL_IsGameController(i)) {
            char guidStr[33];
            SDL_JoystickGetGUIDString(SDL_JoystickGetDeviceGUID(i),
                                      guidStr, sizeof(guidStr));
            QString guid = QString::fromLatin1(guidStr);

            // Ignored devices are skipped before their identity key is
            // computed (identical to handleControllerDeviceEvent()), so they
            // can never claim a key from another pad.
            if (m_IgnoreDeviceGuids.contains(guid, Qt::CaseInsensitive)) {
                continue;
            }

            // Compute the same per-device identity key that
            // handleControllerDeviceEvent() will use for slot assignment.
            QString deviceKey = GamepadIdentity::keyForDeviceIndex(i, usedKeys);

            // Disconnected controllers are excluded from the mask entirely:
            // the host must not be told that an extra player exists.
            if (m_DisconnectedKeys.contains(deviceKey, Qt::CaseInsensitive)) {
                continue;
            }

            usedKeys.insert(deviceKey);

            int slot = chooseGamepadSlot(deviceKey, guid, takenSlots);
            if (slot >= MAX_GAMEPADS) {
                break;
            }

            takenSlots[slot] = true;
            mask |= (1 << slot);
        }
    }

    return mask;
}

void SdlInputHandler::refreshAttachedGamepads()
{
    // Re-evaluate the gamepad mask from the device list as it exists right
    // now. The mask captured when this handler was constructed can be stale
    // if a controller was plugged in or unplugged while we were connecting,
    // which would leave the host believing in a player that never shows up
    // (or missing one that does).
    if (m_MultiController) {
        bool anySlotOccupied = false;
        for (int i = 0; i < MAX_GAMEPADS; i++) {
            if (m_GamepadState[i].controller != NULL) {
                anySlotOccupied = true;
                break;
            }
        }

        if (!anySlotOccupied) {
            m_GamepadMask = getAttachedGamepadMask();
        }
    }

    // Flush any stale controller device events that we queued before we
    // entered the session event loop. These events contain device indices
    // that may no longer be valid after SDL_JoystickDetect() runs during
    // the connection handshake.
    SDL_FlushEvent(SDL_CONTROLLERDEVICEADDED);
    SDL_FlushEvent(SDL_CONTROLLERDEVICEREMOVED);

    // Re-scan for currently attached gamepads and synthesize ADD events
    // for each one. This ensures the device index (which) is valid at
    // the time we call SDL_GameControllerOpen().
    int numJoysticks = SDL_NumJoysticks();
    for (int i = 0; i < numJoysticks; i++) {
        if (SDL_IsGameController(i)) {
            // Create a synthetic device-added event with the current valid index
            SDL_Event event;
            SDL_zero(event);
            event.type = SDL_CONTROLLERDEVICEADDED;
            event.cdevice.timestamp = SDL_GetTicks();
            event.cdevice.which = i;
            SDL_PushEvent(&event);
        }
    }
}
