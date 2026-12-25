/*
    SPDX-FileCopyrightText: 2006-2008 Robert Knight <robertknight@gmail.com>
    SPDX-FileCopyrightText: 1997, 1998 Lars Doelle <lars.doelle@on-line.de>
    SPDX-FileCopyrightText: 2026 Joseph Crowell <joseph.w.crowell@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "TerminalView.h"
#include "FrameworkDialogScope.h"
#include "TerminalViewRegistry.h"

#include "KonsoleSettings.h"
#include "config-konsole.h"

#include <QAccessible>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QDrag>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QKeyEvent>
#include <QLabel>
#include <QMimeData>
#include <QPainter>
#include <QQuickWidget>
#include <QQuickWindow>
#include <QScrollEvent>
#include <QScrollPrepareEvent>
#include <QScroller>
#include <QStyle>
#include <QSurfaceFormat>
#include <QTimer>
#include <QVBoxLayout>
#include <Sonic/Logging/Log>

#include <KCursor>
#include <KIO/DropJob>
#include <KIO/StatJob>
#include <KJobWidgets>
#include <KLocalizedString>
#include <KMessageBox>
#include <KMessageWidget>
#include <KShell>
#include <QStyleHints>
#include <Sonic/Logging/Log>

#include "filterHotSpots/HotSpot.h"
#include "filterHotSpots/TerminalImageFilterChain.h"

#include "../characters/ExtendedCharTable.h"
#include "../characters/LineBlockCharacters.h"
#include "../widgets/KonsolePrintManager.h"
#include "Emulation.h"
#include "EscapeSequenceUrlExtractor.h"
#include "Screen.h"
#include "ViewManager.h"
#include "WindowSystemInfo.h"
#include "profile/Profile.h"
#include "session/Session.h"
#include "session/SessionController.h"
#include "session/SessionManager.h"
#include "widgets/IncrementalSearchBar.h"

#include "terminalDisplay/TerminalColor.h"
#include "terminalDisplay/TerminalFonts.h"
#include "terminalDisplay/TerminalPainter.h"
#include "terminalDisplay/TerminalScrollBar.h"

#include "unicode/ubidi.h"
#include "unicode/uchar.h"
#include "unicode/ushape.h"
#include "unicode/utypes.h"

#define MAX_LINE_WIDTH 1024

using namespace Konsole;

namespace {
bool createInScene = false;
}

TerminalView::SceneModeGuard::SceneModeGuard()
    : _previous(createInScene)
{
    createInScene = true;
}

TerminalView::SceneModeGuard::~SceneModeGuard()
{
    createInScene = _previous;
}

TerminalView::TerminalView(TerminalDisplay* display, QQuickItem* parent)
    : QQuickPaintedItem(parent)
    , _display(display)
    , _sceneMode(createInScene)
    , _lines(display->_lines)
    , _columns(display->_columns)
    , _usedLines(display->_usedLines)
    , _usedColumns(display->_usedColumns)
    , _contentRect(display->_contentRect)
    , _openLinksByDirectClick(display->_openLinksByDirectClick)
    , _screenWindow(display->_screenWindow)
    , _flowControlWarningEnabled(display->_flowControlWarningEnabled)
    , _hasCompositeFocus(display->_hasCompositeFocus)
    , _colorScheme(display->_colorScheme)
    , _cursorBlinking(display->_cursorBlinking)
    , _cursorAnimating(display->_cursorAnimating)
    , _textBlinking(display->_textBlinking)
    , _cursorShape(display->_cursorShape)
    , _bidiEnabled(display->_bidiEnabled)
    , _semanticUpDown(display->_semanticUpDown)
    , _wallpaper(display->_wallpaper)
    , _trimTrailingSpaces(display->_trimTrailingSpaces)
    , _overlayEdge(display->_overlayEdge)
    , _readOnly(display->_readOnly)
    , _selectMode(display->_selectMode)
    , _headerBar(display->_headerBar)
    , _scrollBar(display->_scrollBar)
    , _terminalColor(display->_terminalColor)
    , _terminalFont(display->_terminalFont)
    , _searchBar(display->_searchBar)
    , _hoverLinkIndicator(display->_hoverLinkIndicator)
    , _verticalLayout(display->_verticalLayout)
    , _filterChain(display->_filterChain)
    , _terminalPainter(display->_terminalPainter)
    , _printManager(display->_printManager)
    , _resizeWidget(display->_resizeWidget)
    , _outputSuspendedMessageWidget(display->_outputSuspendedMessageWidget)
    , _readOnlyMessageWidget(display->_readOnlyMessageWidget)
{
    TerminalViewRegistry::add(display, this);

    setSmooth(false);

    _contentRect = QRect(_margin, _margin, 1, 1);

    _blinkTextTimer = new QTimer(this);
    _blinkTextTimer->setInterval(TEXT_BLINK_DELAY);
    connect(_blinkTextTimer, &QTimer::timeout, this, &TerminalView::blinkTextEvent);

    _blinkCursorTimer = new QTimer(this);
    _blinkCursorTimer->setInterval(QApplication::cursorFlashTime() / 2);
    connect(_blinkCursorTimer, &QTimer::timeout, this, &TerminalView::blinkCursorEvent);

    connect(&_bell, &TerminalBell::visualBell, this, [this] {
        _terminalColor->visualBell();
    });

    auto ldrawBackground = [this](QPainter& painter, const QRect& rect, const QColor& backgroundColor, bool useOpacitySetting) {
        _terminalPainter->drawBackground(painter, rect, backgroundColor, useOpacitySetting);
    };
    auto ldrawContents = [this](QPainter& paint, const QRect& rect, bool friendly) {
        _terminalPainter->drawContents(_image, paint, rect, friendly, _imageSize, _bidiEnabled, _lineProperties);
    };
    auto lgetBackgroundColor = [this]() {
        return _terminalColor->backgroundColor();
    };
    _printManager.reset(new KonsolePrintManager(ldrawBackground, ldrawContents, lgetBackgroundColor));
    ubidi = ubidi_open();

    animationTimer = new QTimer(this);
    connect(animationTimer, &QTimer::timeout, this, [this]() {
        qreal step = 0.2;
        qreal newX = currentCursorRect.x() + (targetCursorRect.x() - currentCursorRect.x()) * step;
        qreal newY = currentCursorRect.y() + (targetCursorRect.y() - currentCursorRect.y()) * step;

        currentCursorRect.moveTo(newX, newY);
        update();
    });

    if (_sceneMode) {
        setAcceptedMouseButtons(Qt::AllButtons);
        setAcceptHoverEvents(true);
        setFlag(ItemAcceptsInputMethod, true);
        setFlag(ItemAcceptsDrops, true);
        setActiveFocusOnTab(true);
        // TerminalDisplay's (set after it creates this view): a click focuses the terminal.
        setFocusPolicy(Qt::WheelFocus);

        _autoHideTimer = new QTimer(this);
        _autoHideTimer->setSingleShot(true);
        connect(_autoHideTimer, &QTimer::timeout, this, [this] {
            if (viewHasFocus() && !_cursorHidden) {
                _cursorShapeBeforeHiding = cursor().shape();
                _cursorHidden = true;
                QQuickItem::setCursor(QCursor(Qt::BlankCursor));
            }
        });

        _autoScrollTimer = new QTimer(this);
        _autoScrollTimer->setInterval(100);
        connect(_autoScrollTimer, &QTimer::timeout, this, [this] {
            // A move to where the pointer is now, as AutoScrollHandler sent to the facade.
            const QPoint local = viewMapFromGlobal(QCursor::pos());
            QMouseEvent move(QEvent::MouseMove,
                local,
                QPointF(QCursor::pos()),
                Qt::NoButton,
                Qt::LeftButton,
                usesMouseTracking() ? Qt::ShiftModifier : Qt::NoModifier);
            mouseMoveEvent(&move);
        });
        sonicDebug() << "terminal view in a QML scene for display" << display->id();
    }
}

bool TerminalView::sceneMode() const
{
    return _sceneMode;
}

bool TerminalView::viewHasFocus() const
{
    if (!_sceneMode) {
        return _display->hasFocus();
    }
    if (hasActiveFocus()) {
        return true;
    }
    // As QWidget::hasFocus() while one of the window's own menus has the input (a popup leaves
    // QApplication's focus widget alone; a dialog doesn't): the QML window takes its items'
    // active focus away then (QQuickWindow::focusOutEvent) and gives it back along the focus
    // scopes' chain, which still leads here.
    const QWindow* focusWindow = QGuiApplication::focusWindow();
    if (!window() || !window()->isActive() || !focusWindow || focusWindow->type() != Qt::Popup) {
        return false;
    }
    const QQuickItem* item = window()->contentItem();
    while (item && item != this && item->isFocusScope()) {
        item = item->scopedFocusItem();
    }
    return item == this;
}

bool TerminalView::terminalHasFocus() const
{
    return viewHasFocus();
}

void TerminalView::viewSetFocus(Qt::FocusReason reason)
{
    if (_sceneMode) {
        forceActiveFocus(reason);
    } else {
        _display->setFocus(reason);
    }
}

QPoint TerminalView::viewMapFromGlobal(const QPoint& global) const
{
    return _sceneMode ? mapFromGlobal(QPointF(global)).toPoint() : _display->mapFromGlobal(global);
}

bool TerminalView::translucent() const
{
    if (_sceneMode) {
        return window() && window()->format().hasAlpha();
    }
    return _display->window() && _display->window()->testAttribute(Qt::WA_TranslucentBackground);
}

void TerminalView::setViewCursor(Qt::CursorShape shape)
{
    if (!_sceneMode) {
        _display->setCursor(shape);
        return;
    }
    if (_cursorHidden) {
        _cursorShapeBeforeHiding = shape;
        return;
    }
    QQuickItem::setCursor(QCursor(shape));
}

void TerminalView::setCompositeFocus(bool focused)
{
    // What CompositeWidgetFocusWatcher reported for the widget facade.
    if (_hasCompositeFocus == focused) {
        return;
    }
    _hasCompositeFocus = focused;
    Q_EMIT _display->compositeFocusChanged(focused);
    _headerBar->setFocusIndicatorState(focused);
}

void TerminalView::takeFacadeFocus()
{
    if (window()) {
        forceActiveFocus(Qt::OtherFocusReason);
        return;
    }
    setCompositeFocus(true);
    if (_focusWhenInScene) {
        return;
    }
    _focusWhenInScene = true;
    auto connection = std::make_shared<QMetaObject::Connection>();
    *connection = connect(this, &QQuickItem::windowChanged, this, [this, connection](QQuickWindow* window) {
        if (!_focusWhenInScene) {
            disconnect(*connection);
        } else if (window) {
            disconnect(*connection);
            _focusWhenInScene = false;
            forceActiveFocus(Qt::OtherFocusReason);
        }
    });
}

void TerminalView::dropFacadeFocus()
{
    if (_focusWhenInScene) {
        _focusWhenInScene = false;
        setCompositeFocus(viewHasFocus() || _partHasFocus);
    }
}

void TerminalView::autoHideCursorEvent(QEvent* event)
{
    const auto show = [this] {
        if (_cursorHidden) {
            _cursorHidden = false;
            QQuickItem::setCursor(QCursor(_cursorShapeBeforeHiding));
        }
    };
    switch (event->type()) {
    case QEvent::KeyPress:
    case QEvent::ShortcutOverride:
        if (!_cursorHidden && viewHasFocus()) {
            _cursorShapeBeforeHiding = cursor().shape();
            _cursorHidden = true;
            QQuickItem::setCursor(QCursor(Qt::BlankCursor));
        }
        break;
    case QEvent::FocusOut:
    case QEvent::HoverLeave:
    case QEvent::WindowDeactivate:
        _autoHideTimer->stop();
        show();
        break;
    case QEvent::FocusIn:
    case QEvent::HoverEnter:
    case QEvent::HoverMove:
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonRelease:
    case QEvent::MouseButtonDblClick:
    case QEvent::MouseMove:
    case QEvent::Wheel:
        show();
        if (viewHasFocus()) {
            _autoHideTimer->start(KCursor::hideCursorDelay());
        }
        break;
    default:
        break;
    }
}

void TerminalView::hoverEnterEvent(QHoverEvent* event)
{
    event->ignore();
}

// Widgets with mouse tracking get moves without buttons as mouse moves; items get hovers.
void TerminalView::hoverMoveEvent(QHoverEvent* event)
{
    // Qt Quick hovers the item under a still pointer again when the scene changes; a widget
    // gets mouse moves only when the pointer moves.
    if (event->globalPosition() == _lastHoverPosition) {
        return;
    }
    _lastHoverPosition = event->globalPosition();
    QMouseEvent move(QEvent::MouseMove,
        event->position(),
        event->scenePosition(),
        event->globalPosition(),
        Qt::NoButton,
        Qt::NoButton,
        event->modifiers());
    mouseMoveEvent(&move);
}

void TerminalView::hoverLeaveEvent(QHoverEvent* event)
{
    leave(event);
}

void TerminalView::geometryChange(const QRectF& newGeometry, const QRectF& oldGeometry)
{
    QQuickPaintedItem::geometryChange(newGeometry, oldGeometry);
    // A resized item gets a new texture, of which the scene graph paints only the dirty rect.
    if (newGeometry.size() != oldGeometry.size()) {
        QQuickPaintedItem::update(boundingRect().toAlignedRect());
        // The snapshot takes the new size at the next polish; draw all of it, as the shell
        // may print nothing (a closed dock's room would stay empty).
        if (_sceneMode && _display) {
            update(QRegion(_display->rect()));
        }
    }
    if (!_sceneMode || _followsFacade || !_display || newGeometry.size() == oldGeometry.size()) {
        return;
    }
    // The facade keeps the item's size, so its layout (header bar, scroll bar, search bar)
    // and every size callers read stay true. A shown facade gets the resize event itself.
    _display->resize(newGeometry.size().toSize());
    sonicDebug() << "terminal view" << _display->id() << "facade size" << _display->size();
    if (!_display->isVisible()) {
        widgetResized();
    }
}

void TerminalView::itemChange(ItemChange change, const ItemChangeData& value)
{
    QQuickPaintedItem::itemChange(change, value);
    if (_sceneMode && !_followsFacade && _display && change == ItemVisibleHasChanged) {
        _display->setVisible(value.boolValue);
    }
}

void TerminalView::autoScrollMove(QMouseEvent* event)
{
    if (boundingRect().contains(event->position())) {
        _autoScrollTimer->stop();
    } else if (!_autoScrollTimer->isActive() && selectionState() != 0 && (event->buttons() & Qt::LeftButton) != 0U) {
        _autoScrollTimer->start();
    }
}

TerminalView::~TerminalView()
{
    if (_display && TerminalViewRegistry::view(_display) == this) {
        TerminalViewRegistry::remove(_display);
    }
    delete[] _image;
    ubidi_close(ubidi);
}

QScrollerProperties TerminalView::kineticScrollerProperties()
{
    QScrollerProperties prop;
    prop.setScrollMetric(QScrollerProperties::DecelerationFactor, 0.3);
    prop.setScrollMetric(QScrollerProperties::MaximumVelocity, 1);
    // Workaround for QTBUG-88249 (non-flick gestures recognized as accelerating flick)
    prop.setScrollMetric(QScrollerProperties::AcceleratingFlickMaximumTime, 0.2);
    prop.setScrollMetric(QScrollerProperties::HorizontalOvershootPolicy, QScrollerProperties::OvershootAlwaysOn);
    prop.setScrollMetric(QScrollerProperties::VerticalOvershootPolicy, QScrollerProperties::OvershootAlwaysOff);
    prop.setScrollMetric(QScrollerProperties::DragStartDistance, 0.0);
    return prop;
}

QObject* TerminalView::scrollerTarget()
{
    return _sceneMode ? static_cast<QObject*>(this) : static_cast<QObject*>(_display);
}

void TerminalView::finishSetup()
{
    if (_sceneMode) {
        // The QML pane parents and sizes this item; the facade follows it (geometryChange).
        // No KCursor on the facade: it never gets input here. The same QScroller works on
        // the item, fed from touchEvent() (QScroller::handleInput()).
        QScroller::scroller(this)->setScrollerProperties(kineticScrollerProperties());
        setAcceptTouchEvents(true);
        connect(_scrollBar, &QScrollBar::sliderMoved, this, &TerminalView::viewScrolledByUser);
        setUsesMouseTracking(false);
        setBracketedPasteMode(false);
        return;
    }

    _hostWidget = new QQuickWidget(_display);
    QSurfaceFormat format = _hostWidget->format();
    format.setAlphaBufferSize(8);
    _hostWidget->setFormat(format);
    _hostWidget->setClearColor(Qt::transparent);
    // Only a surface: input, focus, drops and hit tests (childAt, widgetAt, focusWidget) stay
    // on the facade as before, and the facade hands input to this item.
    _hostWidget->setFocusPolicy(Qt::NoFocus);
    _hostWidget->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    _hostWidget->setAcceptDrops(false);
    _hostWidget->lower();
    _hostWidget->installEventFilter(this);

    // QQuickWidget replaces its scene when it moves to another window (as when splitting views)
    // and carries only its root item over; the root is the widget's to delete.
    auto* root = new QQuickItem;
    _hostWidget->setContent(QUrl(), nullptr, root);
    setParentItem(root);
    updateHostGeometry();

    // hide mouse cursor on keystroke or idle
    KCursor::setAutoHideCursor(_display, true);

    QScroller::scroller(_display)->setScrollerProperties(kineticScrollerProperties());
    QScroller::scroller(_display)->grabGesture(_display);

    connect(_scrollBar, &QScrollBar::sliderMoved, this, &TerminalView::viewScrolledByUser);

    setUsesMouseTracking(false);
    setBracketedPasteMode(false);
}

TerminalDisplay* TerminalView::display() const
{
    return _display;
}

QQuickWidget* TerminalView::hostWidget() const
{
    return _hostWidget;
}

/* ------------------------------------------------------------------------- */
/*                                                                           */
/*                                Snapshot                                   */
/*                                                                           */
/* ------------------------------------------------------------------------- */

