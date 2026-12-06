#include "platform/window_chrome.h"

#include "platform/window_chrome_geometry.h"

#include <QGuiApplication>
#include <QDebug>
#include <QQuickItem>
#include <QQuickWindow>

#include <windows.h>

#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <thread>

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

namespace {

// Win10 1809-1909 rejects DWMWA_USE_IMMERSIVE_DARK_MODE (20); fallback attr is 19.
constexpr DWORD kLegacyImmersiveDarkMode = 19;

using window_chrome_geometry::HitRegion;

int resizeBandWidth(HWND hwnd) {
    const UINT dpi = GetDpiForWindow(hwnd);
    return GetSystemMetricsForDpi(SM_CXSIZEFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
}

// Leave 1px on auto-hide taskbar edges when maximized so the bar can slide out.
unsigned int queryAutoHideTaskbarEdges(HWND hwnd) {
    unsigned int found = 0;
    HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info)) {
        return found;
    }
    const UINT edges[] = {ABE_LEFT, ABE_TOP, ABE_RIGHT, ABE_BOTTOM};
    for (UINT edge : edges) {
        APPBARDATA bar{};
        bar.cbSize = sizeof(bar);
        bar.uEdge = edge;
        bar.rc = info.rcMonitor;
        if (!SHAppBarMessage(ABM_GETAUTOHIDEBAREX, &bar)) {
            continue;
        }
        found |= 1u << edge;
    }
    return found;
}

void reserveAutoHideTaskbar(unsigned int edges, RECT *client) {
    if (edges & (1u << ABE_LEFT)) client->left += 1;
    if (edges & (1u << ABE_TOP)) client->top += 1;
    if (edges & (1u << ABE_RIGHT)) client->right -= 1;
    if (edges & (1u << ABE_BOTTOM)) client->bottom -= 1;
}

// Pin to monitor work area: frame-metric insets leave gaps on frameless WS_THICKFRAME.
bool maximizedClientRect(HWND hwnd, unsigned int autoHideEdges, RECT *client) {
    HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info)) {
        return false;
    }
    *client = info.rcWork;
    reserveAutoHideTaskbar(autoHideEdges, client);
    return true;
}

LRESULT hitRegionToNative(HitRegion region) {
    switch (region) {
    case HitRegion::Nowhere: return HTNOWHERE;
    case HitRegion::Caption: return HTCAPTION;
    case HitRegion::MaxButton: return HTMAXBUTTON;
    case HitRegion::Left: return HTLEFT;
    case HitRegion::Right: return HTRIGHT;
    case HitRegion::Top: return HTTOP;
    case HitRegion::Bottom: return HTBOTTOM;
    case HitRegion::TopLeft: return HTTOPLEFT;
    case HitRegion::TopRight: return HTTOPRIGHT;
    case HitRegion::BottomLeft: return HTBOTTOMLEFT;
    case HitRegion::BottomRight: return HTBOTTOMRIGHT;
    case HitRegion::Client: break;
    }
    return HTCLIENT;
}

