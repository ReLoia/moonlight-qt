#include "overlaymanager.h"
#include "path.h"

#include <QGuiApplication>
#include <QFontMetrics>
#include <QImage>
#include <QPainter>
#include <QPolygonF>
#include <QString>

#include <string.h>

using namespace Overlay;

namespace {
constexpr int MouseStatusMaxWidth = 302;
constexpr int MouseMenuWidth = 380;
constexpr int MouseMenuHeight = 388;
}

OverlayManager::OverlayManager() :
    m_Renderer(nullptr),
    m_FontData(Path::readDataFile("ModeSeven.ttf"))
{
    m_Overlays[OverlayType::OverlayDebug].color = {0xD0, 0xD0, 0x00, 0xFF};
    m_Overlays[OverlayType::OverlayDebug].fontSize = 20;

    m_Overlays[OverlayType::OverlayStatusUpdate].color = {0xCC, 0x00, 0x00, 0xFF};
    m_Overlays[OverlayType::OverlayStatusUpdate].fontSize = 36;

    m_Overlays[OverlayType::OverlayPlayerUI].color = {0x33, 0xCC, 0x66, 0xFF};
    m_Overlays[OverlayType::OverlayPlayerUI].fontSize = 22;

    // While TTF will usually not be initialized here, it is valid for that not to
    // be the case, since Session destruction is deferred and could overlap with
    // the lifetime of a new Session object.
    //SDL_assert(TTF_WasInit() == 0);

    if (TTF_Init() != 0) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "TTF_Init() failed: %s",
                    TTF_GetError());
        return;
    }
}

OverlayManager::~OverlayManager()
{
    for (int i = 0; i < OverlayType::OverlayMax; i++) {
        if (m_Overlays[i].surface != nullptr) {
            SDL_FreeSurface(m_Overlays[i].surface);
        }
        if (m_Overlays[i].font != nullptr) {
            TTF_CloseFont(m_Overlays[i].font);
        }
    }

    TTF_Quit();

    // For similar reasons to the comment in the constructor, this will usually,
    // but not always, deinitialize TTF. In the cases where Session objects overlap
    // in lifetime, there may be an additional reference on TTF for the new Session
    // that means it will not be cleaned up here.
    //SDL_assert(TTF_WasInit() == 0);
}

bool OverlayManager::isOverlayEnabled(OverlayType type)
{
    return m_Overlays[type].enabled.load(std::memory_order_acquire);
}

std::string OverlayManager::getOverlayText(OverlayType type)
{
    QMutexLocker lock(&m_OverlayLock);
    return m_Overlays[type].text;
}

void OverlayManager::updateOverlayText(OverlayType type, const char* text)
{
    QMutexLocker lock(&m_OverlayLock);
    SDL_utf8strlcpy(m_Overlays[type].text, text, sizeof(m_Overlays[0].text));

    // Only update the overlay state if it's enabled. If it's not enabled,
    // the renderer has already been notified by setOverlayState().
    if (m_Overlays[type].enabled.load(std::memory_order_relaxed)) {
        notifyOverlayUpdatedLocked(type);
    }
}

int OverlayManager::getOverlayFontSize(OverlayType type)
{
    return m_Overlays[type].fontSize;
}

SDL_Surface* OverlayManager::getUpdatedOverlaySurface(OverlayType type)
{
    // If a new surface is available, return it. If not, return nullptr.
    // Caller must free the surface on success.
    return (SDL_Surface*)SDL_AtomicSetPtr((void**)&m_Overlays[type].surface, nullptr);
}

void OverlayManager::setOverlayState(OverlayType type, bool enabled)
{
    QMutexLocker lock(&m_OverlayLock);
    bool stateChanged = m_Overlays[type].enabled.load(std::memory_order_relaxed) != enabled;

    m_Overlays[type].enabled.store(enabled, std::memory_order_release);

    if (stateChanged) {
        if (!enabled) {
            // Set the text to empty string on disable
            m_Overlays[type].text[0] = 0;
        }

        notifyOverlayUpdatedLocked(type);
        if (type == OverlayDebug && isOverlayEnabled(OverlayMouseMenu)) {
            notifyOverlayUpdatedLocked(OverlayMouseMenu);
        }
    }
}