void TerminalView::update()
{
    if (_display) {
        update(QRegion(_display->rect()));
    }
}

void TerminalView::update(const QRegion& region)
{
    const QRect host = hostRect();
    const QRegion outside = region - host;
    if (!outside.isEmpty() && _display) {
        _display->QWidget::update(outside);
    }
    const QRegion inside = region & host;
    if (!inside.isEmpty()) {
        _pendingRegion |= inside;
        polish();
    }
}

QRect TerminalView::hostRect() const
{
    if (!_display) {
        return {};
    }
    QRect rect = _display->rect();
    // In a QML scene the item draws the whole facade area; QML shows the scroll bar over it.
    if (_sceneMode) {
        return rect;
    }
    if (_scrollBar && !_scrollBar->isHidden()) {
        switch (_scrollBar->scrollBarPosition()) {
        case Enum::ScrollBarLeft:
            rect.setLeft(_scrollBar->geometry().right() + 1);
            break;
        case Enum::ScrollBarRight:
            rect.setRight(_scrollBar->geometry().left() - 1);
            break;
        case Enum::ScrollBarHidden:
            break;
        }
    }
    return rect;
}

void TerminalView::updateHostGeometry()
{
    if (_sceneMode || !_hostWidget) {
        return;
    }
    const QRect host = hostRect();
    _hostWidget->setGeometry(host);
    // The item keeps the facade's coordinates; the host shows the part it covers.
    setPosition(QPointF(-host.left(), -host.top()));
    QQuickItem::setSize(_display->size());
}

void TerminalView::updatePolish()
{
    if (!_display) {
        return;
    }

    // Translucent windows get an alpha channel, opaque ones don't, as the widget backing store did,
    // so text antialiasing matches.
    const bool translucent = this->translucent();
    const QImage::Format format = translucent ? QImage::Format_ARGB32_Premultiplied : QImage::Format_RGB32;
    const qreal dpr = _sceneMode ? (window() ? window()->effectiveDevicePixelRatio() : 1.0) : _display->devicePixelRatio();
    const QSize pixelSize = (QSizeF(_display->size()) * dpr).toSize();
    // Fonts resolve against the paint device's logical DPI, so the image takes the widget's.
    const int dotsPerMeterX = qRound(_display->logicalDpiX() / 0.0254);
    const int dotsPerMeterY = qRound(_display->logicalDpiY() / 0.0254);
    if (_snapshot.size() != pixelSize || _snapshot.format() != format || _snapshot.devicePixelRatio() != dpr
        || _snapshot.dotsPerMeterX() != dotsPerMeterX || _snapshot.dotsPerMeterY() != dotsPerMeterY) {
        _snapshot = QImage(pixelSize, format);
        _snapshot.setDevicePixelRatio(dpr);
        _snapshot.setDotsPerMeterX(dotsPerMeterX);
        _snapshot.setDotsPerMeterY(dotsPerMeterY);
        _snapshot.fill(Qt::transparent);
        _pendingRegion = QRegion(_display->rect());
    }

    // Mid-resize the image can be smaller than the new size; the resize repaints when done.
    if (_pendingRegion.isEmpty() || _snapshot.isNull() || _image == nullptr || _imageSize < _lines * _columns) {
        return;
    }

    const QRegion region = _pendingRegion & _display->rect();
    _pendingRegion = QRegion();
    {
        QPainter paint(&_snapshot);
        // What QWidget::initPainter() gave the widget's painter; TerminalPainter builds on it.
        const QPalette& palette = _display->palette();
        paint.setPen(QPen(palette.brush(_display->foregroundRole()), 1));
        paint.setBackground(palette.brush(_display->backgroundRole()));
        paint.setFont(_display->font());
        paint.setClipRegion(region);
        if (translucent) {
            paint.setCompositionMode(QPainter::CompositionMode_Source);
            paint.fillRect(region.boundingRect(), Qt::transparent);
            paint.setCompositionMode(QPainter::CompositionMode_SourceOver);
        }
        paintRegion(paint, region);
    }
    QQuickPaintedItem::update(region.boundingRect());
}

void TerminalView::paint(QPainter* painter)
{
    painter->drawImage(QPointF(0, 0), _snapshot);
}

void TerminalView::scrollSnapshot(int dy, const QRect& area)
{
    const QRect rect = area & _display->rect();
    if (dy == 0 || rect.isEmpty()) {
        return;
    }

    const qreal dpr = _snapshot.devicePixelRatio();
    const QRect dest = rect.translated(0, dy) & rect;
    const QRect pixelDest = QRectF(QRectF(dest).topLeft() * dpr, QSizeF(dest.size()) * dpr).toAlignedRect() & _snapshot.rect();
    const int pixelDy = qRound(dy * dpr);
    if (!_snapshot.isNull() && !pixelDest.isEmpty()) {
        const int bytesPerPixel = _snapshot.depth() / 8;
        const int length = pixelDest.width() * bytesPerPixel;
        const int offset = pixelDest.left() * bytesPerPixel;
        if (dy < 0) {
            for (int y = pixelDest.top(); y <= pixelDest.bottom(); ++y) {
                memmove(_snapshot.scanLine(y) + offset, _snapshot.constScanLine(y - pixelDy) + offset, length);
            }
        } else {
            for (int y = pixelDest.bottom(); y >= pixelDest.top(); --y) {
                memmove(_snapshot.scanLine(y) + offset, _snapshot.constScanLine(y - pixelDy) + offset, length);
            }
        }
    }

    // Pending repaints move with the text, and the uncovered strip is drawn again.
    const QRegion pendingInRect = _pendingRegion & rect;
    _pendingRegion -= pendingInRect;
    _pendingRegion += pendingInRect.translated(0, dy) & rect;
    update(QRegion(rect) - dest);
    QQuickPaintedItem::update(rect);
}

/* ------------------------------------------------------------------------- */
/*                                                                           */
/*                         Screen window and drag target                     */
/*                                                                           */
/* ------------------------------------------------------------------------- */

void TerminalView::setScreenWindow(ScreenWindow* window)
{
    // disconnect existing screen window if any
    if (!_screenWindow.isNull()) {
        disconnect(_screenWindow, nullptr, this, nullptr);
    }

    _screenWindow = window;

    if (!_screenWindow.isNull()) {
        connect(_screenWindow.data(), &Konsole::ScreenWindow::outputChanged, this, &TerminalView::updateImage);
        // The old and the new result line's highlight span the line, not only changed text.
        connect(_screenWindow.data(), &Konsole::ScreenWindow::currentResultLineChanged, this, [this]() {
            update(_searchResultRect);
            if (_screenWindow && _screenWindow->currentResultLine() != -1) {
                update(highdpi_adjust_rect(QRect(0,
                    _contentRect.top() + (_screenWindow->currentResultLine() - _screenWindow->currentLine()) * _terminalFont->fontHeight(),
                    _columns * _terminalFont->fontWidth(),
                    _terminalFont->fontHeight())));
            }
        });
        connect(_screenWindow.data(), &Konsole::ScreenWindow::currentResultLineChanged, this, &TerminalView::updateImage);
        connect(_screenWindow.data(), &Konsole::ScreenWindow::outputChanged, this, [this]() {
            _filterUpdateRequired = true;
        });
        connect(_screenWindow.data(), &Konsole::ScreenWindow::screenAboutToChange, this, [this]() {
            _iPntSel = QPoint(-1, -1);
            _pntSel = QPoint(-1, -1);
            _tripleSelBegin = QPoint(-1, -1);
        });
        connect(_screenWindow.data(), &Konsole::ScreenWindow::scrolled, this, [this]() {
            _filterUpdateRequired = true;
        });
        connect(_screenWindow.data(), &Konsole::ScreenWindow::outputChanged, this, []() {
            QGuiApplication::inputMethod()->update(Qt::ImCursorRectangle);
        });
        if (_wallpaper->isAnimated()) {
            QTimer* frameTimer = new QTimer(this);
            connect(frameTimer, &QTimer::timeout, this, [this]() -> void {
                update();
            });
            frameTimer->start(_wallpaper->getFrameDelay());
        }
        _screenWindow->setWindowLines(_lines);

        auto profile = SessionManager::instance()->sessionProfile(_sessionController->session());
        _screenWindow->screen()->setReflowLines(profile->property<bool>(Profile::ReflowLines));
        _screenWindow->screen()->setIgnoreWcWidth(profile->property<bool>(Profile::IgnoreWcWidth));
        _screenWindow->screen()->setEnableUrlExtractor(profile->allowEscapedLinks());

        if (_screenWindow->screen()->urlExtractor()) {
            _screenWindow->screen()->urlExtractor()->setAllowedLinkSchema(profile->escapedLinksSchema());
            connect(_sessionController->session()->emulation(),
                &Emulation::toggleUrlExtractionRequest,
                _screenWindow->screen()->urlExtractor(),
                &EscapeSequenceUrlExtractor::toggleUrlInput);
        }
    }
}

static UCharDirection BiDiClass([[maybe_unused]] const void* context, UChar32 c)
{
    if (c >= 0x2500 && c <= 0x25ff) {
        return U_LEFT_TO_RIGHT;
    }
    return U_CHAR_DIRECTION_COUNT;
};

int TerminalView::loc(int x, int y) const
{
    if (y < 0 || y > _lines) {
        sonicDebug() << "Y: " << y << "Lines" << _lines;
    }
    if (x < 0 || x > _columns) {
        sonicDebug() << "X" << x << "Columns" << _columns;
    }

    Q_ASSERT(y >= 0 && y < _lines);
    Q_ASSERT(x >= 0 && x < _columns);
    x = qBound(0, x, _columns - 1);
    y = qBound(0, y, _lines - 1);

    return y * _columns + x;
}

void TerminalView::setupHeaderVisibility()
{
    _headerBar->applyVisibilitySettings();
    calcGeometry();
    updateHostGeometry();
}

void TerminalView::hideDragTarget()
{
    _drawOverlay = false;
    update();
}

void TerminalView::showDragTarget(const QPoint& cursorPos)
{
    using EdgeDistance = std::pair<int, Qt::Edge>;
    const int width = _display->width();
    const int height = _display->height();
    auto closerToEdge = std::min<EdgeDistance>(
        {{cursorPos.x(), Qt::LeftEdge}, {cursorPos.y(), Qt::TopEdge}, {width - cursorPos.x(), Qt::RightEdge}, {height - cursorPos.y(), Qt::BottomEdge}},
        [](const EdgeDistance& left, const EdgeDistance& right) -> bool {
            return left.first < right.first;
        });
    if (_overlayEdge == closerToEdge.second) {
        return;
    }
    _overlayEdge = closerToEdge.second;
    _drawOverlay = true;
    update();
}

/* ------------------------------------------------------------------------- */
/*                                                                           */
/*                             Display Operations                            */
/*                                                                           */
/* ------------------------------------------------------------------------- */

void TerminalView::setKeyboardCursorShape(Enum::CursorShapeEnum shape)
{
    _cursorShape = shape;
}

void TerminalView::setCursorStyle(Enum::CursorShapeEnum shape, bool isBlinking, bool isAnimating, const QColor& customColor)
{
    setKeyboardCursorShape(shape);

    setBlinkingCursorEnabled(isBlinking);

    setAnimatingCursorEnabled(isAnimating);
    if (customColor.isValid()) {
        _terminalColor->setCursorColor(customColor);
    }

    // when the cursor shape and blinking state are changed via the
    // Set Cursor Style (DECSCUSR) escape sequences in vim, and if the
    // cursor isn't set to blink, the cursor shape doesn't actually
    // change until the cursor is moved by the user; calling update()
    // makes the cursor shape get updated sooner.
    if (!isBlinking) {
        update();
    }
}

void TerminalView::resetCursorStyle()
{
    Q_ASSERT(_sessionController != nullptr);
    Q_ASSERT(!_sessionController->session().isNull());

    Profile::Ptr currentProfile = SessionManager::instance()->sessionProfile(_sessionController->session());

    if (currentProfile != nullptr) {
        auto shape = static_cast<Enum::CursorShapeEnum>(currentProfile->property<int>(Profile::CursorShape));

        setKeyboardCursorShape(shape);
        setBlinkingCursorEnabled(currentProfile->blinkingCursorEnabled());
        setAnimatingCursorEnabled(currentProfile->animatingCursorEnabled());
    }
}

void TerminalView::setWallpaper(const ColorSchemeWallpaper::Ptr& p)
{
    _wallpaper = p;
}

void TerminalView::scrollScreenWindow(enum ScreenWindow::RelativeScrollMode mode, int amount)
{
    _screenWindow->scrollBy(mode, amount, _scrollBar->scrollFullPage());
    _screenWindow->setTrackOutput(_screenWindow->atEndOfOutput());
    updateImage();
    viewScrolledByUser();
}

void TerminalView::processFilters()
{
    if (_screenWindow.isNull()) {
        return;
    }

    if (!_filterUpdateRequired) {
        return;
    }

    const QRegion preUpdateHotSpots = _filterChain->hotSpotRegion();

    // use _screenWindow->getImage() here rather than _image because
    // other classes may call processFilters() when this display's
    // ScreenWindow emits a scrolled() signal - which will happen before
    // updateImage() is called on the display and therefore _image is
    // out of date at this point
    _filterChain->setImage(_screenWindow->getImage(), _screenWindow->windowLines(), _screenWindow->windowColumns(), _screenWindow->getLineProperties());
    _filterChain->process();

    const QRegion postUpdateHotSpots = _filterChain->hotSpotRegion();

    update(preUpdateHotSpots | postUpdateHotSpots);
    _filterUpdateRequired = false;
}

