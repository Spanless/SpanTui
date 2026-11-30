#include "platform/window_chrome_geometry.h"

#include <QTest>

#include <memory>

using window_chrome_geometry::clampToVirtualDesktop;

class WindowChromeClampTest final : public QObject {
    Q_OBJECT

private slots:
    void clampToVirtualDesktopPullsOffscreenAndNegativeOriginRectsBack();
};

void WindowChromeClampTest::clampToVirtualDesktopPullsOffscreenAndNegativeOriginRectsBack()
{
    const QSize minimum(980, 640);
    QCOMPARE(clampToVirtualDesktop(QRect(100, 120, 1320, 820), QRect(0, 0, 2560, 1440), minimum),
             QRect(100, 120, 1320, 820));
    QCOMPARE(clampToVirtualDesktop(QRect(3000, 2000, 1320, 820), QRect(0, 0, 1920, 1080), minimum),
             QRect(600, 260, 1320, 820));
    QCOMPARE(clampToVirtualDesktop(QRect(0, 0, 1920, 1080), QRect(0, 0, 1280, 720), minimum), QRect(0, 0, 1280, 720));
    QCOMPARE(clampToVirtualDesktop(QRect(-1800, 100, 1320, 820), QRect(-1920, 0, 3840, 1080), minimum),
             QRect(-1800, 100, 1320, 820));
    QVERIFY(!clampToVirtualDesktop(QRect(), QRect(0, 0, 1920, 1080), minimum).isValid());
}

namespace spantui::test {
std::unique_ptr<QObject> createWindowChromeClampTest()
{
    return std::make_unique<WindowChromeClampTest>();
}
} // namespace spantui::test

#include "window_chrome_clamp_test.moc"