SDL_Color OverlayManager::getOverlayColor(OverlayType type)
{
    return m_Overlays[type].color;
}

void OverlayManager::setOverlayRenderer(IOverlayRenderer* renderer)
{
    QMutexLocker lock(&m_OverlayLock);
    m_Renderer = renderer;
    if (renderer) {
        for (int i = 0; i < OverlayMax; ++i) {
            if (isOverlayEnabled(OverlayType(i)) && (isGamepadCursor(i) || m_Overlays[i].text[0])) {
                notifyOverlayUpdatedLocked(OverlayType(i));
            }
        }
    }
}

void OverlayManager::updateMouseMenu(const QString& controllerName, MouseMenuAction selection, float progress)
{
    QMutexLocker lock(&m_OverlayLock);
    const QByteArray name = controllerName.toUtf8();
    if (isOverlayEnabled(OverlayMouseMenu) && m_MouseMenuSelection == selection &&
            m_MouseMenuProgress == progress && name == m_Overlays[OverlayMouseMenu].text) {
        return;
    }

    m_MouseMenuSelection = selection;
    m_MouseMenuProgress = progress;
    auto& menu = m_Overlays[OverlayMouseMenu];
    SDL_utf8strlcpy(menu.text, name.constData(), sizeof(menu.text));
    menu.enabled.store(true, std::memory_order_release);
    notifyOverlayUpdatedLocked(OverlayMouseMenu);
}

void OverlayManager::updateMouseOverlaySize(SDL_Window* window)
{
    QMutexLocker lock(&m_OverlayLock);
    int width, height;
#if SDL_VERSION_ATLEAST(2, 26, 0)
    SDL_GetWindowSizeInPixels(window, &width, &height);
#else
    SDL_GL_GetDrawableSize(window, &width, &height);
#endif
    if (width <= 0 || height <= 0 || (m_MouseOverlayViewport.x == width && m_MouseOverlayViewport.y == height)) {
        return;
    }
    m_MouseOverlayViewport = {width, height};

    // Scale for large TVs while fitting the card and drawer into small windows.
    const qreal scale = qMin(qBound(0.75, height / 1080.0, 3.0),
                             qMin(qreal(qMax(1, width - 20)) / MouseMenuWidth,
                                  qreal(qMax(1, height - MouseMenuTopMargin)) / MouseMenuHeight));
    if (m_MouseOverlayScale != scale) {
        m_MouseOverlayScale = scale;
        if (isOverlayEnabled(OverlayCursorUI)) notifyOverlayUpdatedLocked(OverlayCursorUI);
        if (isOverlayEnabled(OverlayMouseMenu)) notifyOverlayUpdatedLocked(OverlayMouseMenu);
    }
    for (int i = OverlayGamepadCursorFirst; i < OverlayMax; i++) {
        if (isOverlayEnabled(OverlayType(i))) notifyOverlayUpdatedLocked(OverlayType(i));
    }
}

void OverlayManager::updateGamepadCursor(int slot, bool visible, float x, float y)
{
    const auto type = OverlayType(OverlayGamepadCursorFirst + slot);
    if (visible) {
        QMutexLocker lock(&m_OverlayLock);
        // Publish both normalized axes together for the render thread.
        const uint32_t position = uint32_t(qRound(x * 65535.0f)) << 16 | uint32_t(qRound(y * 65535.0f));
        if (m_GamepadCursorPositions[slot].exchange(position, std::memory_order_relaxed) != position) {
            if (isOverlayEnabled(type)) notifyOverlayUpdatedLocked(type);
        }
    }
    setOverlayState(type, visible);
}