void TerminalView::updateImage()
{
    if (_screenWindow.isNull()) {
        return;
    }

    // Better control over screen resizing visual glitches
    _screenWindow->updateCurrentLine();

    // optimization - scroll the existing image where possible and
    // avoid expensive text drawing for parts of the image that
    // can simply be moved up or down
    // disable this shortcut for transparent konsole with scaled pixels, otherwise we get rendering artifacts, see BUG 350651
    if (!(WindowSystemInfo::HAVE_TRANSPARENCY && (qApp->devicePixelRatio() > 1.0)) && _wallpaper->isNull() && !_searchBar->isVisible()) {
        // if the flow control warning is enabled this will interfere with the
        // scrolling optimizations and cause artifacts.  the simple solution here
        // is to just disable the optimization whilst it is visible
        if (!((_outputSuspendedMessageWidget != nullptr) && _outputSuspendedMessageWidget->isVisible())
            && !((_readOnlyMessageWidget != nullptr) && _readOnlyMessageWidget->isVisible())) {
            // hide terminal size label to prevent it being scrolled and show again after scroll
            const bool viewResizeWidget = (_resizeWidget != nullptr) && _resizeWidget->isVisible();
            if (viewResizeWidget) {
                _resizeWidget->hide();
            }
            _scrollBar->scrollImage(_screenWindow->scrollCount(), _screenWindow->scrollRegion(), _image, _imageSize);
            if (viewResizeWidget) {
                _resizeWidget->show();
            }
        }
    }

    if (_image == nullptr) {
        // Create _image.
        // The emitted changedContentSizeSignal also leads to getImage being recreated, so do this first.
        updateImageSize();
    }

    Character* const newimg = _screenWindow->getImage();
    const int lines = _screenWindow->windowLines();
    const int columns = _screenWindow->windowColumns();
    QVector<LineProperty> newLineProperties = _screenWindow->getLineProperties();

    _scrollBar->setScroll(_screenWindow->currentLine(), _screenWindow->lineCount());

    Q_ASSERT(_usedLines <= _lines);
    Q_ASSERT(_usedColumns <= _columns);

    int y;
    int x;
    int len;

    const QPoint tL = _display->contentsRect().topLeft();
    const int tLx = tL.x();
    const int tLy = tL.y();
    _hasTextBlinker = false;

    CharacterColor cf; // undefined

    const int linesToUpdate = qBound(0, lines, _lines);
    const int columnsToUpdate = qBound(0, columns, _columns);

    auto dirtyMask = new char[columnsToUpdate + 2];
    QRegion dirtyRegion;

    std::optional<int> startDirtyIndex;
    std::optional<int> endDirtyIndex;

    for (y = 0; y < linesToUpdate; ++y) {
        const Character* currentLine = &_image[y * _columns];
        const Character* const newLine = &newimg[y * columns];

        bool updateLine = false;

        // The dirty mask indicates which characters need repainting. We also
        // mark surrounding neighbors dirty, in case the character exceeds
        // its cell boundaries
        memset(dirtyMask, 0, columnsToUpdate + 2);

        for (x = 0; x < columnsToUpdate; ++x) {
            if (newLine[x] != currentLine[x]) {
                dirtyMask[x] = 1;

                const int indexInImage = (y * columns) + x;
                if (!startDirtyIndex) {
                    startDirtyIndex = indexInImage;
                }
                endDirtyIndex = indexInImage;
            }
        }

        if (!_resizing) { // not while _resizing, we're expecting a paintEvent
            for (x = 0; x < columnsToUpdate; ++x) {
                _hasTextBlinker |= newLine[x].rendition.f.blink;

                // Start drawing if this character or the next one differs.
                // We also take the next one into account to handle the situation
                // where characters exceed their cell width.
                if (dirtyMask[x] != 0) {
                    if (newLine[x + 0].isRightHalfOfDoubleWide()) {
                        continue;
                    }
                    const bool lineDraw = LineBlockCharacters::canDraw(newLine[x + 0].character);
                    const bool doubleWidth = (x + 1 == columnsToUpdate) ? false : newLine[x + 1].isRightHalfOfDoubleWide();
                    const RenditionFlags cr = newLine[x].rendition.all;
                    const CharacterColor clipboard = newLine[x].backgroundColor;
                    if (newLine[x].foregroundColor != cf) {
                        cf = newLine[x].foregroundColor;
                    }
                    const int lln = columnsToUpdate - x;
                    for (len = 1; len < lln; ++len) {
                        const Character& ch = newLine[x + len];

                        if (ch.isRightHalfOfDoubleWide()) {
                            continue; // Skip trailing part of multi-col chars.
                        }

                        const bool nextIsDoubleWidth = (x + len + 1 == columnsToUpdate) ? false : newLine[x + len + 1].isRightHalfOfDoubleWide();

                        if (ch.foregroundColor != cf || ch.backgroundColor != clipboard || (ch.rendition.all & ~RE_EXTENDED_CHAR) != (cr & ~RE_EXTENDED_CHAR)
                            || (dirtyMask[x + len] == 0) || LineBlockCharacters::canDraw(ch.character) != lineDraw || nextIsDoubleWidth != doubleWidth) {
                            break;
                        }
                    }
                    updateLine = true;
                    x += len - 1;
                }
            }
        }

        if (y >= _lineProperties.count() || y >= newLineProperties.count() || _lineProperties[y] != newLineProperties[y]) {
            updateLine = true;
        }

        // if the characters on the line are different in the old and the new _image
        // then this line must be repainted.
        if (updateLine) {
            // add the area occupied by this line to the region which needs to be
            // repainted
            QRect dirtyRect = QRect(_contentRect.left() + tLx,
                _contentRect.top() + tLy + _terminalFont->fontHeight() * y,
                _terminalFont->fontWidth() * columnsToUpdate,
                _terminalFont->fontHeight());

            dirtyRegion |= highdpi_adjust_rect(dirtyRect);
        }

        // replace the line of characters in the old _image with the
        // current line of the new _image
        memcpy((void*)currentLine, (const void*)newLine, columnsToUpdate * sizeof(Character));
    }
    _lineProperties = newLineProperties;

    // if the new _image is smaller than the previous _image, then ensure that the area
    // outside the new _image is cleared
    if (linesToUpdate < _usedLines) {
        dirtyRegion |= highdpi_adjust_rect(QRect(_contentRect.left() + tLx,
            _contentRect.top() + tLy + _terminalFont->fontHeight() * linesToUpdate,
            _terminalFont->fontWidth() * _columns,
            _terminalFont->fontHeight() * (_usedLines - linesToUpdate)));
    }
    _usedLines = linesToUpdate;

    if (columnsToUpdate < _usedColumns) {
        dirtyRegion |= highdpi_adjust_rect(QRect(_contentRect.left() + tLx + columnsToUpdate * _terminalFont->fontWidth(),
            _contentRect.top() + tLy,
            _terminalFont->fontWidth() * (_usedColumns - columnsToUpdate),
            _terminalFont->fontHeight() * _lines));
    }
    _usedColumns = columnsToUpdate;

    dirtyRegion |= _inputMethodData.previousPreeditRect;

    if ((_screenWindow->currentResultLine() != -1) && (_screenWindow->scrollCount() != 0)) {
        // De-highlight previous result region
        dirtyRegion |= _searchResultRect;
        // Highlight new result region
        dirtyRegion |= highdpi_adjust_rect(QRect(0,
            _contentRect.top() + (_screenWindow->currentResultLine() - _screenWindow->currentLine()) * _terminalFont->fontHeight(),
            _columns * _terminalFont->fontWidth(),
            _terminalFont->fontHeight()));
    }

    if (_scrollBar->highlightScrolledLines().isEnabled()) {
        dirtyRegion |= _terminalPainter->highlightScrolledLinesRegion(_scrollBar);
    }
    _screenWindow->resetScrollCount();

    // update the parts of the display which have changed
    if (_screenWindow->screen()->hasGraphics()) {
        update();
    } else {
        update(dirtyRegion);
    }

    if (_allowBlinkingText && _hasTextBlinker && !_blinkTextTimer->isActive()) {
        _blinkTextTimer->start();
    }
    if (!_hasTextBlinker && _blinkTextTimer->isActive()) {
        _blinkTextTimer->stop();
        _textBlinking = false;
    }
    delete[] dirtyMask;

#ifndef QT_NO_ACCESSIBILITY
    QAccessibleEvent dataChangeEvent(_display, QAccessible::VisibleDataChanged);
    QAccessible::updateAccessibility(&dataChangeEvent);
    QAccessibleTextCursorEvent cursorEvent(_display, _usedColumns * _screenWindow->screen()->getCursorY() + _screenWindow->screen()->getCursorX());
    QAccessible::updateAccessibility(&cursorEvent);

    if (startDirtyIndex && endDirtyIndex) {
        const auto maxIndex = _usedLines * _usedColumns;

        // Ensure our indices are in-bounds. It can happen that we have more dirty cells than are on the display. Notably when shrinking the window
        // we may have output stream past the current Display region. Let's make sure we aren't tapping into invalid inices when that happens.
        startDirtyIndex = qBound(0, *startDirtyIndex, maxIndex);
        endDirtyIndex = qBound(*startDirtyIndex, *endDirtyIndex, maxIndex);

        Q_ASSERT(endDirtyIndex <= maxIndex);
        Q_ASSERT(endDirtyIndex >= startDirtyIndex);
        const QString newText = _screenWindow->screen()->text(*startDirtyIndex, *endDirtyIndex, Screen::PreserveLineBreaks);
        QAccessibleTextUpdateEvent textUpdateEvent(_display, 0, QString(), newText);
        QAccessible::updateAccessibility(&textUpdateEvent);
    }
#endif
}

void TerminalView::showResizeNotification()
{
    _linesAtLastOsd = _lines;
    _columnsAtLastOsd = _columns;
    showNotification(i18n("Size: %1 x %2", _columns, _lines));
}

void TerminalView::showNotification(QString text)
{
    if ((text.isEmpty() || _showTerminalSizeHint) && _display->isVisible()) {
        if (_resizeWidget == nullptr) {
            _resizeWidget = new QLabel(text, _display);
            _resizeWidget->setMinimumWidth(_resizeWidget->fontMetrics().boundingRect(text).width());
            _resizeWidget->setMinimumHeight(_resizeWidget->sizeHint().height());
            _resizeWidget->setAlignment(Qt::AlignCenter);

            _resizeWidget->setStyleSheet(QStringLiteral("background-color:palette(window);border-style:solid;border-width:1px;border-color:palette(dark)"));

            _resizeTimer = new QTimer(this);
            _resizeTimer->setInterval(SIZE_HINT_DURATION);
            _resizeTimer->setSingleShot(true);
            connect(_resizeTimer, &QTimer::timeout, _resizeWidget, &QLabel::hide);
        }
        _resizeWidget->setText(text);
        _resizeWidget->setMinimumWidth(_resizeWidget->fontMetrics().boundingRect(text).width() + 16);
        _resizeWidget->move((_display->width() - _resizeWidget->width()) / 2, (_display->height() - _resizeWidget->height()) / 2 + 20);
        _resizeWidget->show();
        _resizeTimer->start();
        Q_EMIT labelsChanged();
    }
}

void TerminalView::paintRegion(QPainter& paint, const QRegion& paintRegion)
{
    if (_linesAtLastOsd != _lines || _columnsAtLastOsd != _columns) {
        showResizeNotification();
    }

    const int width = _display->width();
    const int height = _display->height();

    // Determine which characters should be repainted (1 region unit = 1 character)
    QRegion dirtyImageRegion;
    const QRegion region = paintRegion & _display->contentsRect();

    for (const QRect& rect : region) {
        dirtyImageRegion += widgetToImage(rect);
        // We can use the opacity settings only if we are in a top level window which actually supports opacity.
        // Many apps that use a konsole part such as kate or dolphin don't for performance reasons.
        // This can cause repaint glitches on backends that require explicit damage information.
        const bool useOpacity = translucent();
        _terminalPainter->drawBackground(paint, rect, _terminalColor->backgroundColor(), useOpacity);
    }

    if (_displayVerticalLine) {
        const int fontWidth = _terminalFont->fontWidth();
        const int x = (fontWidth / 2) + (fontWidth * _displayVerticalLineAtChar);
        const QColor lineColor = _terminalColor->foregroundColor();

        paint.setPen(lineColor);
        paint.drawLine(QPoint(x, 0), QPoint(x, height));
    }

    // only turn on text anti-aliasing, never turn on normal antialiasing
    // set https://bugreports.qt.io/browse/QTBUG-66036
    paint.setRenderHint(QPainter::TextAntialiasing, _terminalFont->antialiasText());

    for (const QRect& rect : std::as_const(dirtyImageRegion)) {
        _terminalPainter->drawContents(_image, paint, rect, false, _imageSize, _bidiEnabled, _lineProperties, _screenWindow->screen()->ulColorTable());
    }

    if (_screenWindow->currentResultLine() != -1) {
        _searchResultRect.setRect(0,
            _contentRect.top() + (_screenWindow->currentResultLine() - _screenWindow->currentLine()) * _terminalFont->fontHeight(),
            _columns * _terminalFont->fontWidth(),
            _terminalFont->fontHeight());
        _searchResultRect = highdpi_adjust_rect(_searchResultRect);
        _terminalPainter->drawCurrentResultRect(paint, _searchResultRect);
    }

    if (_scrollBar->highlightScrolledLines().isEnabled()) {
        _terminalPainter->highlightScrolledLines(paint, _scrollBar->highlightScrolledLines().isTimerActive(), _scrollBar->highlightScrolledLines().rect());
    }
    _terminalPainter->drawInputMethodPreeditString(paint, preeditRect(), _inputMethodData, _image);
    paintFilters(paint);

    const bool drawBorder = _borderWhenActive && viewHasFocus();
    if (drawBorder) {
        paint.setPen(_focusBorderColor);
        const auto x = _scrollBar->scrollBarPosition() == Enum::ScrollBarLeft ? _scrollBar->width() : 0;
        const auto sb = _scrollBar->scrollBarPosition() != Enum::ScrollBarHidden ? _scrollBar->width() : 0;
        const auto y = _headerBar->isVisible() ? _headerBar->height() : 0;
        paint.drawRect(x, y, width - sb - 1, height - y - 1);
    }

    const bool drawDimmed = _dimWhenInactive && !viewHasFocus();
    if (drawDimmed) {
        const QColor dimColor(0, 0, 0, _dimValue);
        for (const QRect& rect : region) {
            paint.fillRect(rect, dimColor);
        }
    }

    if (_drawOverlay) {
        const auto y = _headerBar->isVisible() ? _headerBar->height() : 0;
        const auto rect = _overlayEdge == Qt::LeftEdge ? QRect(0, y, width / 2, height)
            : _overlayEdge == Qt::TopEdge              ? QRect(0, y, width, height / 2)
            : _overlayEdge == Qt::RightEdge            ? QRect(width - width / 2, y, width / 2, height)
                                                       : QRect(0, height - height / 2, width, height / 2);

        paint.setRenderHint(QPainter::Antialiasing);
        paint.setPen(Qt::NoPen);
        paint.setBrush(QColor(100, 100, 100, 127));
        paint.drawRect(rect);
    }
}

QPoint TerminalView::cursorPosition() const
{
    if (!_screenWindow.isNull()) {
        return _screenWindow->cursorPosition();
    } else {
        return {0, 0};
    }
}

void TerminalView::setVisualCursorPosition(int x)
{
    _visualCursorPosition = {x, cursorPosition().y()};
}

void TerminalView::setHoverLinkIndicator(QString text)
{
    _hoverLinkIndicator->setVisible(!text.isEmpty());
    _hoverLinkIndicator->setText(text);
    _hoverLinkIndicator->adjustSize();
    Q_EMIT labelsChanged();
}

bool TerminalView::isCursorOnDisplay() const
{
    return cursorPosition().x() < _columns && cursorPosition().y() < _lines;
}

FilterChain* TerminalView::filterChain() const
{
    return _filterChain;
}

void TerminalView::paintFilters(QPainter& painter)
{
    if (_filterUpdateRequired) {
        return;
    }

    _filterChain->paint(_display, painter);
}

QRect TerminalView::imageToWidget(const QRect& imageArea) const
{
    QRect result;
    const int fontWidth = _terminalFont->fontWidth();
    const int fontHeight = _terminalFont->fontHeight();
    result.setLeft(_contentRect.left() + fontWidth * imageArea.left());
    result.setTop(_contentRect.top() + fontHeight * imageArea.top());
    result.setWidth(fontWidth * imageArea.width());
    result.setHeight(fontHeight * imageArea.height());

    return result;
}

QRect TerminalView::widgetToImage(const QRect& widgetArea) const
{
    QRect result;
    const int fontWidth = _terminalFont->fontWidth();
    const int fontHeight = _terminalFont->fontHeight();
    const QRect contents = _display->contentsRect();
    result.setLeft(qBound(0, (widgetArea.left() - contents.left() - _contentRect.left()) / fontWidth, _usedColumns - 1));
    result.setTop(qBound(0, (widgetArea.top() - contents.top() - _contentRect.top()) / fontHeight, _usedLines - 1));
    result.setRight(qBound(0, (widgetArea.right() - contents.left() - _contentRect.left()) / fontWidth, _usedColumns - 1));
    result.setBottom(qBound(0, (widgetArea.bottom() - contents.top() - _contentRect.top()) / fontHeight, _usedLines - 1));
    return result;
}

/* ------------------------------------------------------------------------- */
/*                                                                           */
/*                          Blinking Text & Cursor                           */
/*                                                                           */
/* ------------------------------------------------------------------------- */

void TerminalView::setBlinkingCursorEnabled(bool blink)
{
    _allowBlinkingCursor = blink;

    if (blink && !_blinkCursorTimer->isActive()) {
        _blinkCursorTimer->start();
    }

    if (!blink && _blinkCursorTimer->isActive()) {
        _blinkCursorTimer->stop();
        if (_cursorBlinking) {
            // if cursor is blinking(hidden), blink it again to make it show
            _cursorBlinking = false;
            updateCursor();
        }
        Q_ASSERT(!_cursorBlinking);
    }
}

void TerminalView::setAnimatingCursorEnabled(bool animate)
{
    _allowAnimatingCursor = animate;
    _cursorAnimating = animate;
}

void TerminalView::setBlinkingTextEnabled(bool blink)
{
    _allowBlinkingText = blink;

    if (blink && !_blinkTextTimer->isActive()) {
        _blinkTextTimer->start();
    }

    if (!blink && _blinkTextTimer->isActive()) {
        _blinkTextTimer->stop();
        _textBlinking = false;
    }
}

void TerminalView::focusOutEvent(QFocusEvent*)
{
    // trigger a repaint of the cursor so that it is both:
    //
    //   * visible (in case it was hidden during blinking)
    //   * drawn in a focused out state
    _cursorBlinking = false;
    updateCursor();

    // suppress further cursor blinking
    _blinkCursorTimer->stop();
    Q_ASSERT(!_cursorBlinking);

    // if text is blinking (hidden), blink it again to make it shown
    if (_textBlinking) {
        blinkTextEvent();
    }

    // suppress further text blinking
    _blinkTextTimer->stop();
    Q_ASSERT(!_textBlinking);

    // If waiting for a triple click - losing focus cancels that (do the pending copy)
    copyToX11Selection(true);

    if (_sceneMode) {
        // Focus moving into the pane's find bar or header bar arrives after this event.
        QTimer::singleShot(0, this, [this] {
            setCompositeFocus(viewHasFocus() || _partHasFocus);
        });
    }
}

bool TerminalView::followsFacade() const
{
    return _followsFacade;
}

void TerminalView::setFollowsFacade(bool follows)
{
    if (_followsFacade != follows) {
        _followsFacade = follows;
        Q_EMIT followsFacadeChanged();
    }
}

QLabel* TerminalView::hoverLinkLabel() const
{
    return _hoverLinkIndicator;
}

QLabel* TerminalView::resizeLabel() const
{
    return _resizeWidget;
}

bool TerminalView::partHasFocus() const
{
    return _partHasFocus;
}

void TerminalView::setPartHasFocus(bool focused)
{
    if (_partHasFocus == focused) {
        return;
    }
    _partHasFocus = focused;
    if (_sceneMode) {
        setCompositeFocus(viewHasFocus() || _partHasFocus);
    }
    Q_EMIT partHasFocusChanged();
}

void TerminalView::focusInEvent(QFocusEvent*)
{
    if (_sceneMode) {
        setCompositeFocus(true);
    }
    if (_allowBlinkingCursor) {
        _blinkCursorTimer->start();
    }

    updateCursor();

    if (_allowBlinkingText && _hasTextBlinker) {
        _blinkTextTimer->start();
    }
}

void TerminalView::blinkTextEvent()
{
    Q_ASSERT(_allowBlinkingText);

    _textBlinking = !_textBlinking;

    // TODO: Optimize to only repaint the areas of the widget where there is
    // blinking text rather than repainting the whole widget.
    update();
}

void TerminalView::blinkCursorEvent()
{
    Q_ASSERT(_allowBlinkingCursor);

    _cursorBlinking = !_cursorBlinking;
    updateCursor();
}

void TerminalView::updateCursor()
{
    if (!isCursorOnDisplay()) {
        return;
    }

    const int cursorLocation = loc(cursorPosition().x(), cursorPosition().y());
    Q_ASSERT(cursorLocation < _imageSize);

    int charWidth = _image[cursorLocation].width();
    QRect cursorRect = imageToWidget(highdpi_adjust_rect(QRect(_visualCursorPosition, QSize(charWidth, 1))));
    update(cursorRect);
}

/* ------------------------------------------------------------------------- */
/*                                                                           */
/*                          Geometry & Resizing                              */
/*                                                                           */
/* ------------------------------------------------------------------------- */

void TerminalView::widgetResized()
{
    if (_display->contentsRect().isValid()) {
        // NOTE: This calls setTabText() in TabbedViewContainer::updateTitle(),
        // which might update the widget size again. New resizeEvent
        // won't be called, do not rely on new sizes before this call.
        updateImageSize();
        updateImage();
    }

    const auto scrollBarWidth = _scrollBar->scrollBarPosition() != Enum::ScrollBarHidden ? _scrollBar->width() : 0;
    const auto headerHeight = _headerBar->isVisible() ? _headerBar->height() : 0;

    const auto x = _display->width() - scrollBarWidth - _searchBar->width();
    const auto y = headerHeight;
    _searchBar->move(x, y);

    _hoverLinkIndicator->move(0, _display->height() - _hoverLinkIndicator->height());
    updateHostGeometry();
}