void showNativeSystemMenu(HWND hwnd, int screenX, int screenY) {
    HMENU menu = GetSystemMenu(hwnd, FALSE);
    if (!menu) {
        return;
    }
    const bool zoomed = IsZoomed(hwnd);
    EnableMenuItem(menu, SC_RESTORE, MF_BYCOMMAND | (zoomed ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(menu, SC_MAXIMIZE, MF_BYCOMMAND | (zoomed ? MF_GRAYED : MF_ENABLED));
    EnableMenuItem(menu, SC_MOVE, MF_BYCOMMAND | (zoomed ? MF_GRAYED : MF_ENABLED));
    EnableMenuItem(menu, SC_SIZE, MF_BYCOMMAND | (zoomed ? MF_GRAYED : MF_ENABLED));
    const int command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, screenX, screenY, 0, hwnd, nullptr);
    if (command != 0) {
        PostMessageW(hwnd, WM_SYSCOMMAND, static_cast<WPARAM>(command), 0);
    }
}

struct AutoHideTaskbarCache {
    std::atomic_uint edges{0};
    std::atomic_bool queryActive{false};
    std::atomic_bool refreshRequested{false};
};

QRect physicalItemRect(const QQuickWindow *window, const QQuickItem *item, qreal dpr)
{
    if (!item || !item->isVisible() || !window) {
        return QRect();
    }
    const QRectF scene = item->mapRectToScene(QRectF(0, 0, item->width(), item->height()));
    return QRectF(scene.x() * dpr, scene.y() * dpr, scene.width() * dpr, scene.height() * dpr).toRect();
}

void refreshAutoHideTaskbarEdges(HWND hwnd, const std::shared_ptr<AutoHideTaskbarCache> &cache)
{
    if (!hwnd) {
        cache->edges.store(0, std::memory_order_release);
        return;
    }
    cache->refreshRequested.store(true, std::memory_order_release);
    bool expected = false;
    if (!cache->queryActive.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        return;
    }
    std::thread([cache, hwnd]() {
        while (true) {
            cache->refreshRequested.store(false, std::memory_order_release);
            cache->edges.store(queryAutoHideTaskbarEdges(hwnd), std::memory_order_release);
            cache->queryActive.store(false, std::memory_order_release);
            if (!cache->refreshRequested.load(std::memory_order_acquire)) {
                return;
            }
            bool idle = false;
            if (!cache->queryActive.compare_exchange_strong(idle, true, std::memory_order_acq_rel)) {
                return;
            }
        }
    }).detach();
}

} // namespace

struct WindowChrome::Native {
    HWND hwnd = nullptr;
    std::shared_ptr<AutoHideTaskbarCache> autoHideTaskbarCache = std::make_shared<AutoHideTaskbarCache>();
    unsigned int lastNativeSizeType = 0;
};

WindowChrome::WindowChrome(QObject *parent) : QObject(parent), m_native(std::make_unique<Native>()) {}

WindowChrome::~WindowChrome()
{
    if (qGuiApp) {
        qGuiApp->removeNativeEventFilter(this);
    }
}

void WindowChrome::attach(QQuickWindow *window) {
    Q_ASSERT(window);
    m_window = window;
    m_transitionFactsOnly = false;
    HWND hwnd = reinterpret_cast<HWND>(window->winId());
    m_native->hwnd = hwnd;
    m_native->lastNativeSizeType = IsIconic(hwnd) ? SIZE_MINIMIZED : (IsZoomed(hwnd) ? SIZE_MAXIMIZED : SIZE_RESTORED);
    const auto refreshTaskbarEdges = [this]() {
        QMetaObject::invokeMethod(
            this, [this]() { refreshAutoHideTaskbarEdges(m_native->hwnd, m_native->autoHideTaskbarCache); },
            Qt::QueuedConnection);
    };
    refreshTaskbarEdges();
    connect(window, &QWindow::screenChanged, this, refreshTaskbarEdges);

    // Install native filter before SWP_FRAMECHANGED: it sends WM_NCCALCSIZE
    // synchronously, and default handling paints a duplicate native caption.
    qGuiApp->installNativeEventFilter(this);

    // Restore WS_CAPTION|WS_THICKFRAME for DWM transitions/min/max; WM_NCCALCSIZE
    // absorbs the caption so Windows never draws a second title bar.
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    SetWindowLongPtrW(hwnd, GWL_STYLE,
                      style | WS_THICKFRAME | WS_CAPTION | WS_MAXIMIZEBOX | WS_MINIMIZEBOX | WS_SYSMENU);

    const MARGINS margins{0, 0, 1, 0};
    DwmExtendFrameIntoClientArea(hwnd, &margins);
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);

    m_normalGeometry = window->geometry();
    connect(window, &QWindow::windowStateChanged, this, [this](Qt::WindowState) {
        syncMaximizedFromNative();
    });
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
    HWND hwnd = reinterpret_cast<HWND>(window->winId());
    m_native->hwnd = hwnd;
    m_native->lastNativeSizeType = IsIconic(hwnd) ? SIZE_MINIMIZED : (IsZoomed(hwnd) ? SIZE_MAXIMIZED : SIZE_RESTORED);
    qGuiApp->installNativeEventFilter(this);
}