SDL_Point OverlayManager::gamepadCursorOrigin(OverlayType type, int viewportWidth, int viewportHeight,
                                             int cursorWidth, int cursorHeight) const
{
    const uint32_t position = m_GamepadCursorPositions[type - OverlayGamepadCursorFirst].load(std::memory_order_relaxed);
    return {
        qRound((position >> 16) / 65535.0 * qMax(0, viewportWidth - cursorWidth)),
        qRound((position & 0xffff) / 65535.0 * qMax(0, viewportHeight - cursorHeight)),
    };
}

void OverlayManager::notifyOverlayUpdatedLocked(OverlayType type)
{
    if (m_Renderer == nullptr) {
        return;
    }

    const bool mouseOverlay = type == OverlayCursorUI || type == OverlayMouseMenu || isGamepadCursor(type);
    // The mouse overlays use Qt's system fonts.
    if (!mouseOverlay && m_Overlays[type].font == nullptr) {
        if (m_FontData.isEmpty()) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                         "SDL overlay font failed to load");
            return;
        }

        // m_FontData must stay around until the font is closed
        m_Overlays[type].font = TTF_OpenFontRW(SDL_RWFromConstMem(m_FontData.constData(), m_FontData.size()),
                                               1,
                                               m_Overlays[type].fontSize);
        if (m_Overlays[type].font == nullptr) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "TTF_OpenFont() failed: %s",
                        TTF_GetError());

            // Can't proceed without a font
            return;
        }
    }

    // Build the new surface based on the overlay type
    SDL_Surface* newSurface = nullptr;
    if (isOverlayEnabled(type)) {
        if (isGamepadCursor(type)) {
            newSurface = renderGamepadCursor(type - OverlayGamepadCursorFirst);
        }
        else if (mouseOverlay) {
            newSurface = renderMouseOverlay(type);
        }
        else {
            // The _Wrapped variant is required for line breaks to work
            newSurface = RenderTextOutlinedWrapped(m_Overlays[type].font,
                                                   m_Overlays[type].text,
                                                   m_Overlays[type].color,
                                                   {0, 0, 0, 255},
                                                   4,
                                                   1024);
        }
    }

    // Exchange the old surface with the new one
    SDL_Surface* oldSurface = (SDL_Surface*)SDL_AtomicSetPtr(
        (void**)&m_Overlays[type].surface,
        newSurface);

    // Notify the renderer
    m_Renderer->notifyOverlayUpdated(type);

    // Free the old surface
    if (oldSurface != nullptr) {
        SDL_FreeSurface(oldSurface);
    }
}