void TerminalView::propagateSize()
{
    if (_image != nullptr) {
        updateImageSize();
    }
}

void TerminalView::updateImageSize()
{
    Character* oldImage = _image;
    const int oldLines = _lines;
    const int oldColumns = _columns;

    makeImage();

    if (oldImage != nullptr) {
        // copy the old image to reduce flicker
        int lines = qMin(oldLines, _lines);
        int columns = qMin(oldColumns, _columns);
        for (int line = 0; line < lines; line++) {
            memcpy((void*)&_image[_columns * line], (void*)&oldImage[oldColumns * line], columns * sizeof(Character));
        }
        delete[] oldImage;
    }

    if (!_screenWindow.isNull()) {
        _screenWindow->setWindowLines(_lines);
        _sessionController->setSelectMode(false);
    }

    _resizing = (oldLines != _lines) || (oldColumns != _columns);

    if (_resizing) {
        _iPntSel = QPoint(-1, -1);
        _pntSel = QPoint(-1, -1);
        _tripleSelBegin = QPoint(-1, -1);
        Q_EMIT _display->changedContentSizeSignal(_contentRect.height(), _contentRect.width()); // expose resizeEvent
    }

    _resizing = false;

    // Not from calcGeometry(): resizing the host renders at once, and the image must match first.
    updateHostGeometry();
}

void TerminalView::makeImage()
{
    _wallpaper->load();

    calcGeometry();

    // confirm that array will be of non-zero size, since the painting code
    // assumes a non-zero array length
    Q_ASSERT(_lines > 0 && _columns > 0);
    Q_ASSERT(_usedLines <= _lines && _usedColumns <= _columns);

    _imageSize = _lines * _columns;

    _image = new Character[_imageSize];

    clearImage();
}

void TerminalView::clearImage()
{
    std::fill(_image, _image + _imageSize, Screen::DefaultChar);
}

void TerminalView::calcGeometry()
{
    const auto headerHeight = _headerBar->isVisible() ? _headerBar->height() : 0;
    const QRect contents = _display->contentsRect();

    _scrollBar->resize(_scrollBar->sizeHint().width(), // width
        contents.height() - headerHeight // height
    );

    _contentRect = contents.adjusted(
        _margin + (_scrollBar->highlightScrolledLines().isEnabled() ? _scrollBar->highlightScrolledLines().HIGHLIGHT_SCROLLED_LINES_WIDTH : 0),
        _margin,
        -_margin - (_scrollBar->highlightScrolledLines().isEnabled() ? _scrollBar->highlightScrolledLines().HIGHLIGHT_SCROLLED_LINES_WIDTH : 0),
        -_margin);

    switch (_scrollBar->scrollBarPosition()) {
    case Enum::ScrollBarHidden:
        break;
    case Enum::ScrollBarLeft:
        _contentRect.setLeft(_contentRect.left() + _scrollBar->width());
        _scrollBar->move(contents.left(), contents.top() + headerHeight);
        break;
    case Enum::ScrollBarRight:
        _contentRect.setRight(_contentRect.right() - _scrollBar->width());
        _scrollBar->move(contents.left() + contents.width() - _scrollBar->width(), contents.top() + headerHeight);
        break;
    }

    _contentRect.setTop(_contentRect.top() + headerHeight);

    int fontWidth = _terminalFont->fontWidth();

    // ensure that display is always at least one column wide,
    // and clamp it to MAX_LINE_WIDTH-1 wide to prevent text shaping buffer overflows
    _columns = qBound(1, _contentRect.width() / fontWidth, MAX_LINE_WIDTH - 1);
    _usedColumns = qMin(_usedColumns, _columns);

    // ensure that display is always at least one line high
    _lines = qMax(1, _contentRect.height() / _terminalFont->fontHeight());
    _usedLines = qMin(_usedLines, _lines);

    if (_centerContents) {
        QSize unusedPixels = _contentRect.size() - QSize(_columns * fontWidth, _lines * _terminalFont->fontHeight());
        _contentRect.adjust(unusedPixels.width() / 2, unusedPixels.height() / 2, 0, 0);
    }
}

// calculate the needed size, this must be synced with calcGeometry()
void TerminalView::setSize(int columns, int lines)
{
    const int scrollBarWidth = _scrollBar->isHidden() ? 0 : _scrollBar->sizeHint().width();
    const int horizontalMargin = _margin * 2;
    const int verticalMargin = _margin * 2;

    QSize newSize = QSize(horizontalMargin + scrollBarWidth + (columns * _terminalFont->fontWidth()), verticalMargin + (lines * _terminalFont->fontHeight()));

    if (newSize != _display->size()) {
        _size = newSize;
        _display->updateGeometry();
    }
}

QSize TerminalView::sizeHint() const
{
    return _size;
}

// widgetShown and widgetHidden make it appear to other classes that the
// display has been resized when the display is hidden or shown.
void TerminalView::widgetShown()
{
    propagateSize();
    Q_EMIT _display->changedContentSizeSignal(_contentRect.height(), _contentRect.width());
}

void TerminalView::widgetHidden()
{
    Q_EMIT _display->changedContentSizeSignal(_contentRect.height(), _contentRect.width());
}

void TerminalView::setMargin(int margin)
{
    if (margin < 0) {
        margin = 0;
    }
    _margin = margin;
    updateImageSize();
}

void TerminalView::setCenterContents(bool enable)
{
    _centerContents = enable;
    calcGeometry();
    updateHostGeometry();
    update();
}

/* ------------------------------------------------------------------------- */
/*                                                                           */
/*                                  Mouse                                    */
/*                                                                           */
/* ------------------------------------------------------------------------- */

static int mouseButton(int button, Qt::KeyboardModifiers modifiers)
{
    // Modifier keys, we don't support Shift (4), because it's used to bypass Mouse Tracking mode
    if (modifiers & Qt::AltModifier) {
        button += 8;
    }
    if (modifiers & Qt::ControlModifier) {
        button += 16;
    }

    return button;
}

void TerminalView::mousePressEvent(QMouseEvent* ev)
{
    if (_sceneMode) {
        // Qt Quick passes on the second press of a double click as well; widgets get only
        // the double click, so that press is dropped (the double click event follows).
        const QPointF distance = ev->globalPosition() - _lastPressPosition;
        const int maxDistance = QGuiApplication::styleHints()->mouseDoubleClickDistance();
        const bool secondPress = ev->button() == _lastPressButton
            && ev->timestamp() - _lastPressTimestamp < ulong(QGuiApplication::styleHints()->mouseDoubleClickInterval())
            && qAbs(distance.x()) <= maxDistance && qAbs(distance.y()) <= maxDistance;
        _lastPressTimestamp = ev->timestamp();
        _lastPressPosition = ev->globalPosition();
        _lastPressButton = ev->button();
        if (secondPress) {
            // A third press starts over, as Qt's own double click detection does.
            _lastPressButton = Qt::NoButton;
            ev->accept();
            return;
        }
    }
    if (!_display->contentsRect().contains(ev->pos())) {
        return;
    }

    if (!_screenWindow) {
        return;
    }

    if (_possibleTripleClick && (ev->button() == Qt::LeftButton)) {
        mouseTripleClickEvent(ev);
        return;
    }

    // Ignore clicks on the message widget
    if (_readOnlyMessageWidget != nullptr && _readOnlyMessageWidget->isVisible() && _readOnlyMessageWidget->frameGeometry().contains(ev->pos())) {
        return;
    }

    if (_outputSuspendedMessageWidget != nullptr && _outputSuspendedMessageWidget->isVisible()
        && _outputSuspendedMessageWidget->frameGeometry().contains(ev->pos())) {
        return;
    }

    auto [charLine, charColumn] = getCharacterPosition(ev->pos(), !usesMouseTracking());
    QPoint pos = QPoint(charColumn, charLine);

    processFilters();

    _filterChain->mouseMoveEvent(_display, ev, charLine, charColumn);
    auto hotSpotClick = _filterChain->hotSpotAt(charLine, charColumn);
    if (hotSpotClick && hotSpotClick->hasDragOperation() && ev->modifiers() & Qt::Modifier::ALT) {
        hotSpotClick->startDrag();
        return;
    }

    if (ev->button() == Qt::LeftButton) {
        // request the software keyboard, if any
        if (qApp->autoSipEnabled()) {
            auto behavior = QStyle::RequestSoftwareInputPanel(_display->style()->styleHint(QStyle::SH_RequestSoftwareInputPanel));
            if (viewHasFocus() || behavior == QStyle::RSIP_OnMouseClick) {
                QEvent event(QEvent::RequestSoftwareInputPanel);
                QApplication::sendEvent(_display, &event);
            }
        }

        if ((!usesMouseTracking() && !ev->modifiers()) || (usesMouseTracking() && ev->modifiers() == Qt::ShiftModifier)) {
            _lineSelectionMode = false;
            _wordSelectionMode = false;
        }

        // The user clicked inside selected text
        bool selected = _screenWindow->isSelected(pos.x(), pos.y());

        // Drag only when the Control key is held
        if ((!_ctrlRequiredForDrag || ((ev->modifiers() & Qt::ControlModifier) != 0u)) && selected) {
            _dragInfo.state = diPending;
            _dragInfo.start = ev->pos();
        } else {
            // No reason to ever start a drag event
            _dragInfo.state = diNone;

            _preserveLineBreaks = !(((ev->modifiers() & Qt::ControlModifier) != 0u) && !(ev->modifiers() & Qt::AltModifier));
            _columnSelectionMode = ((ev->modifiers() & Qt::AltModifier) != 0u) && ((ev->modifiers() & Qt::ControlModifier) != 0u);

            // There are a couple of use cases when selecting text :
            // Normal buffer or Alternate buffer when not using Mouse Tracking:
            //  select text or extendSelection or columnSelection or columnSelection + extendSelection
            //
            // Alternate buffer when using Mouse Tracking and with Shift pressed:
            //  select text or columnSelection
            if (!usesMouseTracking() && ((ev->modifiers() == Qt::ShiftModifier) || (((ev->modifiers() & Qt::ShiftModifier) != 0u) && _columnSelectionMode))) {
                extendSelection(ev->pos());
            } else if ((!usesMouseTracking() && !((ev->modifiers() & Qt::ShiftModifier)))
                || (usesMouseTracking() && ((ev->modifiers() & Qt::ShiftModifier) != 0u))) {
                clearSelection();

                pos.ry() += _scrollBar->value();
                _iPntSel = _pntSel = pos;
                _actSel = 1; // left mouse button pressed but nothing selected yet.
            } else if (usesMouseTracking() && !_readOnly) {
                sendMouseSignal(mouseButton(0, ev->modifiers()), ev->pos(), 0, true);
            }
        }
        if (_semanticInputClick && (ev->modifiers() & Qt::ControlModifier) == 0 && _screenWindow->screen()->replMode() == REPL_INPUT) {
            Q_EMIT _display->mouseSignal(mouseButton(0, ev->modifiers()), charColumn + 1, charLine + 1 + _scrollBar->value() - _scrollBar->maximum(), 3);
        }

    } else if (ev->button() == Qt::MiddleButton) {
        processMidButtonClick(ev);
    } else if (ev->button() == Qt::RightButton) {
        if (usesMouseTracking() && !_readOnly && !ev->modifiers().testFlag(Qt::ShiftModifier)) {
            sendMouseSignal(mouseButton(2, ev->modifiers()), ev->pos(), 0, true);
        }
    }
}

QSharedPointer<HotSpot> TerminalView::filterActions(const QPoint& position)
{
    auto [charLine, charColumn] = getCharacterPosition(position, false);
    return _filterChain->hotSpotAt(charLine, charColumn);
}

void TerminalView::mouseMoveEvent(QMouseEvent* ev)
{
    if (_sceneMode) {
        autoScrollMove(ev);
    } else if (QScroller::scroller(_display)->state() != QScroller::Inactive) {
        // Touchscreen is handled by scrollEvent()
        return;
    }

    if (!viewHasFocus() && KonsoleSettings::focusFollowsMouse()) {
        viewSetFocus(Qt::OtherFocusReason);
    }

    if (_possibleTripleClick && (ev->pos() - _tripleClickPos).manhattanLength() > 20) {
        _possibleTripleClick = false;
        copyToX11Selection(true);
    }
    auto [charLine, charColumn] = getCharacterPosition(ev->pos(), !usesMouseTracking());

    processFilters();

    _filterChain->mouseMoveEvent(_display, ev, charLine, charColumn);

    // if the program running in the terminal is interested in Mouse Tracking
    // events then emit a mouse movement signal, unless the shift key is
    // being held down, which overrides this.
    if (usesMouseTracking() && !(ev->modifiers() & Qt::ShiftModifier)) {
        // Ignore mouse movements that don't change the character position.
        bool sameChar = charLine == _prevCharacterLine && charColumn == _prevCharacterColumn;

        _prevCharacterLine = charLine;
        _prevCharacterColumn = charColumn;

        if (!_readOnly) {
            int button = 3;
            if ((ev->buttons() & Qt::LeftButton) != 0u) {
                button = 0;
            }
            if ((ev->buttons() & Qt::MiddleButton) != 0u) {
                button = 1;
            }
            if ((ev->buttons() & Qt::RightButton) != 0u) {
                button = 2;
            }

            sendMouseSignal(mouseButton(button, ev->modifiers()), ev->pos(), 1, !sameChar);
        }

        return;
    }

    // for auto-hiding the cursor, we need mouseTracking
    if (ev->buttons() == Qt::NoButton) {
        return;
    }

    if (_dragInfo.state == diPending) {
        // we had a mouse down, but haven't confirmed a drag yet
        // if the mouse has moved sufficiently, we will confirm

        const int distance = QApplication::startDragDistance();
        if (ev->position().x() > _dragInfo.start.x() + distance || ev->position().x() < _dragInfo.start.x() - distance
            || ev->position().y() > _dragInfo.start.y() + distance || ev->position().y() < _dragInfo.start.y() - distance) {
            // we've left the drag square, we can start a real drag operation now

            clearSelection();
            doDrag();
        }
        return;
    } else if (_dragInfo.state == diDragging) {
        // this isn't technically needed because mouseMoveEvent is suppressed during
        // Qt drag operations, replaced by dragMoveEvent
        return;
    }

    if (_actSel == 0) {
        return;
    }

    // don't extend selection while pasting
    if ((ev->buttons() & Qt::MiddleButton) != 0u) {
        return;
    }

    extendSelection(ev->pos());
}

void TerminalView::sendMouseSignal(int button, QPoint pos, int eventType, bool sendInexact)
{
    if (_readOnly)
        return;

    if (sendInexact) {
        auto [charLine, charColumn] = getCharacterPosition(pos, !usesMouseTracking());
        Q_EMIT _display->mouseSignal(button, charColumn + 1, charLine + 1 + _scrollBar->value() - _scrollBar->maximum(), eventType);
    }

    Q_EMIT _display->exactMouseSignal(button, pos.x(), pos.y(), eventType);
}

void TerminalView::leave(QEvent* ev)
{
    // remove underline from an active link when cursor leaves the widget area,
    // also restore regular mouse cursor shape
    _filterChain->leaveEvent(_display, ev);
}