QRect WindowChrome::normalGeometry() const {
    if (m_window && m_native->hwnd) {
        HWND hwnd = m_native->hwnd;
        if (!IsZoomed(hwnd) && !IsIconic(hwnd)) {
            return m_window->geometry();
        }
    }
    return m_normalGeometry;
}

bool WindowChrome::maximized() const {
    return m_maximized;
}

bool WindowChrome::effectivelyMaximized() const {
    if (!m_native->hwnd) {
        return m_maximized;
    }
    HWND hwnd = m_native->hwnd;
    if (IsZoomed(hwnd)) {
        return true;
    }
    WINDOWPLACEMENT placement{};
    placement.length = sizeof(placement);
    if (GetWindowPlacement(hwnd, &placement)) {
        if (placement.showCmd == SW_SHOWMAXIMIZED) {
            return true;
        }
        if (placement.showCmd == SW_SHOWMINIMIZED && (placement.flags & WPF_RESTORETOMAXIMIZED)) {
            return true;
        }
    }
    return false;
}

void WindowChrome::minimize() {
    if (!m_native->hwnd) {
        return;
    }
    PostMessageW(m_native->hwnd, WM_SYSCOMMAND, SC_MINIMIZE, 0);
}

void WindowChrome::toggleMaximize() {
    if (!m_native->hwnd) {
        return;
    }
    HWND hwnd = m_native->hwnd;
    if (IsZoomed(hwnd)) {
        PostMessageW(hwnd, WM_SYSCOMMAND, SC_RESTORE, 0);
    } else {
        if (m_window && !IsIconic(hwnd)) {
            m_normalGeometry = m_window->geometry();
        }
        PostMessageW(hwnd, WM_SYSCOMMAND, SC_MAXIMIZE, 0);
    }
}

void WindowChrome::requestClose() {
    if (m_window) {
        m_window->close();
    }
}

void WindowChrome::setDarkFrame(bool dark) {
    if (!m_native->hwnd) {
        return;
    }
    const BOOL value = dark ? TRUE : FALSE;
    const HWND hwnd = m_native->hwnd;
    if (FAILED(DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &value, sizeof(value)))) {
        DwmSetWindowAttribute(hwnd, kLegacyImmersiveDarkMode, &value, sizeof(value));
    }
}

