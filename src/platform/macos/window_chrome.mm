#include "platform/window_chrome.h"

#include "platform/window_chrome_geometry.h"

#include <QGuiApplication>
#include <QMouseEvent>
#include <QQuickItem>
#include <QQuickWindow>

#include <algorithm>

#import <AppKit/AppKit.h>

namespace {

// Offscreen tests have no NSView/NSWindow.
NSWindow *nsWindowOf(const QWindow *window)
{
    if (!window || QGuiApplication::platformName() != QLatin1String("cocoa")) return nil;
    NSView *view = (__bridge NSView *)reinterpret_cast<void *>(window->winId());
    return view.window;
}

int nativeStateOf(Qt::WindowStates states)
{
    if (states & Qt::WindowMinimized) return 1;
    if (states & (Qt::WindowMaximized | Qt::WindowFullScreen)) return 2;
    return 0;
}

enum class TitleBarDoubleClick { Zoom, Minimize, None };

TitleBarDoubleClick titleBarDoubleClickAction()
{
    NSString *action = [[NSUserDefaults standardUserDefaults] stringForKey:@"AppleActionOnDoubleClick"];
    if ([action isEqualToString:@"Minimize"]) return TitleBarDoubleClick::Minimize;
    if ([action isEqualToString:@"None"]) return TitleBarDoubleClick::None;
    return TitleBarDoubleClick::Zoom;
}

// Traffic-light rect in top-left logical coords; null in full screen (separate titlebar window).
QRectF captionButtonsRectOf(NSWindow *window)
{
    if (!window || (window.styleMask & NSWindowStyleMaskFullScreen)) return {};
    [window layoutIfNeeded];
    NSRect united = NSZeroRect;
    for (NSWindowButton kind : {NSWindowCloseButton, NSWindowMiniaturizeButton, NSWindowZoomButton}) {
        NSButton *button = [window standardWindowButton:kind];
        if (!button || button.hidden) continue;
        const NSRect frame = [button convertRect:button.bounds toView:nil];
        united = NSIsEmptyRect(united) ? frame : NSUnionRect(united, frame);
    }
    if (NSIsEmptyRect(united)) return {};
    const CGFloat height = window.frame.size.height;
    return QRectF(united.origin.x, height - NSMaxY(united), united.size.width, united.size.height);
}

} // namespace

struct WindowChrome::Native {
    __weak NSWindow *window = nil;
    NSMutableArray<id> *observers = [NSMutableArray array];
    int lastNativeState = 0;

    void removeObservers()
    {
        for (id observer in observers) {
            [[NSNotificationCenter defaultCenter] removeObserver:observer];
        }
        [observers removeAllObjects];
    }

    ~Native() { removeObservers(); }
};

WindowChrome::WindowChrome(QObject *parent) : QObject(parent), m_native(std::make_unique<Native>()) {}

WindowChrome::~WindowChrome() = default;

void WindowChrome::attach(QQuickWindow *window)
{
    Q_ASSERT(window);
    // Create NSWindow before expanding content over title bar; creating it
    // already expanded grows the frame upward above the screen.
    const QRect declared = window->geometry();
    window->create();
    window->setFlags((window->flags() & ~Qt::FramelessWindowHint) | Qt::ExpandedClientAreaHint
                     | Qt::NoTitleBarBackgroundHint);
    // Compact unified toolbar gives ~38 pt title band so traffic lights center on header row.
    NSWindow *nsWindow = nsWindowOf(window);
    if (nsWindow) {
        nsWindow.titleVisibility = NSWindowTitleHidden;
        NSToolbar *toolbar = [[NSToolbar alloc] initWithIdentifier:@"SpanTuiTitlebar"];
        toolbar.allowsUserCustomization = NO;
        nsWindow.toolbar = toolbar;
        nsWindow.toolbarStyle = NSWindowToolbarStyleUnifiedCompact;
        nsWindow.titlebarSeparatorStyle = NSTitlebarSeparatorStyleNone;
    }
    window->setGeometry(declared);
    observeTransitions(window);
    QPointer<WindowChrome> self(this);
    const auto syncCaptionButtons = [self] {
        if (!self) return;
        const QRectF rect = captionButtonsRectOf(self->m_native->window);
        if (!rect.isNull()) self->setCaptionButtonsRect(rect);
    };
    syncCaptionButtons();
    if (nsWindow) {
        for (NSNotificationName name : {NSWindowDidResizeNotification, NSWindowDidExitFullScreenNotification}) {
            [m_native->observers addObject:[[NSNotificationCenter defaultCenter] addObserverForName:name
                                                                                             object:nsWindow
                                                                                              queue:nil
                                                                                         usingBlock:^(NSNotification *) {
                                                                                           syncCaptionButtons();
                                                                                         }]];
        }
    }
    m_transitionFactsOnly = false;
    window->installEventFilter(this);

    m_normalGeometry = window->geometry();
    connect(window, &QWindow::xChanged, this, &WindowChrome::trackNormalGeometry);
    connect(window, &QWindow::yChanged, this, &WindowChrome::trackNormalGeometry);
    connect(window, &QWindow::widthChanged, this, &WindowChrome::trackNormalGeometry);
    connect(window, &QWindow::heightChanged, this, &WindowChrome::trackNormalGeometry);
    syncMaximizedFromNative();
}