void TerminalView::extendSelection(const QPoint& position)
{
    if (_screenWindow.isNull()) {
        return;
    }

    if (_iPntSel.x() < 0 || _iPntSel.y() < 0 || _pntSel.x() < 0 || _pntSel.y() < 0) {
        _iPntSel = _pntSel = _screenWindow->cursorPosition();
        _iPntSel.ry() += _scrollBar->value();
        _pntSel.ry() += _scrollBar->value();
    }

    const QPoint tL = _display->contentsRect().topLeft();
    const int tLx = tL.x();
    const int tLy = tL.y();
    const int scroll = _scrollBar->value();

    // we're in the process of moving the mouse with the left button pressed
    // the mouse cursor will kept caught within the bounds of the text in
    // this widget.

    int linesBeyondWidget = 0;

    QRect textBounds(tLx + _contentRect.left(),
        tLy + _contentRect.top(),
        _usedColumns * _terminalFont->fontWidth() - 1,
        _usedLines * _terminalFont->fontHeight() - 1);

    QPoint pos = position;

    // Adjust position within text area bounds.
    const QPoint oldpos = pos;

    pos.setX(qBound(textBounds.left(), pos.x(), textBounds.right()));
    pos.setY(qBound(textBounds.top(), pos.y(), textBounds.bottom()));

    if (oldpos.y() > textBounds.bottom()) {
        linesBeyondWidget = (oldpos.y() - textBounds.bottom()) / _terminalFont->fontHeight();
        _scrollBar->setValue(_scrollBar->value() + linesBeyondWidget + 1); // scrollforward
    }
    if (oldpos.y() < textBounds.top()) {
        linesBeyondWidget = (textBounds.top() - oldpos.y()) / _terminalFont->fontHeight();
        _scrollBar->setValue(_scrollBar->value() - linesBeyondWidget - 1); // history
    }

    auto [charLine, charColumn] = getCharacterPosition(pos, true);

    QPoint here = QPoint(charColumn, charLine);
    QPoint ohere;
    QPoint iPntSelCorr = _iPntSel;
    iPntSelCorr.ry() -= _scrollBar->value();
    QPoint pntSelCorr = _pntSel;
    pntSelCorr.ry() -= _scrollBar->value();
    bool swapping = false;

    if (_wordSelectionMode) {
        // Extend to word boundaries
        const bool left_not_right = (here.y() < iPntSelCorr.y() || (here.y() == iPntSelCorr.y() && here.x() < iPntSelCorr.x()));
        const bool old_left_not_right = (pntSelCorr.y() < iPntSelCorr.y() || (pntSelCorr.y() == iPntSelCorr.y() && pntSelCorr.x() < iPntSelCorr.x()));
        swapping = left_not_right != old_left_not_right;

        // Find left (left_not_right ? from here : from start of word)
        QPoint left = left_not_right ? here : iPntSelCorr;
        // Find left (left_not_right ? from end of word : from here)
        QPoint right = left_not_right ? iPntSelCorr : here;

        if (left.y() < 0 || left.y() >= _lines || left.x() < 0 || left.x() >= _columns) {
            left = pntSelCorr;
        } else {
            left = findWordStart(left);
        }
        if (right.y() < 0 || right.y() >= _lines || right.x() < 0 || right.x() >= _columns) {
            right = pntSelCorr;
        } else {
            right = findWordEnd(right);
        }

        // Pick which is start (ohere) and which is extension (here)
        if (left_not_right) {
            here = left;
            ohere = right;
        } else {
            here = right;
            ohere = left;
        }
        ohere.rx()++;
    }

    if (_lineSelectionMode) {
        // Extend to complete line
        const bool above_not_below = (here.y() < iPntSelCorr.y());
        if (above_not_below) {
            ohere = findLineEnd(iPntSelCorr);
            here = findLineStart(here);
        } else {
            ohere = findLineStart(iPntSelCorr);
            here = findLineEnd(here);
        }

        swapping = !(_tripleSelBegin == ohere);
        _tripleSelBegin = ohere;

        ohere.rx()++;
    }

    int offset = 0;
    if (!_wordSelectionMode && !_lineSelectionMode) {
        const bool left_not_right = (here.y() < iPntSelCorr.y() || (here.y() == iPntSelCorr.y() && here.x() < iPntSelCorr.x()));
        const bool old_left_not_right = (pntSelCorr.y() < iPntSelCorr.y() || (pntSelCorr.y() == iPntSelCorr.y() && pntSelCorr.x() < iPntSelCorr.x()));
        swapping = left_not_right != old_left_not_right;

        // Find left (left_not_right ? from here : from start)
        const QPoint left = left_not_right ? here : iPntSelCorr;

        // Find right (left_not_right ? from start : from here)
        QPoint right = left_not_right ? iPntSelCorr : here;

        // Pick which is start (ohere) and which is extension (here)
        if (left_not_right) {
            here = left;
            ohere = right;
            offset = 0;
        } else {
            here = right;
            ohere = left;
            offset = -1;
        }
    }

    if ((here == pntSelCorr) && (scroll == _scrollBar->value())) {
        return; // not moved
    }

    if (here == ohere) {
        return; // It's not left, it's not right.
    }

    if (_actSel < 2 || swapping) {
        if (_columnSelectionMode && !_lineSelectionMode && !_wordSelectionMode) {
            _screenWindow->setSelectionStart(ohere.x(), ohere.y(), true);
        } else {
            _screenWindow->setSelectionStart(ohere.x() - 1 - offset, ohere.y(), false);
        }
    }

    _actSel = 2; // within selection
    _pntSel = here;
    _pntSel.ry() += _scrollBar->value();

    if (_columnSelectionMode && !_lineSelectionMode && !_wordSelectionMode) {
        _screenWindow->setSelectionEnd(here.x(), here.y(), _trimTrailingSpaces);
    } else {
        _screenWindow->setSelectionEnd(here.x() + offset, here.y(), _trimTrailingSpaces);
    }
}

void TerminalView::mouseReleaseEvent(QMouseEvent* ev)
{
    // AutoScrollHandler stopped only when another button was still held.
    if (_sceneMode && _autoScrollTimer->isActive() && (ev->buttons() & ~Qt::LeftButton) != 0U) {
        _autoScrollTimer->stop();
    }
    if (_screenWindow.isNull()) {
        return;
    }

    auto [charLine, charColumn] = getCharacterPosition(ev->pos(), !usesMouseTracking());

    if (ev->button() == Qt::LeftButton) {
        if (_dragInfo.state == diPending) {
            // We had a drag event pending but never confirmed.  Kill selection
            clearSelection();
        } else {
            if (_actSel > 1) {
                copyToX11Selection();
                if (_possibleTripleClick) {
                    const QString text = _screenWindow->selectedText(currentDecodingOptions());
                    if (!text.isEmpty()) {
                        _doubleClickSelectedText = text;
                        if (_copyTextAsHTML) {
                            _doubleClickSelectedHtml = _screenWindow->selectedText(currentDecodingOptions() | Screen::ConvertToHtml);
                        }
                    }
                }
            }

            _actSel = 0;

            // FIXME: emits a release event even if the mouse is
            //       outside the range. The procedure used in `mouseMoveEvent'
            //       applies here, too.

            if (usesMouseTracking() && !(ev->modifiers() & Qt::ShiftModifier) && !_readOnly) {
                sendMouseSignal(mouseButton(0, ev->modifiers()), ev->pos(), 2, true);
            }
        }
        _dragInfo.state = diNone;
    }

    if (usesMouseTracking() && !_readOnly && (ev->button() == Qt::RightButton || ev->button() == Qt::MiddleButton) && !(ev->modifiers() & Qt::ShiftModifier)) {
        sendMouseSignal(mouseButton((ev->button() == Qt::MiddleButton ? 1 : 2), ev->modifiers()), ev->pos(), 2, true);
    }

    if (!_screenWindow->screen()->hasSelection()) {
        _filterChain->mouseReleaseEvent(_display, ev, charLine, charColumn);
    }
}

QPair<int, int> TerminalView::getCharacterPosition(const QPoint& widgetPoint, bool edge) const
{
    // the column value returned can be equal to _usedColumns (when edge == true),
    // which is the position just after the last character displayed in a line.
    //
    // this is required so that the user can select characters in the right-most
    // column (or left-most for right-to-left input)
    const QRect contents = _display->contentsRect();
    const int columnMax = edge ? _usedColumns : _usedColumns - 1;
    const int xOffset = edge ? _terminalFont->fontWidth() / 2 : 0;
    int line = qBound(0, (widgetPoint.y() - contents.top() - _contentRect.top()) / _terminalFont->fontHeight(), _usedLines - 1);
    bool doubleWidth = line < _lineProperties.count() && _lineProperties[line].flags.f.doublewidth;
    bool shaped;
    int column = qBound(0, (widgetPoint.x() + xOffset - contents.left() - _contentRect.left()) / _terminalFont->fontWidth() / (doubleWidth ? 2 : 1), columnMax);

    // Visual column to logical
    if (_bidiEnabled && column < _usedColumns) {
        int log2line[MAX_LINE_WIDTH];
        int line2log[MAX_LINE_WIDTH];
        uint16_t shapemap[MAX_LINE_WIDTH];
        int32_t vis2line[MAX_LINE_WIDTH];
        const int pos = loc(0, line);
        QString line;
        bidiMap(_image + pos, line, log2line, line2log, shapemap, vis2line, shaped, false);
        column = line2log[vis2line[column]];
    }

    return qMakePair(line, column);
}

void TerminalView::setExpandedMode(bool expand)
{
    _headerBar->setExpandedMode(expand);
}

void TerminalView::processMidButtonClick(QMouseEvent* ev)
{
    if (!usesMouseTracking() || ((ev->modifiers() & Qt::ShiftModifier) != 0u)) {
        const bool appendEnter = (ev->modifiers() & Qt::ControlModifier) != 0u;

        // If currently waiting for a triple click, a middle click cancels that - copy now
        copyToX11Selection(true);

        if (_middleClickPasteMode == Enum::PasteFromX11Selection) {
            pasteFromX11Selection(appendEnter);
        } else if (_middleClickPasteMode == Enum::PasteFromClipboard) {
            pasteFromClipboard(appendEnter);
        } else {
            Q_ASSERT(false);
        }
    } else {
        if (!_readOnly) {
            sendMouseSignal(mouseButton(1, ev->modifiers()), ev->pos(), 0, true);
        }
    }
}

void TerminalView::mouseDoubleClickEvent(QMouseEvent* ev)
{
    // Yes, successive middle click can trigger this event
    if (ev->button() == Qt::MiddleButton) {
        processMidButtonClick(ev);
        return;
    }

    if (_screenWindow.isNull()) {
        return;
    }

    auto [charLine, charColumn] = getCharacterPosition(ev->pos(), !usesMouseTracking());

    QPoint pos(qMin(charColumn, _columns - 1), qMin(charLine, _lines - 1));

    // pass on double click as two clicks.
    if (usesMouseTracking() && !(ev->modifiers() & Qt::ShiftModifier)) {
        if (!_readOnly) {
            // Send just _ONE_ click event, since the first click of the double click
            // was already sent by the click handler
            Q_EMIT _display->mouseSignal(mouseButton((ev->button() == Qt::LeftButton ? 0 : 2), ev->modifiers()),
                charColumn + 1,
                charLine + 1 + _scrollBar->value() - _scrollBar->maximum(),
                0);
        }
        return;
    }

    if (ev->button() != Qt::LeftButton) {
        return;
    }

    clearSelection();
    _iPntSel = pos;
    _iPntSel.ry() += _scrollBar->value();

    _wordSelectionMode = true;
    _actSel = 2; // within selection

    // find word boundaries...
    {
        // find the start of the word
        const QPoint bgnSel = findWordStart(pos);
        const QPoint endSel = findWordEnd(pos);

        _actSel = 2; // within selection

        _screenWindow->setSelectionStart(bgnSel.x(), bgnSel.y(), false);
        _screenWindow->setSelectionEnd(endSel.x(), endSel.y(), _trimTrailingSpaces);
    }

    _possibleTripleClick = true;
    _tripleClickPos = ev->pos();

    QTimer::singleShot(QApplication::doubleClickInterval(), this, [this]() {
        _possibleTripleClick = false;
        copyToX11Selection(true); // this will do nothing if another copy happened in the meantime
    });
}

void TerminalView::wheelEvent(QWheelEvent* ev)
{
    static QElapsedTimer enable_zoom_timer;
    static bool enable_zoom = true;
    // Only vertical scrolling is supported
    if (qAbs(ev->angleDelta().y()) < qAbs(ev->angleDelta().x())) {
        return;
    }

    if (enable_zoom_timer.isValid() && enable_zoom_timer.elapsed() > 1000) {
        enable_zoom = true;
    }

    const int modifiers = ev->modifiers();

    // ctrl+<wheel> for zooming, like in konqueror and firefox
    if (((modifiers & Qt::ControlModifier) != 0u) && _mouseWheelZoom && enable_zoom) {
        _scrollWheelState.addWheelEvent(ev);

        int steps = _scrollWheelState.consumeLegacySteps(ScrollState::DEFAULT_ANGLE_SCROLL_LINE);
        for (; steps > 0; --steps) {
            // wheel-up for increasing font size
            _terminalFont->increaseFontSize();
        }
        for (; steps < 0; ++steps) {
            // wheel-down for decreasing font size
            _terminalFont->decreaseFontSize();
        }
        return;
    } else if (!usesMouseTracking() && (_scrollBar->maximum() > 0)) {
        // If the program running in the terminal is not interested in Mouse
        // Tracking events, send the event to the scrollbar if the slider
        // has room to move

        _scrollWheelState.addWheelEvent(ev);

        _scrollBar->event(ev);

        // Reapply scrollbar position since the scrollbar event handler
        // sometimes makes the scrollbar visible when set to hidden.
        // Don't call propagateSize and update, since nothing changed.
        _scrollBar->applyScrollBarPosition(false);

        Q_ASSERT(_sessionController != nullptr);

        _sessionController->setSearchStartToWindowCurrentLine();
        _scrollWheelState.clearAll();
    } else if (!_readOnly) {
        _scrollWheelState.addWheelEvent(ev);

        Q_ASSERT(!_sessionController->session().isNull());

        if (!usesMouseTracking() && !_sessionController->session()->isPrimaryScreen() && _scrollBar->alternateScrolling()) {
            // Send simulated up / down key presses to the terminal program
            // for the benefit of programs such as 'less' (which use the alternate screen)

            // assume that each Up / Down key event will cause the terminal application
            // to scroll by one line.
            //
            // to get a reasonable scrolling speed, scroll by one line for every 5 degrees
            // of mouse wheel rotation.  Mouse wheels typically move in steps of 15 degrees,
            // giving a scroll of 3 lines

            const int lines = _scrollWheelState.consumeSteps(static_cast<int>(_terminalFont->fontHeight() * qApp->devicePixelRatio()), ScrollState::degreesToAngle(5));
            const int keyCode = lines > 0 ? Qt::Key_Up : Qt::Key_Down;
            QKeyEvent keyEvent(QEvent::KeyPress, keyCode, Qt::NoModifier);

            for (int i = 0; i < abs(lines); i++) {
                Q_EMIT _display->keyPressedSignal(&keyEvent);
            }
        } else if (usesMouseTracking()) {
            // terminal program wants notification of mouse activity

            const int steps = _scrollWheelState.consumeLegacySteps(ScrollState::DEFAULT_ANGLE_SCROLL_LINE);
            const int button = (steps > 0) ? 64 : 65;
            for (int i = 0; i < abs(steps); ++i) {
                // Alt+wheel unsupported, Qt transforms it into horizontal wheel, see QTBUG-30948
                sendMouseSignal(mouseButton(button, ev->modifiers()), ev->position().toPoint(), 0, true);
            }
        }
    }
    enable_zoom_timer.start();
    enable_zoom = false;
}

void TerminalView::viewScrolledByUser()
{
    Q_ASSERT(_sessionController != nullptr);
    _sessionController->setSearchStartToWindowCurrentLine();
}

/* Moving left/up from the line containing pnt, return the starting
   offset point which the given line is continuously wrapped
   (top left corner = 0,0; previous line not visible = 0,-1).
*/
QPoint TerminalView::findLineStart(const QPoint& pnt)
{
    const int visibleScreenLines = _lineProperties.size();
    const int topVisibleLine = _screenWindow->currentLine();
    Screen* screen = _screenWindow->screen();
    int line = pnt.y();
    int lineInHistory = line + topVisibleLine;

    QVector<LineProperty> lineProperties = _lineProperties;

    while (lineInHistory > 0) {
        for (; line > 0; line--, lineInHistory--) {
            // Does previous line wrap around?
            if ((lineProperties[line - 1].flags.f.wrapped) == 0) {
                return {0, lineInHistory - topVisibleLine};
            }
        }

        if (lineInHistory < 1) {
            break;
        }

        // _lineProperties is only for the visible screen, so grab new data
        int newRegionStart = qMax(0, lineInHistory - visibleScreenLines);
        lineProperties = screen->getLineProperties(newRegionStart, lineInHistory - 1);
        line = lineInHistory - newRegionStart;
    }
    return {0, lineInHistory - topVisibleLine};
}

/* Moving right/down from the line containing pnt, return the ending
   offset point which the given line is continuously wrapped.
*/
QPoint TerminalView::findLineEnd(const QPoint& pnt)
{
    const int visibleScreenLines = _lineProperties.size();
    const int topVisibleLine = _screenWindow->currentLine();
    const int maxY = _screenWindow->lineCount() - 1;
    Screen* screen = _screenWindow->screen();
    int line = pnt.y();
    int lineInHistory = line + topVisibleLine;

    QVector<LineProperty> lineProperties = _lineProperties;

    while (lineInHistory < maxY) {
        for (; line < lineProperties.count() && lineInHistory < maxY; line++, lineInHistory++) {
            // Does current line wrap around?
            if ((lineProperties[line].flags.f.wrapped) == 0) {
                return {_columns - 1, lineInHistory - topVisibleLine};
            }
        }

        line = 0;
        lineProperties = screen->getLineProperties(lineInHistory, qMin(lineInHistory + visibleScreenLines, maxY));
    }
    return {_columns - 1, lineInHistory - topVisibleLine};
}

QPoint TerminalView::findWordStart(const QPoint& pnt)
{
    // Don't ask me why x and y are switched ¯\_(ツ)_/¯
    QSharedPointer<HotSpot> hotspot = _filterChain->hotSpotAt(pnt.y(), pnt.x());
    if (hotspot) {
        return QPoint(hotspot->startColumn(), hotspot->startLine());
    }

    const int regSize = qMax(_screenWindow->windowLines(), 10);
    const int firstVisibleLine = _screenWindow->currentLine();

    Screen* screen = _screenWindow->screen();
    Character* image = _image;
    Character* tmp_image = nullptr;

    int imgLine = pnt.y();
    int x = pnt.x();
    int y = imgLine + firstVisibleLine;
    int imgLoc = loc(x, imgLine);
    QVector<LineProperty> lineProperties = _lineProperties;
    const uint selClass = charClass(image[imgLoc]);
    const int imageSize = regSize * _columns;

    while (true) {
        for (;; imgLoc--, x--) {
            if (imgLoc < 1) {
                // no more chars in this region
                break;
            }
            if (x > 0) {
                // has previous char on this line
                if (charClass(image[imgLoc - 1]) == selClass) {
                    continue;
                }
                goto out;
            } else if (imgLine > 0) {
                // not the first line in the session
                if ((lineProperties[imgLine - 1].flags.f.wrapped) != 0) {
                    // have continuation on prev line
                    if (charClass(image[imgLoc - 1]) == selClass) {
                        x = _columns;
                        imgLine--;
                        y--;
                        continue;
                    }
                }
                goto out;
            } else if (y > 0) {
                // want more data, but need to fetch new region
                break;
            } else {
                goto out;
            }
        }
        if (y <= 0) {
            // No more data
            goto out;
        }
        int newRegStart = qMax(0, y - regSize + 1);
        lineProperties = screen->getLineProperties(newRegStart, y - 1);
        imgLine = y - newRegStart;

        delete[] tmp_image;
        tmp_image = new Character[imageSize];
        image = tmp_image;

        screen->getImage(tmp_image, imageSize, newRegStart, y - 1);
        imgLoc = loc(x, imgLine);
        if (imgLoc < 1) {
            // Reached the start of the session
            break;
        }
    }
out:
    delete[] tmp_image;
    return {x, y - firstVisibleLine};
}

