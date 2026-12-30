#pragma once

#include <QString>
#include <QByteArray>
#include <QMutex>

#include <atomic>
#include <string>

#include "SDL_compat.h"
#include <SDL_ttf.h>

namespace Overlay {

constexpr int MouseMenuTopMargin = 24;
constexpr int MaxGamepadCursors = 16;

enum OverlayType {
    OverlayDebug,
    OverlayStatusUpdate,
    OverlayCursorUI,
    // Transient notification showing which player slot a controller was
    // assigned to (or that it went away) when gamepads come and go
    // mid-stream. Rendered top-center and auto-hidden by the session.
    OverlayPlayerUI,
    OverlayMouseMenu,
    OverlayGamepadCursorFirst,
    OverlayMax = OverlayGamepadCursorFirst + MaxGamepadCursors
};

constexpr bool isGamepadCursor(int type)
{
    return type >= OverlayGamepadCursorFirst && type < OverlayMax;
}

enum MouseMenuAction {
    MouseMenuReturnToGamepad,
    MouseMenuSendCtrlAltDelete,
    MouseMenuSendWinR,
    MouseMenuDebug,
    MouseMenuReturnToMoonlight,
    MouseMenuActionCount
};

class IOverlayRenderer
{
public:
    virtual ~IOverlayRenderer() = default;

    virtual void notifyOverlayUpdated(OverlayType type) = 0;
};

class OverlayManager
{
public:
    OverlayManager();
    ~OverlayManager();

    bool isOverlayEnabled(OverlayType type);
    std::string getOverlayText(OverlayType type);
    void updateOverlayText(OverlayType type, const char* text);
    void setOverlayState(OverlayType type, bool enabled);
    void updateMouseOverlaySize(SDL_Window* window);
    void updateMouseMenu(const QString& controllerName, MouseMenuAction selection, float progress);
    void updateGamepadCursor(int slot, bool visible, float x, float y);
    SDL_Point gamepadCursorOrigin(OverlayType type, int viewportWidth, int viewportHeight,
                                  int cursorWidth, int cursorHeight) const;
    SDL_Color getOverlayColor(OverlayType type);
    int getOverlayFontSize(OverlayType type);
    SDL_Surface* getUpdatedOverlaySurface(OverlayType type);

    void setOverlayRenderer(IOverlayRenderer* renderer);

private:
    void notifyOverlayUpdatedLocked(OverlayType type);
    SDL_Surface* RenderTextOutlinedWrapped(TTF_Font* font, const char* text, SDL_Color textColor, SDL_Color outlineColor, int outlineWidth, int wrapWidth);
    SDL_Surface* renderMouseOverlay(OverlayType type);
    SDL_Surface* renderGamepadCursor(int slot);

    struct {
        std::atomic<bool> enabled {false};
        int fontSize = 0;
        SDL_Color color = {};
        char text[1024] = {};

        TTF_Font* font = nullptr;
        SDL_Surface* surface = nullptr;
    } m_Overlays[OverlayMax];
    IOverlayRenderer* m_Renderer;
    QByteArray m_FontData;
    MouseMenuAction m_MouseMenuSelection = MouseMenuReturnToGamepad;
    float m_MouseMenuProgress = 1.0f;
    qreal m_MouseOverlayScale = 1.0;
    SDL_Point m_MouseOverlayViewport = {};
    std::atomic<uint32_t> m_GamepadCursorPositions[MaxGamepadCursors] = {};
    QMutex m_OverlayLock;
};

}