void WindowChrome::observeTransitions(QQuickWindow *window)
{
    Q_ASSERT(window);
    m_window = window;
    m_transitionFactsOnly = true;
    m_native->removeObservers();
    NSWindow *nsWindow = nsWindowOf(window);
    m_native->window = nsWindow;
    m_native->lastNativeState = nativeStateOf(window->windowStates());

    // A nil object would observe every window in the process.
    if (nsWindow) {
        QPointer<WindowChrome> self(this);
        const auto observe = [&](NSNotificationName name, void (^block)(NSNotification *)) {
            [m_native->observers addObject:[[NSNotificationCenter defaultCenter] addObserverForName:name
                                                                                             object:nsWindow
                                                                                              queue:nil
                                                                                         usingBlock:block]];
        };
        observe(NSWindowWillStartLiveResizeNotification, ^(NSNotification *) {
            if (self) emit self->interactiveResizeStarted();
        });
        observe(NSWindowDidEndLiveResizeNotification, ^(NSNotification *) {
            if (self) emit self->interactiveResizeEnded();
        });
        observe(NSWindowDidChangeBackingPropertiesNotification, ^(NSNotification *) {
            if (self) emit self->devicePixelRatioChanged();
        });
    }

    connect(window, &QWindow::windowStateChanged, this, [this](Qt::WindowState) {
        if (!m_window) return;
        const int state = nativeStateOf(m_window->windowStates());
        if (!m_transitionFactsOnly) syncMaximizedFromNative();
        if (state != m_native->lastNativeState) {
            m_native->lastNativeState = state;
            emit nativeWindowStateChanged(state);
        }
    });
}

QRect WindowChrome::normalGeometry() const
{
    if (m_window && nativeStateOf(m_window->windowStates()) == 0) {
        return m_window->geometry();
    }
    return m_normalGeometry;
}

bool WindowChrome::maximized() const
{
    return m_maximized;
}

bool WindowChrome::effectivelyMaximized() const
{
    return m_maximized;
}

bool WindowChrome::systemCaptionButtons() const
{
    return true;
}

bool WindowChrome::nativeMoveOrResizeHeld(const QWindow *window)
{
    NSWindow *nsWindow = nsWindowOf(window);
    return nsWindow && nsWindow.inLiveResize;
}

void WindowChrome::minimize()
{
    if (m_window) m_window->showMinimized();
}

void WindowChrome::toggleMaximize()
{
    if (!m_window) return;
    if (m_window->windowStates() & Qt::WindowFullScreen) {
        m_window->showNormal();
        return;
    }
    if (NSWindow *window = m_native->window) {
        [window zoom:nil];
    }
}

void WindowChrome::requestClose()
{
    if (m_window) m_window->close();
}

void WindowChrome::setDarkFrame(bool dark)
{
    if (NSWindow *window = m_native->window) {
        window.appearance = [NSAppearance appearanceNamed:dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
    }
}

void WindowChrome::setTitleBarHeight(int logicalHeight)
{
    m_titleBarHeight = logicalHeight;
}

void WindowChrome::addInteractiveItem(QQuickItem *item)
{
    if (!item) {
        return;
    }
    m_interactiveItems.erase(std::remove_if(m_interactiveItems.begin(), m_interactiveItems.end(),
                                            [](const QPointer<QQuickItem> &entry) { return entry.isNull(); }),
                             m_interactiveItems.end());
    if (m_interactiveItems.contains(item)) {
        return;
    }
    m_interactiveItems.push_back(item);
    connect(item, &QObject::destroyed, this, [this](QObject *destroyed) {
        m_interactiveItems.erase(std::remove_if(m_interactiveItems.begin(), m_interactiveItems.end(),
                                                [destroyed](const QPointer<QQuickItem> &entry) {
                                                    return entry.isNull() || entry.data() == destroyed;
                                                }),
                                 m_interactiveItems.end());
    });
}

bool WindowChrome::nativeEventFilter(const QByteArray &, void *, qintptr *)
{
    return false;
}

bool WindowChrome::eventFilter(QObject *watched, QEvent *event)
{
    if (watched != m_window || m_transitionFactsOnly) {
        return QObject::eventFilter(watched, event);
    }
    const QEvent::Type type = event->type();
    if (type != QEvent::MouseButtonPress && type != QEvent::MouseButtonDblClick) {
        return QObject::eventFilter(watched, event);
    }
    auto *mouse = static_cast<QMouseEvent *>(event);
    if (mouse->button() != Qt::LeftButton) {
        return QObject::eventFilter(watched, event);
    }
    QVector<QRect> interactive;
    interactive.reserve(m_interactiveItems.size());
    for (const auto &item : m_interactiveItems) {
        if (item && item->isVisible()) {
            interactive.push_back(item->mapRectToScene(QRectF(0, 0, item->width(), item->height())).toAlignedRect());
        }
    }
    const auto region = window_chrome_geometry::hitTest(mouse->position().toPoint(), m_window->size(), 0,
                                                        m_titleBarHeight, QRect(), interactive, m_maximized);
    if (region != window_chrome_geometry::HitRegion::Caption) {
        return QObject::eventFilter(watched, event);
    }
    if (type == QEvent::MouseButtonPress) {
        m_window->startSystemMove();
        return true;
    }
    switch (titleBarDoubleClickAction()) {
    case TitleBarDoubleClick::Zoom:
        toggleMaximize();
        break;
    case TitleBarDoubleClick::Minimize:
        minimize();
        break;
    case TitleBarDoubleClick::None:
        break;
    }
    return true;
}

void WindowChrome::setMaximized(bool value)
{
    if (m_maximized != value) {
        m_maximized = value;
        emit maximizedChanged();
    }
}

void WindowChrome::syncMaximizedFromNative()
{
    if (!m_window) return;
    const Qt::WindowStates states = m_window->windowStates();
    if (!(states & Qt::WindowMinimized)) {
        setMaximized((states & (Qt::WindowMaximized | Qt::WindowFullScreen)) != 0);
    }
}

void WindowChrome::trackNormalGeometry()
{
    if (m_window && nativeStateOf(m_window->windowStates()) == 0) {
        m_normalGeometry = m_window->geometry();
    }
}