QPoint TerminalView::findWordEnd(const QPoint& pnt)
{
    const int maxY = _screenWindow->lineCount() - 1;
    const int maxX = _columns - 1;

    QSharedPointer<HotSpot> hotspot = _filterChain->hotSpotAt(pnt.y(), pnt.x());
    if (hotspot) {
        int line = hotspot->endLine();
        int col = hotspot->endColumn();

        // Because of how filters work with end of line, we need this hack.
        // It really should be fixed in filters, but this is the best we have until then
        if (col > 0) {
            col--;
        } else {
            col = maxX;
            line--;
        }
        return {qBound(0, col, maxX), qBound(0, line, maxY)};
    }

    const int regSize = qMax(_screenWindow->windowLines(), 10);
    const int curLine = _screenWindow->currentLine();
    int i = pnt.y();
    int x = pnt.x();
    int y = i + curLine;
    int j = loc(x, i);
    QVector<LineProperty> lineProperties = _lineProperties;
    Screen* screen = _screenWindow->screen();
    Character* image = _image;
    Character* tmp_image = nullptr;
    const uint selClass = charClass(image[j]);
    const int imageSize = regSize * _columns;

    while (true) {
        const int lineCount = lineProperties.count();
        for (;; j++, x++) {
            if (x < maxX) {
                if (charClass(image[j + 1]) == selClass &&
                    // A colon right before whitespace is never part of a word
                    !(image[j + 1].character == ':' && charClass(image[j + 2]) == QLatin1Char(' '))) {
                    continue;
                }
                goto out;
            } else if (i < lineCount - 1) {
                if (((lineProperties[i].flags.f.wrapped) != 0) && charClass(image[j + 1]) == selClass &&
                    // A colon right before whitespace is never part of a word
                    !(image[j + 1].character == ':' && charClass(image[j + 2]) == QLatin1Char(' '))) {
                    x = -1;
                    i++;
                    y++;
                    continue;
                }
                goto out;
            } else if (y < maxY) {
                if (i < lineCount && ((lineProperties[i].flags.f.wrapped) == 0)) {
                    goto out;
                }
                break;
            } else {
                goto out;
            }
        }
        int newRegEnd = qMin(y + regSize - 1, maxY);
        lineProperties = screen->getLineProperties(y, newRegEnd);
        i = 0;
        if (tmp_image == nullptr) {
            tmp_image = new Character[imageSize];
            image = tmp_image;
        }
        screen->getImage(tmp_image, imageSize, y, newRegEnd);
        x--;
        j = loc(x, i);
    }
out:
    y -= curLine;
    // In word selection mode don't select @ (64) if at end of word.
    if ((image[j].rendition.f.extended == 0) && (image[j].character == '@') && (y > pnt.y() || x > pnt.x())) {
        if (x > 0) {
            x--;
        } else {
            y--;
        }
    }
    delete[] tmp_image;

    return {x, y};
}

bool TerminalView::isInTerminalRegion(const QPoint& point) const
{
    // clang-format off
    const bool inMessageSuspendedWidget = _outputSuspendedMessageWidget &&
                                          _outputSuspendedMessageWidget->isVisible() &&
                                          _outputSuspendedMessageWidget->frameGeometry().contains(point);
    // clang-format on
    return !(!_display->visibleRegion().contains(point) || _scrollBar->frameGeometry().contains(point) || inMessageSuspendedWidget);
}

Screen::DecodingOptions TerminalView::currentDecodingOptions()
{
    Screen::DecodingOptions decodingOptions;
    if (_preserveLineBreaks) {
        decodingOptions |= Screen::PreserveLineBreaks;
    }
    if (_trimLeadingSpaces) {
        decodingOptions |= Screen::TrimLeadingWhitespace;
    }
    if (_trimTrailingSpaces) {
        decodingOptions |= Screen::TrimTrailingWhitespace;
    }

    return decodingOptions;
}

void TerminalView::notificationClicked(const QString& xdgActivationToken)
{
    Q_EMIT _display->activationRequest(xdgActivationToken);
}

void TerminalView::mouseTripleClickEvent(QMouseEvent* ev)
{
    if (_screenWindow.isNull()) {
        return;
    }

    auto [charLine, charColumn] = getCharacterPosition(ev->pos(), true);
    if (_screenWindow->screen()->hasRepl() && ev->modifiers() & Qt::ControlModifier) {
        _screenWindow->screen()->selectReplContigious(charColumn, charLine + _screenWindow->currentLine());
        copyToX11Selection();
    } else {
        selectLine(QPoint(charColumn, charLine), _tripleClickMode == Enum::SelectWholeLine, true);
    }
}

void TerminalView::removeLines(int lines)
{
    _iPntSel.ry() -= lines;
    _pntSel.ry() -= lines;
    _tripleSelBegin.ry() -= lines;
}

void TerminalView::selectLine(QPoint pos, bool entireLine, bool fromTripleClick)
{
    _iPntSel = pos;

    clearSelection();

    _lineSelectionMode = true;
    _wordSelectionMode = false;

    _actSel = 2; // within selection

    if (!entireLine) { // Select from cursor to end of line
        _tripleSelBegin = findWordStart(_iPntSel);
        _screenWindow->setSelectionStart(_tripleSelBegin.x(), _tripleSelBegin.y(), false);
    } else {
        _tripleSelBegin = findLineStart(_iPntSel);
        _screenWindow->setSelectionStart(0, _tripleSelBegin.y(), false);
    }

    _iPntSel = findLineEnd(_iPntSel);
    _screenWindow->setSelectionEnd(_iPntSel.x(), _iPntSel.y(), _trimTrailingSpaces);

    if (!fromTripleClick) {
        copyToX11Selection();
    }

    _iPntSel.ry() += _scrollBar->value();
}

void TerminalView::selectCurrentLine()
{
    if (_screenWindow.isNull()) {
        return;
    }

    selectLine(cursorPosition(), true);
}

void TerminalView::selectAll()
{
    if (_screenWindow.isNull()) {
        return;
    }

    _preserveLineBreaks = true;
    _screenWindow->setSelectionByLineRange(0, _screenWindow->lineCount());
    copyToX11Selection();
}

uint TerminalView::charClass(const Character& ch) const
{
    if (ch.rendition.f.extended != 0) {
        ushort extendedCharLength = 0;
        const char32_t* chars = ExtendedCharTable::instance.lookupExtendedChar(ch.character, extendedCharLength);
        if ((chars != nullptr) && extendedCharLength > 0) {
            const QString s = QString::fromUcs4(chars, extendedCharLength);
            if (_wordCharacters.contains(s, Qt::CaseInsensitive)) {
                return 'a';
            }
            bool letterOrNumber = false;
            for (int i = 0; !letterOrNumber && i < s.size(); ++i) {
                letterOrNumber = s.at(i).isLetterOrNumber();
            }
            return letterOrNumber ? 'a' : chars[0];
        }
        return 0;
    } else {
        if (QChar::isSpace(ch.character)) {
            return ' ';
        }

        if (QChar::isLetterOrNumber(ch.character) || _wordCharacters.contains(QString::fromUcs4(&ch.character, 1), Qt::CaseInsensitive)) {
            return 'a';
        }

        return ch.character;
    }
}

void TerminalView::setWordCharacters(const QString& wc)
{
    _wordCharacters = wc;
}

void TerminalView::setUsesMouseTracking(bool on)
{
    _usesMouseTracking = on;
    resetCursor();
}

void TerminalView::setAllowMouseTracking(bool allow)
{
    _allowMouseTracking = allow;
    resetCursor();
}

bool TerminalView::allowsMouseTracking() const
{
    return _allowMouseTracking;
}

// The pointer shape stays on the facade; the host widget inherits it.
void TerminalView::resetCursor()
{
    setViewCursor(usesMouseTracking() ? Qt::ArrowCursor : Qt::IBeamCursor);
}

void TerminalView::setPointerShape(Qt::CursorShape shape)
{
    setViewCursor(shape);
}

bool TerminalView::usesMouseTracking() const
{
    return _usesMouseTracking && _allowMouseTracking;
}

void TerminalView::setBracketedPasteMode(bool on)
{
    _bracketedPasteMode = on;
}

bool TerminalView::bracketedPasteMode() const
{
    return _bracketedPasteMode;
}

/* ------------------------------------------------------------------------- */
/*                                                                           */
/*                               Touch & Scroll                              */
/*                                                                           */
/* ------------------------------------------------------------------------- */

void TerminalView::scrollPrepareEvent(QScrollPrepareEvent* event)
{
    // Ignore scroller events that were triggered in regions that we
    // expect to handle the input different (e.g. the find dialog)
    if (!isInTerminalRegion(event->startPos().toPoint())) {
        return;
    }

    const int lineHeight = _terminalFont->fontHeight() + _terminalFont->lineSpacing();
    // clang-format off
    const QRect scrollableRegion = imageToWidget(QRect(
        0, 0,
        0, _screenWindow->screen()->getHistLines()));
    // clang-format on

    // Give Qt the viewport and content window size
    event->setViewportSize(_display->contentsRect().size());
    event->setContentPosRange(scrollableRegion);
    event->setContentPos(QPointF(0.0, _screenWindow->currentLine() * lineHeight));

    event->accept();

    // Abandon the scroller if it's still pressed and not being dragged after 500ms
    QTimer::singleShot(500, this, [this]() {
        if (QScroller::scroller(scrollerTarget())->state() == QScroller::Pressed) {
            QScroller::scroller(scrollerTarget())->stop();
        }
    });
}

void TerminalView::touchEvent(QTouchEvent* event)
{
    // What QScroller::grabGesture(TouchGesture) did for the facade: one point on a touch
    // screen drives the scroller; a tap that never dragged is a click, as Qt's touch-to-mouse
    // synthesis gave the widget.
    if (!_sceneMode || event->device()->type() != QInputDevice::DeviceType::TouchScreen || event->pointCount() != 1) {
        QQuickPaintedItem::touchEvent(event);
        return;
    }
    QScroller* scroller = QScroller::scroller(this);
    const QEventPoint& point = event->point(0);
    switch (event->type()) {
    case QEvent::TouchBegin:
        _touchDragged = false;
        _touchPressPosition = point.position();
        scroller->handleInput(QScroller::InputPress, point.position(), event->timestamp());
        break;
    case QEvent::TouchUpdate:
        scroller->handleInput(QScroller::InputMove, point.position(), event->timestamp());
        _touchDragged = _touchDragged || scroller->state() == QScroller::Dragging || scroller->state() == QScroller::Scrolling;
        break;
    case QEvent::TouchEnd: {
        scroller->handleInput(QScroller::InputRelease, point.position(), event->timestamp());
        if (!_touchDragged) {
            const QPointF scene = mapToScene(_touchPressPosition);
            const QPointF global = mapToGlobal(_touchPressPosition);
            QMouseEvent press(QEvent::MouseButtonPress, _touchPressPosition, scene, global, Qt::LeftButton, Qt::LeftButton, event->modifiers(), event->pointingDevice());
            mousePressEvent(&press);
            QMouseEvent release(QEvent::MouseButtonRelease, _touchPressPosition, scene, global, Qt::LeftButton, Qt::NoButton, event->modifiers(), event->pointingDevice());
            mouseReleaseEvent(&release);
        }
        break;
    }
    case QEvent::TouchCancel:
        scroller->stop();
        break;
    default:
        break;
    }
    event->accept();
}

void TerminalView::scrollEvent(QScrollEvent* event)
{
    const int lineHeight = _terminalFont->fontHeight() + _terminalFont->lineSpacing();
    const int targetLine = int(event->contentPos().y() / lineHeight);
    const int linesScrolled = targetLine - _screenWindow->currentLine();

    if (linesScrolled != 0) {
        scrollScreenWindow(ScreenWindow::RelativeScrollMode::ScrollLines, linesScrolled);
    }

    event->accept();
}

/* ------------------------------------------------------------------------- */
/*                                                                           */
/*                               Clipboard                                   */
/*                                                                           */
/* ------------------------------------------------------------------------- */

void TerminalView::doPaste(QString text, bool appendReturn)
{
    if (_screenWindow.isNull()) {
        return;
    }

    if (_readOnly) {
        return;
    }

    if (appendReturn) {
        text.append(QLatin1String("\r"));
    }

    if (text.length() > 8000) {
        FrameworkDialogScope scope(QStringLiteral("confirm large paste"));
        if (KMessageBox::warningContinueCancel(
                _display->window(),
                i18np("Are you sure you want to paste %1 character?", "Are you sure you want to paste %1 characters?", text.length()),
                i18n("Confirm Paste"),
                KStandardGuiItem::cont(),
                KStandardGuiItem::cancel(),
                QStringLiteral("ShowPasteHugeTextWarning"))
            == KMessageBox::Cancel) {
            return;
        }
    }

    // Most code in Konsole uses UTF-32. We're filtering
    // UTF-16 here, as all control characters can be represented
    // in this encoding as single code unit. If you ever need to
    // filter anything above 0xFFFF (specific code points or
    // categories which contain such code points), convert text to
    // UTF-32 using QString::toUcs4() and use QChar static
    // methods which take "uint ucs4".
    static const QVector<ushort> whitelist = {u'\t', u'\r', u'\n'};
    static const auto isUnsafe = [](const QChar& c) {
        return (c.category() == QChar::Category::Other_Control && !whitelist.contains(c.unicode()));
    };
    // Returns control sequence string (e.g. "^C") for control character c
    static const auto charToSequence = [](const QChar& c) {
        if (c.unicode() <= 0x1F) {
            return QStringLiteral("^%1").arg(QChar(u'@' + c.unicode()));
        } else if (c.unicode() == 0x7F) {
            return QStringLiteral("^?");
        } else if (c.unicode() >= 0x80 && c.unicode() <= 0x9F) {
            return QStringLiteral("^[%1").arg(QChar(u'@' + c.unicode() - 0x80));
        }
        return QString();
    };

    const QMap<ushort, QString> characterDescriptions = {
        {0x0003, i18n("End Of Text/Interrupt: may exit the current process")},
        {0x0004, i18n("End Of Transmission: may exit the current process")},
        {0x0007, i18n("Bell: will try to emit an audible warning")},
        {0x0008, i18n("Backspace")},
        {0x0013, i18n("Device Control Three/XOFF: suspends output")},
        {0x001a, i18n("Substitute/Suspend: may suspend current process")},
        {0x001b, i18n("Escape: used for manipulating terminal state")},
        {0x001c, i18n("File Separator/Quit: may abort the current process")},
    };

    QStringList unsafeCharacters;
    for (const QChar& c : text) {
        if (isUnsafe(c)) {
            const QString sequence = charToSequence(c);
            const QString description = characterDescriptions.value(c.unicode(), QString());
            QString entry = QStringLiteral("U+%1").arg(static_cast<uint>(c.unicode()), 4, 16, QLatin1Char('0'));
            if (!sequence.isEmpty()) {
                entry += QStringLiteral("\t%1").arg(sequence);
            }
            if (!description.isEmpty()) {
                entry += QStringLiteral("\t%1").arg(description);
            }
            unsafeCharacters.append(entry);
        }
    }
    unsafeCharacters.removeDuplicates();

    if (!unsafeCharacters.isEmpty()) {
        FrameworkDialogScope scope(QStringLiteral("confirm control characters"));
        int result = KMessageBox::warningTwoActionsCancelList(_display->window(),
            i18n("The text you're trying to paste contains hidden control characters, "
                 "do you want to filter them out?"),
            unsafeCharacters,
            i18nc("@title", "Confirm Paste"),
            KGuiItem(i18nc("@action:button", "Paste &without control characters"), QStringLiteral("filter-symbolic")),
            KGuiItem(i18nc("@action:button", "&Paste everything"), QStringLiteral("edit-paste")),
            KGuiItem(i18nc("@action:button", "&Cancel"), QStringLiteral("dialog-cancel")),
            QStringLiteral("ShowPasteUnprintableWarning"));
        switch (result) {
        case KMessageBox::Cancel:
            return;
        case KMessageBox::PrimaryAction: {
            QString sanitized;
            for (const QChar& c : text) {
                if (!isUnsafe(c)) {
                    sanitized.append(c);
                }
            }
            text = sanitized;
        }
        case KMessageBox::SecondaryAction:
            break;
        default:
            break;
        }
    }

    if (!text.isEmpty()) {
        // replace CRLF with CR first, fixes issues with pasting multiline
        // text from gtk apps (e.g. Firefox), bug 421480
        text.replace(QLatin1String("\r\n"), QLatin1String("\r"));

        text.replace(QLatin1Char('\n'), QLatin1Char('\r'));
        if (bracketedPasteMode()) {
            text.remove(QLatin1String("\033"));
            text.prepend(QLatin1String("\033[200~"));
            text.append(QLatin1String("\033[201~"));
        }
        // perform paste by simulating keypress events
        QKeyEvent e(QEvent::KeyPress, 0, Qt::NoModifier, text);
        Q_EMIT _display->keyPressedSignal(&e);
    }
}

void TerminalView::setAutoCopySelectedText(bool enabled)
{
    _autoCopySelectedText = enabled;
}

void TerminalView::setMiddleClickPasteMode(Enum::MiddleClickPasteModeEnum mode)
{
    _middleClickPasteMode = mode;
}

void TerminalView::setCopyTextAsHTML(bool enabled)
{
    _copyTextAsHTML = enabled;
}

void TerminalView::copyToX11Selection(bool useSavedText)
{
    if (_screenWindow.isNull()) {
        return;
    }

    QString text;
    QString html;
    if (useSavedText) {
        text = _doubleClickSelectedText;
        html = _doubleClickSelectedHtml;
    } else {
        text = _screenWindow->selectedText(currentDecodingOptions());
        if (!text.isEmpty() && _copyTextAsHTML) {
            html = _screenWindow->selectedText(currentDecodingOptions() | Screen::ConvertToHtml);
        }
    }

    if (text.isEmpty()) {
        return;
    }

    // Copying the double-click selection *does* double click select + copy.
    // Copying another selection *cancels* double-click select + copy.
    // In both cases, no double-click copy is pending anymore.
    _doubleClickSelectedText.clear();
    _doubleClickSelectedHtml.clear();

    QMimeData* mimeData = new QMimeData;
    mimeData->setText(text);
    if (!html.isEmpty()) {
        mimeData->setHtml(html);
    }

    if (QApplication::clipboard()->supportsSelection()) {
        QApplication::clipboard()->setMimeData(mimeData, QClipboard::Selection);
    }

    if (_autoCopySelectedText) {
        QApplication::clipboard()->setMimeData(mimeData, QClipboard::Clipboard);
    }
}

