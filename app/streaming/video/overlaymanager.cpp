#include "overlaymanager.h"
#include "path.h"

#include <QImage>
#include <QPainter>
#include <QPolygonF>

using namespace Overlay;

OverlayManager::OverlayManager() :
    m_Renderer(nullptr),
    m_FontData(Path::readDataFile("ModeSeven.ttf"))
{
    memset(m_Overlays, 0, sizeof(m_Overlays));

    m_Overlays[OverlayType::OverlayDebug].color = {0xD0, 0xD0, 0x00, 0xFF};
    m_Overlays[OverlayType::OverlayDebug].fontSize = 20;

    m_Overlays[OverlayType::OverlayStatusUpdate].color = {0xCC, 0x00, 0x00, 0xFF};
    m_Overlays[OverlayType::OverlayStatusUpdate].fontSize = 36;

    m_Overlays[OverlayType::OverlayCursorUI].color = {0xCC, 0x00, 0x00, 0xFF};
    m_Overlays[OverlayType::OverlayCursorUI].fontSize = 28;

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
    return m_Overlays[type].enabled;
}

char* OverlayManager::getOverlayText(OverlayType type)
{
    return m_Overlays[type].text;
}

void OverlayManager::updateOverlayText(OverlayType type, const char* text)
{
    SDL_utf8strlcpy(m_Overlays[type].text, text, sizeof(m_Overlays[0].text));
    setOverlayTextUpdated(type);
}