SDL_Surface* OverlayManager::renderGamepadCursor(int slot)
{
    constexpr int width = 65;
    constexpr int height = 40;
    const qreal scale = qMax(qreal(0.75), m_MouseOverlayScale);
    SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, qRound(width * scale), qRound(height * scale),
                                                          32, SDL_PIXELFORMAT_ARGB8888);
    if (surface == nullptr) {
        return nullptr;
    }

    SDL_FillRect(surface, nullptr, 0);
    SDL_SetSurfaceBlendMode(surface, SDL_BLENDMODE_BLEND);
    QImage image(static_cast<uchar*>(surface->pixels), surface->w, surface->h, surface->pitch, QImage::Format_ARGB32);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.scale(scale, scale);

    const QRgb palette[] = {
        0xffa8d5ff, 0xffffd297, 0xff9ee7bd, 0xffe0b7ff,
        0xffffb6c8, 0xff9ce7ea, 0xffe8e998, 0xffffbaaa,
    };
    const QColor accent = QColor::fromRgb(palette[slot % SDL_arraysize(palette)]);
    const QColor outline("#17212d");
    painter.setBrush(accent);
    painter.setPen(QPen(outline, 2.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.drawPolygon(QPolygonF({
        QPointF(3, 3), QPointF(28, 24), QPointF(17, 25), QPointF(21, 35),
        QPointF(14, 38), QPointF(10, 28), QPointF(3, 34),
    }));

    const QRect badge(28, 7, 35, 27);
    painter.drawRoundedRect(badge, 9, 9);
    QFont font;
    font.setPixelSize(18);
    font.setWeight(QFont::Bold);
    painter.setFont(font);
    painter.setPen(outline);
    painter.drawText(badge, Qt::AlignCenter, QString::number(slot + 1));
    return surface;
}

SDL_Surface* OverlayManager::RenderTextOutlinedWrapped(TTF_Font* font, const char* text, SDL_Color textColor, SDL_Color outlineColor, int outlineWidth, int wrapWidth) {
    if (text == nullptr || text[0] == '\0') {
        return nullptr;
    }

    int oldOutline = TTF_GetFontOutline(font);
    TTF_SetFontOutline(font, outlineWidth);

    // Verify that the string won't require wrapping (which could cause the outline and the text
    // to diverge due to different wrapping positions).
    //
    // FIXME: We do this rather than just disabling wrapping entirely (wrapWidth = 0) because we
    // need further testing to ensure that all renderers can handle non-NPOT overlay textures.
    for (const QString& line : QString(text).split('\n')) {
        int extent, count;
        if (TTF_MeasureUTF8(font, line.toUtf8(), wrapWidth, &extent, &count) == 0 && count < line.size()) {
            // If it requires wrapping, render it without the outline
            TTF_SetFontOutline(font, oldOutline);
            return TTF_RenderUTF8_Blended_Wrapped(font, text, textColor, wrapWidth);
        }
    }

    // Draw text twice, but outline is a bit bigger
    auto outlineSurface = TTF_RenderUTF8_Blended_Wrapped(font, text, outlineColor, wrapWidth);
    TTF_SetFontOutline(font, 0);
    auto textSurface = TTF_RenderUTF8_Blended_Wrapped(font, text, textColor, wrapWidth);
    TTF_SetFontOutline(font, oldOutline);

    if (outlineSurface == nullptr || textSurface == nullptr) {
        SDL_FreeSurface(outlineSurface);
        SDL_FreeSurface(textSurface);
        return nullptr;
    }

    // Merge the texts
    SDL_Rect dst = { outlineWidth, outlineWidth, textSurface->w, textSurface->h };
    SDL_BlitSurface(textSurface, nullptr, outlineSurface, &dst);

    SDL_FreeSurface(textSurface);
    return outlineSurface;
}

SDL_Surface* OverlayManager::renderMouseOverlay(OverlayType type)
{
    const QColor surfaceColor(12, 21, 34, 235);
    const QColor accentColor("#82daff");
    const QColor textColor("#f5faff");
    const QColor secondaryColor("#b5c7da");
    const QString name = QString::fromUtf8(m_Overlays[type].text).simplified();
    const bool menu = type == OverlayMouseMenu;
    QFont titleFont;
    titleFont.setPixelSize(menu ? 24 : 17);
    titleFont.setWeight(QFont::DemiBold);
    QFont nameFont;
    nameFont.setPixelSize(menu ? 16 : 14);
    QFont hintFont;
    hintFont.setPixelSize(15);
    const QString title = QCoreApplication::translate("MouseModeOverlay", "Mouse mode");
    const int width = menu ? MouseMenuWidth :
        qBound(176, qMax(QFontMetrics(titleFont).horizontalAdvance(title),
                         QFontMetrics(nameFont).horizontalAdvance(name)) + 68, MouseStatusMaxWidth);
    const int height = menu ? MouseMenuHeight : 60;
    SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, qMax(1, qRound(width * m_MouseOverlayScale)),
                                                          qMax(1, qRound(height * m_MouseOverlayScale)),
                                                          32, SDL_PIXELFORMAT_ARGB8888);
    if (surface == nullptr) {
        return nullptr;
    }

    SDL_FillRect(surface, nullptr, 0);
    SDL_SetSurfaceBlendMode(surface, SDL_BLENDMODE_BLEND);
    QImage image(static_cast<uchar*>(surface->pixels), surface->w, surface->h, surface->pitch, QImage::Format_ARGB32);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::TextAntialiasing);
    painter.scale(m_MouseOverlayScale, m_MouseOverlayScale);

    const auto drawText = [&](const QRect& rect, const QString& text, const QFont& font, const QColor& color) {
        painter.setFont(font);
        painter.setPen(color);
        painter.drawText(rect, Qt::AlignLeft | Qt::AlignVCenter,
                         QFontMetrics(font).elidedText(text, Qt::ElideRight, rect.width()));
    };

    if (menu) {
        // Clip at the left screen edge as the panel eases into view.
        const float remaining = 1.0f - m_MouseMenuProgress;
        painter.translate(-qRound(width * remaining * remaining * remaining), 0);
    }

    painter.setPen(QColor(132, 194, 240, 95));
    painter.setBrush(surfaceColor);
    painter.drawRoundedRect(QRectF(0.5, 0.5, width - 1, height - 1), 16, 16);

    // Vector pointer stays sharp on high-DPI displays without an icon font.
    painter.save();
    painter.translate(menu ? 36 : 26, menu ? 40 : 30);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(63, 180, 255, 40));
    painter.drawEllipse(QPointF(), 17, 17);
    painter.setBrush(accentColor);
    painter.drawPolygon(QPolygonF({QPointF(-6, -10), QPointF(9, 2), QPointF(2, 3),
                                   QPointF(5, 9), QPointF(1, 11), QPointF(-2, 4), QPointF(-6, 8)}));
    painter.restore();

    const int inset = menu ? 64 : 51;
    drawText(QRect(inset, menu ? 11 : 7, width - inset - 12, menu ? 32 : 23),
             title, titleFont, textColor);
    drawText(QRect(inset, menu ? 43 : 30, width - inset - 12, menu ? 23 : 21),
             name, nameFont, secondaryColor);
    if (menu) {
        const QString actions[MouseMenuActionCount] = {
            QCoreApplication::translate("MouseModeOverlay", "Return to gamepad"),
            QCoreApplication::translate("MouseModeOverlay", "Send Ctrl+Alt+Delete"),
            QCoreApplication::translate("MouseModeOverlay", "Send Win+R"),
            isOverlayEnabled(OverlayDebug) ?
                QCoreApplication::translate("MouseModeOverlay", "Hide debug stats") :
                QCoreApplication::translate("MouseModeOverlay", "Show debug stats"),
            QCoreApplication::translate("MouseModeOverlay", "Back to %1").arg(QGuiApplication::applicationDisplayName()),
        };
        QFont actionFont;
        actionFont.setPixelSize(19);
        actionFont.setWeight(QFont::Medium);
        for (int i = 0; i < MouseMenuActionCount; ++i) {
            const QRect row(12, 80 + i * 47, width - 24, 43);
            const bool selected = i == m_MouseMenuSelection;
            if (selected) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(accentColor);
                painter.drawRoundedRect(row, 10, 10);
                painter.setPen(QPen(QColor("#10243a"), 2));
                const QPoint center = row.center() + QPoint(row.width() / 2 - 22, 0);
                painter.drawLine(center + QPoint(-3, -5), center + QPoint(2, 0));
                painter.drawLine(center + QPoint(2, 0), center + QPoint(-3, 5));
            }
            drawText(row.adjusted(14, 0, -36, 0), actions[i], actionFont,
                     selected ? QColor("#10243a") : textColor);
        }
        painter.setPen(QColor("#304156"));
        painter.drawLine(24, 322, width - 24, 322);
        drawText(QRect(24, 330, width - 48, 22),
                 QCoreApplication::translate("MouseModeOverlay", "LB / RB    Switch windows"), hintFont, secondaryColor);
        drawText(QRect(24, 354, width - 48, 22),
                 QCoreApplication::translate("MouseModeOverlay", "A / Cross    Select       B / Circle    Close"), hintFont, accentColor);
    }
    return surface;
}