void TerminalView::copyToClipboard(Screen::DecodingOptions options)
{
    if (_screenWindow.isNull()) {
        return;
    }

    const QString& text = _screenWindow->selectedText(currentDecodingOptions() | options);
    if (text.isEmpty()) {
        return;
    }

    auto mimeData = new QMimeData;
    mimeData->setText(text);

    if (_copyTextAsHTML) {
        mimeData->setHtml(_screenWindow->selectedText(currentDecodingOptions() | Screen::ConvertToHtml));
    }

    QApplication::clipboard()->setMimeData(mimeData, QClipboard::Clipboard);
}

void TerminalView::pasteFromClipboard(bool appendEnter)
{
    QString text;
    const QMimeData* mimeData = QApplication::clipboard()->mimeData(QClipboard::Clipboard);
    if (mimeData == nullptr) {
        return;
    }

    // When pasting urls of local files:
    // - remove the scheme part, "file://"
    // - paste the path(s) as a space-separated list of strings, which are quoted if needed
    if (!mimeData->hasUrls()) { // fast path if there are no urls
        text = mimeData->text();
    } else { // handle local file urls
        const QList<QUrl> list = mimeData->urls();
        for (const QUrl& url : list) {
            if (url.isLocalFile()) {
                text += KShell::quoteArg(url.toLocalFile());
                text += QLatin1Char(' ');
            } else { // can users copy urls of both local and remote files at the same time?
                text = mimeData->text();
                break;
            }
        }
    }

    doPaste(text, appendEnter);
}

void TerminalView::pasteFromX11Selection(bool appendEnter)
{
    if (QApplication::clipboard()->supportsSelection()) {
        QString text = QApplication::clipboard()->text(QClipboard::Selection);
        doPaste(text, appendEnter);
    }
}

/* ------------------------------------------------------------------------- */
/*                                                                           */
/*                                Input Method                               */
/*                                                                           */
/* ------------------------------------------------------------------------- */

void TerminalView::inputMethodEvent(QInputMethodEvent* event)
{
    if (!event->commitString().isEmpty()) {
        QKeyEvent keyEvent(QEvent::KeyPress, 0, Qt::NoModifier, event->commitString());
        Q_EMIT _display->keyPressedSignal(&keyEvent);
    }

    if (!_readOnly && isCursorOnDisplay()) {
        _inputMethodData.preeditString = event->preeditString();
        update(preeditRect() | _inputMethodData.previousPreeditRect);
    }
    event->accept();
}

QVariant TerminalView::inputMethodQuery(Qt::InputMethodQuery query) const
{
    const QPoint cursorPos = cursorPosition();
    switch (query) {
    case Qt::ImCursorRectangle:
        return imageToWidget(QRect(cursorPos.x(), cursorPos.y(), 1, 1));
    case Qt::ImFont:
        return _display->font();
    case Qt::ImHints:
        return int(_display->inputMethodHints());
    case Qt::ImEnabled:
        return true;
    default:
        break;
    }

    return QQuickPaintedItem::inputMethodQuery(query);
}

QRect TerminalView::preeditRect() const
{
    const int preeditLength = Character::stringWidth(_inputMethodData.preeditString);

    if (preeditLength == 0) {
        return {};
    }
    const QRect stringRect(_contentRect.left() + _terminalFont->fontWidth() * cursorPosition().x(),
        _contentRect.top() + _terminalFont->fontHeight() * cursorPosition().y(),
        _terminalFont->fontWidth() * preeditLength,
        _terminalFont->fontHeight());

    return stringRect.intersected(_contentRect);
}

/* ------------------------------------------------------------------------- */
/*                                                                           */
/*                                Keyboard                                   */
/*                                                                           */
/* ------------------------------------------------------------------------- */

void TerminalView::setFlowControlWarningEnabled(bool enable)
{
    _flowControlWarningEnabled = enable;

    // if the dialog is currently visible and the flow control warning has
    // been disabled then hide the dialog
    if (!enable) {
        outputSuspended(false);
    }
}

void TerminalView::outputSuspended(bool suspended)
{
    // create the label when this function is first called
    if (_outputSuspendedMessageWidget == nullptr) {
        // This label includes a link to an English language website
        // describing the 'flow control' (Xon/Xoff) feature found in almost
        // all terminal emulators.
        // If there isn't a suitable article available in the target language the link
        // can simply be removed.
        _outputSuspendedMessageWidget = createMessageWidget(i18n("<qt>Output has been "
                                                                 "<a href=\"https://en.wikipedia.org/wiki/Software_flow_control\">suspended</a>"
                                                                 " by pressing Ctrl+S."
                                                                 " Press <b>Ctrl+Q</b> to resume.</qt>"));

        connect(_outputSuspendedMessageWidget, &KMessageWidget::linkActivated, this, [](const QString& url) {
            QDesktopServices::openUrl(QUrl(url));
        });

        _outputSuspendedMessageWidget->setMessageType(KMessageWidget::Warning);
    }

    suspended ? _outputSuspendedMessageWidget->animatedShow() : _outputSuspendedMessageWidget->animatedHide();
}

KMessageWidget* TerminalView::createMessageWidget(const QString& text)
{
    auto* widget = new KMessageWidget(text, _display);
    widget->setWordWrap(true);
    widget->setFocusProxy(_display);
    widget->setCursor(Qt::ArrowCursor);

    _verticalLayout->insertWidget(1, widget);

    _searchBar->raise();

    return widget;
}

void TerminalView::setSelectMode(bool mode)
{
    Screen* screen = _screenWindow->screen();
    _selectMode = mode;
    if (mode) {
        screen->initSelCursor();
        screen->clearSelection();
        screen->setMode(MODE_SelectCursor);
        _actSel = 0;
        _selModeModifiers = 0;
        _selModeByModifiers = false;
    } else {
        screen->resetMode(MODE_SelectCursor);
    }
    _screenWindow->notifyOutputChanged();
}

void TerminalView::updateReadOnlyState(bool readonly)
{
    if (_readOnly == readonly) {
        return;
    }

    if (readonly) {
        // Lazy create the readonly messagewidget
        if (_readOnlyMessageWidget == nullptr) {
            _readOnlyMessageWidget = createMessageWidget(i18n("This terminal is read-only."));
            _readOnlyMessageWidget->setIcon(QIcon::fromTheme(QStringLiteral("object-locked")));
        }
    }

    if (_readOnlyMessageWidget != nullptr) {
        readonly ? _readOnlyMessageWidget->animatedShow() : _readOnlyMessageWidget->animatedHide();
    }

    _readOnly = readonly;
}

#define SELECT_BY_MODIFIERS                  \
    if (startSelect) {                       \
        clearSelection();                    \
        _actSel = 2;                         \
        screen->selSetSelectionStart(false); \
        _selModeByModifiers = true;          \
    }

void TerminalView::keyPressEvent(QKeyEvent* event)
{
    Screen* screen = _screenWindow->screen();
    int histLines = screen->getHistLines();
    bool moved = true;
    if (session()->getSelectMode()) {
        int y;
        bool startSelect = false;
        int modifiers = event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier);
        if (_selModeModifiers != modifiers) {
            if (modifiers == 0) {
                if (_selModeByModifiers) {
                    _actSel = 0;
                    _selModeModifiers = 0;
                    _selModeByModifiers = false;
                }
            } else {
                if (event->key() >= Qt::Key_Home && event->key() <= Qt::Key_PageDown) {
                    startSelect = true;
                    _selModeModifiers = modifiers;
                }
            }
        }
        switch (event->key()) {
        case Qt::Key_Escape:
            sessionController()->setSelectMode(false);
            break;
        case Qt::Key_Left:
        case Qt::Key_H:
            SELECT_BY_MODIFIERS
            y = screen->selCursorLeft(1);
            if (histLines + y < _screenWindow->currentLine()) {
                scrollScreenWindow(ScreenWindow::RelativeScrollMode::ScrollLines, histLines + y - _screenWindow->currentLine());
            }
            break;
        case Qt::Key_Up:
        case Qt::Key_K:
            SELECT_BY_MODIFIERS
            y = screen->selCursorUp(1);
            if (histLines + y < _screenWindow->currentLine()) {
                scrollScreenWindow(ScreenWindow::RelativeScrollMode::ScrollLines, histLines + y - _screenWindow->currentLine());
            }
            break;
        case Qt::Key_Right:
        case Qt::Key_L:
            SELECT_BY_MODIFIERS
            y = screen->selCursorRight(1);
            if (histLines + y >= _screenWindow->currentLine() + screen->getLines()) {
                scrollScreenWindow(ScreenWindow::RelativeScrollMode::ScrollLines, histLines + y - _screenWindow->currentLine() - screen->getLines() + 1);
            }
            break;
        case Qt::Key_Down:
        case Qt::Key_J:
            SELECT_BY_MODIFIERS
            y = screen->selCursorDown(1);
            if (histLines + y >= _screenWindow->currentLine() + screen->getLines()) {
                scrollScreenWindow(ScreenWindow::RelativeScrollMode::ScrollLines, histLines + y - _screenWindow->currentLine() - screen->getLines() + 1);
            }
            break;
        case Qt::Key_Home:
            SELECT_BY_MODIFIERS
            screen->selCursorLeft(0);
            break;
        case Qt::Key_End:
            SELECT_BY_MODIFIERS
            screen->selCursorRight(0);
            break;
        case Qt::Key_V:
            if (_actSel == 0 || _selModeByModifiers) {
                clearSelection();
                _actSel = 2;
                _lineSelectionMode = event->text() == QStringLiteral("V");
                screen->selSetSelectionStart(_lineSelectionMode);
                _selModeByModifiers = 0;
            } else {
                _actSel = 0;
            }
            break;
        case Qt::Key_PageUp:
            SELECT_BY_MODIFIERS
            y = screen->selCursorUp(_scrollBar->scrollFullPage() ? -1 : 0);
            if (histLines + y < _screenWindow->currentLine()) {
                scrollScreenWindow(ScreenWindow::RelativeScrollMode::ScrollLines, histLines + y - _screenWindow->currentLine());
            }
            break;
        case Qt::Key_PageDown:
            SELECT_BY_MODIFIERS
            y = screen->selCursorDown(_scrollBar->scrollFullPage() ? -1 : 0);
            if (histLines + y >= _screenWindow->currentLine() + screen->getLines()) {
                scrollScreenWindow(ScreenWindow::RelativeScrollMode::ScrollLines, histLines + y - _screenWindow->currentLine() - screen->getLines() + 1);
            }
            break;
        case Qt::Key_F:
        case Qt::Key_D:
            if (event->modifiers() & Qt::ControlModifier) {
                y = screen->selCursorDown(-(event->key() == Qt::Key_F));
                if (histLines + y >= _screenWindow->currentLine() + screen->getLines()) {
                    scrollScreenWindow(ScreenWindow::RelativeScrollMode::ScrollLines, histLines + y - _screenWindow->currentLine() - screen->getLines() + 1);
                }
            } else {
                moved = false;
            }
            break;
        case Qt::Key_B:
        case Qt::Key_U:
            if (event->modifiers() & Qt::ControlModifier) {
                y = screen->selCursorUp(-(event->key() == Qt::Key_B));
                if (histLines + y < _screenWindow->currentLine()) {
                    scrollScreenWindow(ScreenWindow::RelativeScrollMode::ScrollLines, histLines + y - _screenWindow->currentLine());
                }
            } else {
                moved = false;
            }
            break;
        case Qt::Key_G:
            if (event->text() == QStringLiteral("G")) {
                y = screen->selCursorDown(-2);
                screen->selCursorRight(0);
                if (histLines + y >= _screenWindow->currentLine() + screen->getLines()) {
                    scrollScreenWindow(ScreenWindow::RelativeScrollMode::ScrollLines, histLines + y - _screenWindow->currentLine() - screen->getLines() + 1);
                }
            } else {
                y = screen->selCursorUp(-2);
                screen->selCursorLeft(0);
                if (histLines + y < _screenWindow->currentLine()) {
                    scrollScreenWindow(ScreenWindow::RelativeScrollMode::ScrollLines, histLines + y - _screenWindow->currentLine());
                }
            }
            break;
        default:
            moved = false;
            break;
        }
        if (event->text() == QStringLiteral("^")) {
            // Might be on different key(), depending on keyboard layout
            screen->selCursorLeft(0);
            moved = true;
        } else if (event->text() == QStringLiteral("$")) {
            // Might be on different key(), depending on keyboard layout
            screen->selCursorRight(0);
            moved = true;
        }
        if (moved && _actSel > 0) {
            screen->selSetSelectionEnd(_lineSelectionMode);
        }
        _screenWindow->notifyOutputChanged();
        return;
    }
    {
        auto [charLine, charColumn] = getCharacterPosition(viewMapFromGlobal(QCursor::pos()), !usesMouseTracking());

        // Don't process it if the filterchain handled it for us
        if (_filterChain->keyPressEvent(_display, event, charLine, charColumn)) {
            return;
        }
    }

    if (!_peekPrimaryShortcut.isEmpty() && _peekPrimaryShortcut.matches(QKeySequence(event->key() | event->modifiers()))) {
        Q_EMIT _display->peekPrimaryRequested(true);
    }

#ifdef Q_OS_MACOS // swap Ctrl and Meta
    if (event->modifiers() & Qt::MetaModifier) {
        event->setModifiers((event->modifiers() & ~Qt::MetaModifier) | Qt::ControlModifier);
    } else if (event->modifiers() & Qt::ControlModifier) {
        event->setModifiers((event->modifiers() & ~Qt::ControlModifier) | Qt::MetaModifier);
    }
#endif

    if (!_readOnly) {
        if (!_possibleTripleClick) {
            _actSel = 0; // Key stroke implies a screen update, so TerminalDisplay won't
                         // know where the current selection is.
        }

        if (_allowBlinkingCursor) {
            _blinkCursorTimer->start();
            if (_cursorBlinking) {
                // if cursor is blinking(hidden), blink it again to show it
                blinkCursorEvent();
            }
            Q_ASSERT(!_cursorBlinking);
        }
    }

    Q_EMIT _display->keyPressedSignal(event);

#ifndef QT_NO_ACCESSIBILITY
    if (!_readOnly) {
        QAccessibleTextCursorEvent textCursorEvent(_display, _usedColumns * _screenWindow->screen()->getCursorY() + _screenWindow->screen()->getCursorX());
        QAccessible::updateAccessibility(&textCursorEvent);
    }
#endif

    event->accept();
}

void TerminalView::keyReleaseEvent(QKeyEvent* event)
{
    if (_readOnly) {
        event->accept();
        return;
    }

    {
        auto [charLine, charColumn] = getCharacterPosition(viewMapFromGlobal(QCursor::pos()), !usesMouseTracking());
        _filterChain->keyReleaseEvent(_display, event, charLine, charColumn);
    }

    Q_EMIT _display->peekPrimaryRequested(false);

#ifdef Q_OS_MACOS // swap Ctrl and Meta
    if (event->modifiers() & Qt::MetaModifier) {
        event->setModifiers((event->modifiers() & ~Qt::MetaModifier) | Qt::ControlModifier);
    } else if (event->modifiers() & Qt::ControlModifier) {
        event->setModifiers((event->modifiers() & ~Qt::ControlModifier) | Qt::MetaModifier);
    }
#endif

    Q_EMIT _display->keyPressedSignal(event);
}

bool TerminalView::handleShortcutOverrideEvent(QKeyEvent* keyEvent)
{
    const int modifiers = keyEvent->modifiers();

    //  When a possible shortcut combination is pressed,
    //  emit the overrideShortcutCheck() signal to allow the host
    //  to decide whether the terminal should override it or not.
    if (modifiers != Qt::NoModifier) {
        int modifierCount = 0;
        unsigned int currentModifier = Qt::ShiftModifier;

        while (currentModifier <= Qt::KeypadModifier) {
            if ((modifiers & currentModifier) != 0u) {
                modifierCount++;
            }
            currentModifier <<= 1;
        }
        if (modifierCount < 2) {
            bool override = false;
            Q_EMIT _display->overrideShortcutCheck(keyEvent, override);
            if (override) {
                keyEvent->accept();
                return true;
            }
        }
    }

    // Override any of the following shortcuts because
    // they are needed by the terminal
    int keyCode = keyEvent->key() | modifiers;
    switch (keyCode) {
        // list is taken from the QLineEdit::event() code
    case Qt::Key_Tab:
    case Qt::Key_Delete:
    case Qt::Key_Home:
    case Qt::Key_End:
    case Qt::Key_Backspace:
    case Qt::Key_Left:
    case Qt::Key_Right:
    case Qt::Key_Slash:
    case Qt::Key_Period:
    case Qt::Key_Space:
        keyEvent->accept();
        return true;
    }
    return false;
}

bool TerminalView::event(QEvent* event)
{
    if (_sceneMode) {
        autoHideCursorEvent(event);
        // QQuickItem::contextMenuEvent() is virtual only from Qt 7; 6.x delivers it here.
        if (event->type() == QEvent::ContextMenu) {
            contextMenu(static_cast<QContextMenuEvent*>(event));
            event->accept();
            return true;
        }
        // The item's QScroller (TerminalDisplay::event() routes these for the facade).
        if (event->type() == QEvent::ScrollPrepare) {
            scrollPrepareEvent(static_cast<QScrollPrepareEvent*>(event));
            return true;
        }
        if (event->type() == QEvent::Scroll) {
            scrollEvent(static_cast<QScrollEvent*>(event));
            return true;
        }
    }
    switch (event->type()) {
    case QEvent::ShortcutOverride:
        if (handleShortcutOverrideEvent(static_cast<QKeyEvent*>(event))) {
            return true;
        }
        break;
    case QEvent::FocusOut:
    case QEvent::FocusIn:
        if (_screenWindow != nullptr) {
            // force a redraw on focusIn, fixes the
            // black screen bug when the view is focused
            // but doesn't redraws.
            _screenWindow->notifyOutputChanged();
        }
        update();
        break;
    default:
        break;
    }
    return QQuickPaintedItem::event(event);
}