void WindowChrome::setTitleBarHeight(int logicalHeight) {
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

bool WindowChrome::nativeMoveOrResizeHeld(const QWindow *window)
{
    return window && ::GetCapture() == reinterpret_cast<HWND>(window->winId());
}

bool WindowChrome::systemCaptionButtons() const
{
    return false;
}

bool WindowChrome::eventFilter(QObject *watched, QEvent *event)
{
    return QObject::eventFilter(watched, event);
}

void WindowChrome::setMaximized(bool value) {
    if (m_maximized != value) {
        m_maximized = value;
        emit maximizedChanged();
    }
}

void WindowChrome::syncMaximizedFromNative() {
    if (!m_native->hwnd) {
        return;
    }
    setMaximized(IsZoomed(m_native->hwnd) != FALSE);
}

void WindowChrome::trackNormalGeometry() {
    if (!m_window || !m_native->hwnd) {
        return;
    }
    HWND hwnd = m_native->hwnd;
    if (!IsZoomed(hwnd) && !IsIconic(hwnd)) {
        m_normalGeometry = m_window->geometry();
    }
}

bool WindowChrome::nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) {
    if (eventType != "windows_generic_MSG" || !m_window || !m_native->hwnd) {
        return false;
    }
    MSG *msg = static_cast<MSG *>(message);
    HWND hwnd = m_native->hwnd;
    if (msg->hwnd != hwnd) {
        return false;
    }

    if (m_transitionFactsOnly) {
        switch (msg->message) {
        case WM_SIZE:
            if ((msg->wParam == SIZE_MAXIMIZED || msg->wParam == SIZE_RESTORED || msg->wParam == SIZE_MINIMIZED)
                && msg->wParam != m_native->lastNativeSizeType) {
                m_native->lastNativeSizeType = static_cast<unsigned int>(msg->wParam);
                emit nativeWindowStateChanged(static_cast<int>(msg->wParam));
            }
            return false;
        case WM_ENTERSIZEMOVE:
            emit interactiveResizeStarted();
            return false;
        case WM_EXITSIZEMOVE:
            emit interactiveResizeEnded();
            return false;
        case WM_DPICHANGED:
            emit devicePixelRatioChanged();
            return false;
        default:
            return false;
        }
    }

    switch (msg->message) {
    case WM_NCCALCSIZE: {
        if (msg->wParam != TRUE) {
            return false;
        }
        auto *params = reinterpret_cast<NCCALCSIZE_PARAMS *>(msg->lParam);
        RECT *client = &params->rgrc[0];
        if (IsZoomed(hwnd)) {
            maximizedClientRect(hwnd, m_native->autoHideTaskbarCache->edges.load(std::memory_order_acquire), client);
        }
        *result = 0;
        return true;
    }

    case WM_SIZE:
        if ((msg->wParam == SIZE_MAXIMIZED || msg->wParam == SIZE_RESTORED || msg->wParam == SIZE_MINIMIZED)
            && msg->wParam != m_native->lastNativeSizeType) {
            m_native->lastNativeSizeType = static_cast<unsigned int>(msg->wParam);
            syncMaximizedFromNative();
            emit nativeWindowStateChanged(static_cast<int>(msg->wParam));
        }
        return false;

    case WM_ENTERSIZEMOVE:
        emit interactiveResizeStarted();
        return false;

    case WM_EXITSIZEMOVE:
        emit interactiveResizeEnded();
        QMetaObject::invokeMethod(
            this, [this]() { refreshAutoHideTaskbarEdges(m_native->hwnd, m_native->autoHideTaskbarCache); },
            Qt::QueuedConnection);
        return false;

    case WM_DPICHANGED:
        emit devicePixelRatioChanged();
        return false;

    case WM_NCHITTEST: {
        POINT pt{GET_X_LPARAM(msg->lParam), GET_Y_LPARAM(msg->lParam)};
        ScreenToClient(hwnd, &pt);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        const QPoint pos(pt.x, pt.y);
        const QSize clientSize(rc.right - rc.left, rc.bottom - rc.top);
        const bool maximized = IsZoomed(hwnd) != FALSE;
        const qreal dpr = m_window->devicePixelRatio();
        const int resizeBand = maximized ? 0 : resizeBandWidth(hwnd);
        const int titleBarHeightPx = qRound(m_titleBarHeight * dpr);

        const HitRegion coarse =
            window_chrome_geometry::hitTest(pos, clientSize, resizeBand, titleBarHeightPx, QRect(), {}, maximized);
        if (coarse == HitRegion::Client) {
            return false;
        }
        if (coarse != HitRegion::Caption) {
            // HTNOWHERE avoids eating taskbar/desktop clicks in maximized overhang.
            *result = hitRegionToNative(coarse);
            return true;
        }

        qsizetype write = 0;
        bool onInteractive = false;
        for (qsizetype i = 0; i < m_interactiveItems.size(); ++i) {
            const QPointer<QQuickItem> item = m_interactiveItems.at(i);
            if (!item) {
                continue;
            }
            if (write != i) {
                m_interactiveItems[write] = item;
            }
            ++write;
            if (!onInteractive) {
                const QRect rect = physicalItemRect(m_window, item, dpr);
                if (rect.isValid() && rect.contains(pos)) {
                    onInteractive = true;
                }
            }
        }
        m_interactiveItems.resize(write);

        if (onInteractive) {
            return false;
        }
        *result = HTCAPTION;
        return true;
    }

    case WM_NCRBUTTONUP:
        if (msg->wParam == HTCAPTION) {
            showNativeSystemMenu(hwnd, GET_X_LPARAM(msg->lParam), GET_Y_LPARAM(msg->lParam));
            *result = 0;
            return true;
        }
        return false;

    // lParam=-1 stops DefWindowProc from painting a classic non-client frame.
    case WM_NCACTIVATE:
        *result = DefWindowProcW(hwnd, WM_NCACTIVATE, msg->wParam, -1);
        return true;

    default:
        return false;
    }
}