int OverlayManager::getOverlayMaxTextLength()
{
    return sizeof(m_Overlays[0].text);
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

void OverlayManager::setOverlayTextUpdated(OverlayType type)
{
    // Only update the overlay state if it's enabled. If it's not enabled,
    // the renderer has already been notified by setOverlayState().
    if (m_Overlays[type].enabled) {
        notifyOverlayUpdated(type);
    }
}

void OverlayManager::setOverlayState(OverlayType type, bool enabled)
{
    bool stateChanged = m_Overlays[type].enabled != enabled;

    m_Overlays[type].enabled = enabled;

    if (stateChanged) {
        if (!enabled) {
            // Set the text to empty string on disable
            m_Overlays[type].text[0] = 0;
        }

        notifyOverlayUpdated(type);
    }
}

SDL_Color OverlayManager::getOverlayColor(OverlayType type)
{
    return m_Overlays[type].color;
}

void OverlayManager::setOverlayRenderer(IOverlayRenderer* renderer)
{
    m_Renderer = renderer;
}

void OverlayManager::notifyOverlayUpdated(OverlayType type)
{
    if (m_Renderer == nullptr) {
        return;
    }

    // Construct the required font to render the overlay
    if (m_Overlays[type].font == nullptr) {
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
    if (m_Overlays[type].enabled) {
        if (type == OverlayType::OverlayCursorUI) {
            // Custom-rendered cursor mode indicator
            newSurface = RenderCursorUiSurface(m_Overlays[type].font,
                                               m_Overlays[type].text);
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

SDL_Surface* OverlayManager::RenderCursorUiSurface(TTF_Font* font, const char* guid)
{
    // Layout: [GUID rectangle][gap][red rounded square with white cursor icon]
    // If there is no GUID text, only the red cursor square is rendered.
    const int iconSize = 48;
    const int radius = 12;
    const int gap = 8;
    const int textPad = 14;

    // Red used for the background square and the rectangle border
    const QColor red(0xCC, 0x00, 0x00);

    QString guidText = guid != nullptr ? QString(guid).left(6) : QString();

    int rectWidth = 0;
    int textWidth = 0;
    int textHeight = 0;

    if (font != nullptr && !guidText.isEmpty()) {
        if (TTF_SizeUTF8(font, guidText.toUtf8(), &textWidth, &textHeight) != 0) {
            textWidth = 0;
        }
        rectWidth = textWidth + textPad * 2;
    }

    int totalWidth = rectWidth + (rectWidth > 0 ? gap : 0) + iconSize;

    SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, totalWidth, iconSize,
                                                          32, SDL_PIXELFORMAT_ARGB8888);
    if (surface == nullptr) {
        return nullptr;
    }

    // Start fully transparent
    SDL_FillRect(surface, nullptr, 0x00000000);

    if (rectWidth > 0) {
        // Render the GUID text with SDL_ttf, then blit it into the rectangle
        SDL_Color white = {0xFF, 0xFF, 0xFF, 0xFF};
        SDL_Surface* textSurface = TTF_RenderUTF8_Blended(font, guidText.toUtf8(), white);
        if (textSurface != nullptr) {
            // Paint the rectangle around the text
            QImage img((uchar*)surface->pixels, surface->w, surface->h,
                       surface->pitch, QImage::Format_ARGB32_Premultiplied);
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing);

            // GUID rectangle: translucent dark fill with a red border
            QRectF rect(0, 0, rectWidth, iconSize);
            p.setPen(QPen(red, 3));
            p.setBrush(QColor(0, 0, 0, 140));
            p.drawRoundedRect(rect, 8, 8);

            // Red rounded square at the right of the rectangle
            QRectF square(rectWidth + gap, 0, iconSize, iconSize);
            p.setPen(Qt::NoPen);
            p.setBrush(red);
            p.drawRoundedRect(square, radius, radius);

            // White cursor arrow icon inside the square
            QPolygonF arrow({
                QPointF(0.0, 0.0),     // tip
                QPointF(0.0, 16.5),    // left edge
                QPointF(3.6, 12.9),    // notch
                QPointF(6.2, 18.7),    // tail outer edge
                QPointF(8.7, 17.6),    // tail bottom
                QPointF(6.1, 11.8),    // tail inner edge
                QPointF(11.2, 11.8)    // start of diagonal edge
            });
            QRectF arrowBounds = arrow.boundingRect();
            qreal scale = (iconSize * 0.55) / arrowBounds.height();
            QPointF offset(
                (rectWidth + gap) + (iconSize - arrowBounds.width() * scale) / 2.0,
                (iconSize - arrowBounds.height() * scale) / 2.0);

            p.save();
            p.translate(offset);
            p.scale(scale, scale);
            p.setPen(QPen(QColor(0, 0, 0, 100), 0.6));
            p.setBrush(Qt::white);
            p.drawPolygon(arrow);
            p.restore();

            p.end();

            // Blit the GUID text centered in the rectangle
            SDL_Rect textDst = {
                (int)((rectWidth - textSurface->w) / 2),
                (int)((iconSize - textSurface->h) / 2),
                textSurface->w,
                textSurface->h
            };
            SDL_BlitSurface(textSurface, nullptr, surface, &textDst);
            SDL_FreeSurface(textSurface);
        }
        else {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "TTF_RenderUTF8_Blended() failed: %s",
                        TTF_GetError());
            SDL_FreeSurface(surface);
            return nullptr;
        }
    }
    else {
        // Red rounded square with white cursor icon only
        QImage img((uchar*)surface->pixels, surface->w, surface->h,
                   surface->pitch, QImage::Format_ARGB32_Premultiplied);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing);

        QRectF square(0, 0, iconSize, iconSize);
        p.setPen(Qt::NoPen);
        p.setBrush(red);
        p.drawRoundedRect(square, radius, radius);

        QPolygonF arrow({
            QPointF(0.0, 0.0),
            QPointF(0.0, 16.5),
            QPointF(3.6, 12.9),
            QPointF(6.2, 18.7),
            QPointF(8.7, 17.6),
            QPointF(6.1, 11.8),
            QPointF(11.2, 11.8)
        });
        QRectF arrowBounds = arrow.boundingRect();
        qreal scale = (iconSize * 0.55) / arrowBounds.height();
        QPointF offset(
            (iconSize - arrowBounds.width() * scale) / 2.0,
            (iconSize - arrowBounds.height() * scale) / 2.0);

        p.save();
        p.translate(offset);
        p.scale(scale, scale);
        p.setPen(QPen(QColor(0, 0, 0, 100), 0.6));
        p.setBrush(Qt::white);
        p.drawPolygon(arrow);
        p.restore();

        p.end();
    }

    return surface;
}