bool TerminalView::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == _hostWidget && event->type() == QEvent::Show) {
        // Hiding the host (also when it's reparented) drops its scene graph, and a new
        // painter node is only painted where the item is dirty.
        QQuickPaintedItem::update();
    }
    return QQuickPaintedItem::eventFilter(watched, event);
}

void TerminalView::contextMenu(QContextMenuEvent* event)
{
    if (!usesMouseTracking() || event->modifiers().testFlag(Qt::ShiftModifier)) {
        Q_EMIT _display->configureRequest(event->pos());
    } else if (event->reason() != QContextMenuEvent::Mouse) {
        Q_EMIT _display->configureRequest(viewMapFromGlobal(QCursor::pos()));
    }
}

/* --------------------------------------------------------------------- */
/*                                                                       */
/*                                  Bell                                 */
/*                                                                       */
/* --------------------------------------------------------------------- */

void TerminalView::bell(const QString& message)
{
    _bell.bell(_display, message, viewHasFocus());
}

/* --------------------------------------------------------------------- */
/*                                                                       */
/* Drag & Drop                                                           */
/*                                                                       */
/* --------------------------------------------------------------------- */

void TerminalView::dragEnterEvent(QDragEnterEvent* event)
{
    // text/plain alone is enough for KDE-apps
    // text/uri-list is for supporting some non-KDE apps, such as thunar
    //   and pcmanfm
    // That also applies in dropEvent()
    const auto mimeData = event->mimeData();
    if ((!_readOnly) && (mimeData != nullptr) && (mimeData->hasFormat(QStringLiteral("text/plain")) || mimeData->hasFormat(QStringLiteral("text/uri-list")))) {
        event->acceptProposedAction();
    }
}

namespace {
QString extractDroppedText(const QList<QUrl>& urls)
{
    QString dropText;
    for (int i = 0; i < urls.count(); i++) {
        KIO::StatJob* job = KIO::mostLocalUrl(urls[i], KIO::HideProgressInfo);
        if (!job->exec()) {
            continue;
        }

        const QUrl url = job->mostLocalUrl();
        // in future it may be useful to be able to insert file names with drag-and-drop
        // without quoting them (this only affects paths with spaces in)
        dropText += KShell::quoteArg(url.isLocalFile() ? url.path() : url.url());

        // Each filename(including the last) should be followed by one space.
        dropText += QLatin1Char(' ');
    }
    return dropText;
}

void setupCdToUrlAction(const QString& dropText, const QUrl& url, QList<QAction*>& additionalActions, TerminalDisplay* display)
{
    KIO::StatJob* job = KIO::mostLocalUrl(url, KIO::HideProgressInfo);
    if (!job->exec()) {
        return;
    }

    const QUrl localUrl = job->mostLocalUrl();
    if (!localUrl.isLocalFile()) {
        return;
    }

    const QFileInfo fileInfo(localUrl.path());
    if (!fileInfo.isDir()) {
        return;
    }

    QAction* cdAction = new QAction(i18n("Change &Directory To"), display);
    const QByteArray triggerText = QString(QLatin1String(" cd ") + dropText + QLatin1Char('\n')).toLocal8Bit();
    display->connect(cdAction, &QAction::triggered, display, [display, triggerText] {
        Q_EMIT display->sendStringToEmu(triggerText);
    });
    additionalActions.append(cdAction);
}

}

void TerminalView::dropEvent(QDropEvent* event)
{
    if (_readOnly) {
        event->accept();
        return;
    }

    const auto mimeData = event->mimeData();
    if (mimeData == nullptr) {
        return;
    }
    const auto urls = mimeData->urls();
    const bool canBePasted = mimeData->hasFormat(QStringLiteral("text/plain")) || mimeData->hasFormat(QStringLiteral("text/uri-list"));

    QString dropText;
    if (!urls.isEmpty()) {
        // might invalidate mimeData thanks to job->exec()
        dropText = extractDroppedText(urls);

        // If our target is local we will open a popup - otherwise the fallback kicks
        // in and the URLs will simply be pasted as text.
        if (!_dropUrlsAsText && (_sessionController != nullptr) && _sessionController->url().isLocalFile()) {
            // A standard popup with Copy, Move and Link as options -
            // plus an additional Paste option.

            TerminalDisplay* display = _display;
            QAction* pasteAction = new QAction(i18n("&Paste Location"), display);
            connect(pasteAction, &QAction::triggered, display, [display, dropText] {
                Q_EMIT display->sendStringToEmu(dropText.toLocal8Bit());
            });

            QList<QAction*> additionalActions;
            additionalActions.append(pasteAction);

            if (urls.count() == 1) {
                setupCdToUrlAction(dropText, urls.at(0), additionalActions, display);
            }

            QUrl target = QUrl::fromLocalFile(_sessionController->currentDir());

            KIO::DropJob* job = KIO::drop(event, target);
            FrameworkDialogScope::attach(job, QStringLiteral("drop"));
            KJobWidgets::setWindow(job, display);
            job->setApplicationActions(additionalActions);
            return;
        }

    } else {
        dropText = mimeData->text();
    }

    if (canBePasted) {
        doPaste(dropText, false);
    }

    viewSetFocus(Qt::MouseFocusReason);
}

void TerminalView::doDrag()
{
    const QMimeData* clipboardMimeData = QApplication::clipboard()->mimeData(QClipboard::Selection);
    if (clipboardMimeData == nullptr) {
        return;
    }
    auto mimeData = new QMimeData();
    _dragInfo.state = diDragging;
    _dragInfo.dragObject = new QDrag(_display);
    mimeData->setText(clipboardMimeData->text());
    mimeData->setHtml(clipboardMimeData->html());
    _dragInfo.dragObject->setMimeData(mimeData);
    _dragInfo.dragObject->exec(Qt::CopyAction);
}

void TerminalView::setSessionController(SessionController* controller)
{
    _sessionController = controller;
    _headerBar->finishHeaderSetup(controller);
}

SessionController* TerminalView::sessionController()
{
    return _sessionController;
}

Session::Ptr TerminalView::session() const
{
    return _sessionController->session();
}

IncrementalSearchBar* TerminalView::searchBar() const
{
    return _searchBar;
}

void TerminalView::applyProfile(const Profile::Ptr& profile)
{
    // load color scheme
    _colorScheme = ViewManager::colorSchemeForProfile(profile);
    _terminalColor->applyProfile(profile, _colorScheme, sessionController()->session()->sessionId());
    setWallpaper(_colorScheme->wallpaper());

    // load font
    _terminalFont->applyProfile(profile);

    // set scroll-bar position
    _scrollBar->setScrollBarPosition(Enum::ScrollBarPositionEnum(profile->property<int>(Profile::ScrollBarPosition)));
    _scrollBar->setScrollFullPage(profile->property<bool>(Profile::ScrollFullPage));

    // show hint about terminal size after resizing
    _showTerminalSizeHint = profile->showTerminalSizeHint();
    _dimWhenInactive = profile->dimWhenInactive();
    _borderWhenActive = profile->borderWhenActive();

    // terminal features
    setBlinkingCursorEnabled(profile->blinkingCursorEnabled());
    setAnimatingCursorEnabled(profile->animatingCursorEnabled());
    setBlinkingTextEnabled(profile->blinkingTextEnabled());
    _tripleClickMode = Enum::TripleClickModeEnum(profile->property<int>(Profile::TripleClickMode));
    setAutoCopySelectedText(profile->autoCopySelectedText());
    _ctrlRequiredForDrag = profile->property<bool>(Profile::CtrlRequiredForDrag);
    _dropUrlsAsText = profile->property<bool>(Profile::DropUrlsAsText);
    _bidiEnabled = profile->bidiRenderingEnabled();
    _bidiLineLTR = profile->bidiLineLTR();
    _bidiTableDirOverride = profile->bidiTableDirOverride();
    _semanticUpDown = profile->semanticUpDown();
    _semanticInputClick = profile->semanticInputClick();
    _trimLeadingSpaces = profile->property<bool>(Profile::TrimLeadingSpacesInSelectedText);
    _trimTrailingSpaces = profile->property<bool>(Profile::TrimTrailingSpacesInSelectedText);
    _openLinksByDirectClick = profile->property<bool>(Profile::OpenLinksByDirectClickEnabled);
    setMiddleClickPasteMode(Enum::MiddleClickPasteModeEnum(profile->property<int>(Profile::MiddleClickPasteMode)));
    setCopyTextAsHTML(profile->property<bool>(Profile::CopyTextAsHTML));

    // highlight lines scrolled into view (must be applied before margin/center)
    _scrollBar->setHighlightScrolledLines(profile->property<bool>(Profile::HighlightScrolledLines));

    // margin/center
    setMargin(profile->property<int>(Profile::TerminalMargin));
    setCenterContents(profile->property<bool>(Profile::TerminalCenter));

    // cursor shape
    setKeyboardCursorShape(Enum::CursorShapeEnum(profile->property<int>(Profile::CursorShape)));

    // word characters
    setWordCharacters(profile->wordCharacters());

    // bell mode
    _bell.setBellMode(Enum::BellModeEnum(profile->property<int>(Profile::BellMode)));

    // mouse wheel zoom
    _mouseWheelZoom = profile->mouseWheelZoomEnabled();

    _displayVerticalLine = profile->verticalLine();
    _displayVerticalLineAtChar = profile->verticalLineAtChar();
    _scrollBar->setAlternateScrolling(profile->property<bool>(Profile::AlternateScrolling));
    _scrollBar->setMarkerSize(profile->property<double>(Profile::MarkerSize));
    _scrollBar->setMarkerColor(profile->property<QColor>(Profile::MarkerColor));
    _scrollBar->setSearchHighlightLineOpacity(profile->property<int>(Profile::SearchLineOpacity));
    _scrollBar->setSearchHighlightLineColor(profile->property<QColor>(Profile::SearchLineColor));
    _dimValue = profile->dimValue();
    _focusBorderColor = profile->focusBorderColor();

    _filterChain->setUrlHintsModifiers(Qt::KeyboardModifiers(profile->property<int>(Profile::UrlHintsModifiers)));
    _filterChain->setReverseUrlHints(profile->property<bool>(Profile::ReverseUrlHints));

    _peekPrimaryShortcut = profile->peekPrimaryKeySequence();
}

void TerminalView::printScreen()
{
    auto lprintContent = [this](QPainter& painter, bool friendly) {
        QPoint columnLines(_usedLines, _usedColumns);
        auto lfontget = [this]() {
            return _terminalFont->getVTFont();
        };
        auto lfontset = [this](const QFont& f) {
            _terminalFont->setVTFont(f);
        };

        _printManager->printContent(painter, friendly, columnLines, lfontget, lfontset);
    };
    _printManager->printRequest(lprintContent, _display);
}

Character TerminalView::getCursorCharacter(int column, int line)
{
    return _image[loc(column, line)];
}

int TerminalView::selectionState() const
{
    return _actSel;
}

void TerminalView::clearMouseSelection()
{
    if (!session()->getSelectMode()) {
        _screenWindow->clearSelection();
    }
}

int TerminalView::bidiMap(Character* screenline,
    QString& line,
    int* log2line,
    int* line2log,
    uint16_t* shapemap,
    int32_t* vis2line,
    bool& shaped,
    bool shape,
    bool bidi) const
{
    // screenline is the input line: the nth element is the nth character in the (logical) line in UCS4 encoding.
    // line is a translation of screenline to Utf-16 for ICU library
    // UTF-16 characters are not of constant length (and there are konsole's extended characters as well)
    // log2line and line2log translate positions in screenline to positions in line (and reverse)
    const int linewidth = _usedColumns;
    uint32_t notSkipped[MAX_LINE_WIDTH / 32] = {};
    int i;
    int lastNonSpace = 0;
    shaped = false;

    // use one string to assign into to avoid temporary allocations
    QString convertBuffer;

    for (i = 0; i < linewidth; i++) {
        int pos = line.size();
        log2line[i] = pos;
        line2log[pos] = i;
        notSkipped[pos / 32] |= 1ul << (pos % 32);
        const Character char_value = screenline[i];
        if (char_value.rendition.f.extended != 0) {
            // sequence of characters
            ushort extendedCharLength = 0;
            if (const char32_t* chars = ExtendedCharTable::instance.lookupExtendedChar(char_value.character, extendedCharLength)) {
                Q_ASSERT(extendedCharLength > 1);
                convertBuffer.assign(chars, chars + extendedCharLength);
                line.append(convertBuffer);
            }
            lastNonSpace = i;
        } else {
            convertBuffer.assign(&char_value.character, &char_value.character + 1);
            line.append(convertBuffer);
            if (!line[line.size() - 1].isSpace()) {
                lastNonSpace = i;
            }
        }
    }
    log2line[i] = line.size();
    // line.truncate(lastNonSpace + 1);
    UErrorCode errorCode = U_ZERO_ERROR;
    if (shape) {
        int added_a = -1;
        int lineLastNonSpace = log2line[lastNonSpace];
        // If last letters are Lam Alef, ICU converts to ligature, but puts
        // The space at the start of the line, ignoring the NEAR flag.
        // Add a fake 'a' at the end of the text to avoid this.
        // Remove the 'a' after the shaping.
        if (lineLastNonSpace > 0 && line[lineLastNonSpace - 1].unicode() == 0x0644
            && (line[lineLastNonSpace].unicode() == 0x0627 || line[lineLastNonSpace].unicode() == 0x0625 || line[lineLastNonSpace].unicode() == 0x0623
                || line[lineLastNonSpace].unicode() == 0x0622)) {
            if (lineLastNonSpace + 1 >= line.length()) {
                line += u'a';
            } else {
                line[lineLastNonSpace + 1] = u'a';
            }
            added_a = lineLastNonSpace + 1;
        }
        UChar shaped_line[MAX_LINE_WIDTH];
        u_shapeArabic(reinterpret_cast<const UChar*>(line.utf16()),
            line.length(),
            shaped_line,
            MAX_LINE_WIDTH,
            U_SHAPE_AGGREGATE_TASHKEEL_NOOP | U_SHAPE_LENGTH_FIXED_SPACES_NEAR | U_SHAPE_LETTERS_SHAPE,
            &errorCode);
        for (int i = 0; i < line.length(); i++) {
            if (line[i] != shaped_line[i]) {
                shaped = true;
                if (i < line.length() - 1 && line[i].unicode() == 0x0644
                    && (line[i + 1].unicode() == 0x0627 || line[i + 1].unicode() == 0x0625 || line[i + 1].unicode() == 0x0623
                        || line[i + 1].unicode() == 0x0622)
                    && ((shaped_line[i] == 0x0020) != (shaped_line[i + 1] == 0x0020))) {
                    switch (shaped_line[i] == 0x0020 ? shaped_line[i + 1] : shaped_line[i]) {
                    case 0x0fefc:
                        // Un ligature final form Lam-Alef
                        shaped_line[i] = 0xfee0;
                        shaped_line[i + 1] = 0xfe8e;
                        break;
                    case 0x0fefb:
                        // Un ligature isolated form Lam-Alef
                        shaped_line[i] = 0xfedf;
                        shaped_line[i + 1] = 0xfe8e;
                        break;
                    case 0x0fef6:
                        // Un ligature final form Lam-Alef with Madda
                        shaped_line[i] = 0xfee0;
                        shaped_line[i + 1] = 0xfe82;
                        break;
                    case 0x0fef5:
                        // Un ligature isolated form Lam-Alef with Madda
                        shaped_line[i] = 0xfedf;
                        shaped_line[i + 1] = 0xfe82;
                        break;
                    case 0x0fef8:
                        // Un ligature final form Lam-Alef with Hamza above
                        shaped_line[i] = 0xfee0;
                        shaped_line[i + 1] = 0xfe84;
                        break;
                    case 0x0fef7:
                        // Un ligature isolated form Lam-Alef with Hamza above
                        shaped_line[i] = 0xfedf;
                        shaped_line[i + 1] = 0xfe84;
                        break;
                    case 0x0fefa:
                        // Un ligature final form Lam-Alef with Hamza below
                        shaped_line[i] = 0xfee0;
                        shaped_line[i + 1] = 0xfe88;
                        break;
                    case 0x0fef9:
                        // Un ligature isolated form Lam-Alef with Hamza below
                        shaped_line[i] = 0xfedf;
                        shaped_line[i + 1] = 0xfe88;
                        break;
                    }
                }
            }
            shapemap[i] = shaped_line[i];
        }
        if (added_a > 0) {
            shapemap[added_a] = ' ';
            line[added_a] = u' ';
        }
    }
    if (!bidi) {
        return lastNonSpace;
    }
    UBiDiLevel paraLevel = _bidiLineLTR ? 0 : UBIDI_DEFAULT_LTR;
    if (_bidiTableDirOverride) {
        ubidi_setClassCallback(ubidi, BiDiClass, nullptr, nullptr, nullptr, &errorCode);
    }
    ubidi_setPara(ubidi, reinterpret_cast<const UChar*>(line.utf16()), line.length(), paraLevel, nullptr, &errorCode);
    int len = ubidi_getProcessedLength(ubidi);
    int32_t semi_vis2line[MAX_LINE_WIDTH];
    ubidi_getVisualMap(ubidi, semi_vis2line, &errorCode);
    int p = 0;
    for (int i = 0; i < len; i++) {
        if ((notSkipped[semi_vis2line[i] / 32] & (1ul << (semi_vis2line[i] % 32))) != 0) {
            vis2line[p++] = semi_vis2line[i];
        }
    }
    return _bidiLineLTR ? lastNonSpace : linewidth - 1;
}

void TerminalView::clearSelection()
{
    _screenWindow->clearSelection();
    _doubleClickSelectedText.clear();
    _doubleClickSelectedHtml.clear();
}

#include "moc_TerminalView.cpp"
