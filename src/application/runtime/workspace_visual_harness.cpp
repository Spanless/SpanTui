#include "application/runtime/workspace_visual_harness.h"

#include "application/application_constants.h"
#include "application/message_center.h"
#include "application/preferences.h"
#include "application/project_workspace_registry.h"
#include "application/runtime/internal_launch_options.h"
#include "application/runtime/qml_types.h"
#include "application/translator.h"
#include "application/ui_icon_catalog.h"
#include "application/workspace_controller.h"
#include "core/core_constants.h"
#include "core/external_tools.h"
#include "core/product_paths.h"
#include "documents/code_viewport_item.h"
#include "documents/editor_controller.h"
#include "monitoring/resource_monitor.h"
#include "platform/diagnostics/graphics_startup.h"
#include "terminal/api/terminal_manager.h"
#include "workspace/file_icon_theme.h"
#include "workspace/session_model.h"
#include "workspace/workspace_layout.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHoverEvent>
#include <QImage>
#include <QLockFile>
#include <QMetaObject>
#include <QMouseEvent>
#include <QPointer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSet>
#include <QTimer>
#include <QUuid>
#include <QVariantMap>

#include <functional>
#include <vector>

namespace span::application::runtime {

namespace {

QString galleryRoot(const QString &gallery)
{
    if (gallery == kGalleryBoundary) {
        return QStringLiteral("BoundaryGallery");
    }
    if (gallery == kGalleryPaneHeader) {
        return QStringLiteral("PaneHeaderGallery");
    }
    return {};
}

}

int runGalleryApplication(QGuiApplication &app, const InternalLaunchOptions &options)
{
    const QString root = galleryRoot(options.gallery);
    if (root.isEmpty()) {
        qWarning().noquote() << "Unknown gallery" << options.gallery << "- expected" << kGalleryBoundary << "or"
                             << kGalleryPaneHeader;
        return -1;
    }
    Preferences preferences;
    UiIconCatalog uiIcons;
    FileIconTheme fileIcons;
    fileIcons.setKnownNames(uiIcons.names());
    ResourceMonitor resources([] { return QVector<ResourceSampleProvider::SessionTarget>(); });
    exposePreferences(preferences);
    QmlInstance<UiIconCatalog>::set(&uiIcons);
    QmlInstance<FileIconTheme>::set(&fileIcons);
    QmlInstance<ResourceMonitor>::set(&resources);
    QQmlApplicationEngine engine;
    Translator translator(&preferences.appearance, &engine);
    QObject::connect(
        &engine, &QQmlApplicationEngine::objectCreationFailed,
        &app, []() { QCoreApplication::exit(-1); },
        Qt::QueuedConnection);
    engine.loadFromModule(kQmlModuleUri, root);
    auto *window = qobject_cast<QQuickWindow *>(
        engine.rootObjects().value(0));
    if (!window) {
        return -1;
    }
    span::platform::diagnostics::configurePipelineCache(window, QString(), false);
    configureGalleryWindow(options, window);
    return app.exec();
}

namespace {

QString ownerLockPath(const QString &runPath)
{
    return runPath + QStringLiteral(".lock");
}

std::unique_ptr<QLockFile> tryOwn(const QString &runPath)
{
    auto owner = std::make_unique<QLockFile>(ownerLockPath(runPath));
    owner->setStaleLockTime(0);
    if (!owner->tryLock(0)) {
        return {};
    }
    return owner;
}

void purgeAbandonedRuns(const QDir &runs)
{
    const QFileInfoList directories = runs.entryInfoList(
        {QStringLiteral("run-*")}, QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden);
    for (const QFileInfo &directory : directories) {
        if (auto owner = tryOwn(directory.absoluteFilePath())) {
            if (!QDir(directory.absoluteFilePath()).removeRecursively()) {
                qWarning().noquote() << "Could not remove abandoned isolated run"
                                     << QDir::toNativeSeparators(directory.absoluteFilePath());
            }
        }
    }
    const QFileInfoList locks = runs.entryInfoList(
        {QStringLiteral("run-*.lock")}, QDir::Files | QDir::Hidden);
    for (const QFileInfo &lock : locks) {
        const QString runPath = lock.absoluteFilePath().chopped(5);
        if (!QFileInfo::exists(runPath)) {
            tryOwn(runPath);
        }
    }
}

}

IsolatedRunData::IsolatedRunData(QString path, std::unique_ptr<QLockFile> owner)
    : m_path(std::move(path))
    , m_owner(std::move(owner))
{
}

IsolatedRunData::~IsolatedRunData()
{
    QDir(m_path).removeRecursively();
    m_owner.reset();
}

std::unique_ptr<IsolatedRunData> IsolatedRunData::create(QString *errorMessage)
{
    const QDir runs(span::core::ProductPaths::isolatedRunsDirectory());
    if (!runs.mkpath(QStringLiteral("."))) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("cannot create %1")
                                .arg(QDir::toNativeSeparators(runs.absolutePath()));
        }
        return nullptr;
    }
    purgeAbandonedRuns(runs);
    // Lock before creating dir; an unlocked dir is treated as abandoned.
    const QString path = runs.filePath(
        QStringLiteral("run-") + QUuid::createUuid().toString(QUuid::WithoutBraces));
    auto owner = tryOwn(path);
    if (!owner || !QDir().mkpath(path)) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("cannot create %1")
                                .arg(QDir::toNativeSeparators(path));
        }
        return nullptr;
    }
    return std::unique_ptr<IsolatedRunData>(new IsolatedRunData(path, std::move(owner)));
}

std::unique_ptr<IsolatedRunData> isolateVisualHarnessPersistence(const InternalLaunchOptions &options,
                                                                 SettingsStore &store, QString *errorMessage)
{
    if (errorMessage) {
        errorMessage->clear();
    }
    if (!options.workspaceShot && !options.isolatedWorkspace) {
        return {};
    }
    QString reason;
    auto data = IsolatedRunData::create(&reason);
    if (!data) {
        // Fail closed so an isolated run never touches the real database.
        if (errorMessage) {
            *errorMessage = QStringLiteral(
                "Could not create an isolated workspace data directory (%1); "
                "refusing to fall back to the live product database.").arg(reason);
        }
        return nullptr;
    }
    store.setDatabasePathForTesting(QDir(data->path()).filePath(QStringLiteral("workspace.db")));
    return data;
}

namespace {

constexpr int kAuditStepDelayMs = 80;
constexpr int kAuditGitTimeoutMs = 5000;
constexpr qreal kAuditWordOffsetX = 28.0;
constexpr qreal kAuditEditorTopInset = 6.0;
constexpr qreal kAuditLineCenterFactor = 0.5;
constexpr int kAuditMaxHoverItems = 36;

bool writeUtf8File(const QString &path, const QByteArray &content)
{
    const QFileInfo info(path);
    if (!QDir().mkpath(info.absolutePath())) {
        return false;
    }
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    return file.write(content) == content.size();
}

bool runGitFixtureCmd(const QString &workingDir, const QStringList &args)
{
    const QString gitExe = span::core::toolExecutable(span::core::ExternalTool::Git);
    if (gitExe.isEmpty()) {
        qCritical().noquote() << "UI audit fixture aborted: Git executable not found.";
        return false;
    }
    QProcess proc;
    proc.setWorkingDirectory(workingDir);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    env.insert(QStringLiteral("GIT_OPTIONAL_LOCKS"), QStringLiteral("0"));
    proc.setProcessEnvironment(env);
    proc.start(gitExe, args);
    if (!proc.waitForFinished(kAuditGitTimeoutMs)) {
        proc.kill();
        proc.waitForFinished(span::core::kProcessKillWaitMs);
        qCritical().noquote() << "UI audit fixture Git command timed out:" << args.join(QLatin1Char(' '));
        return false;
    }
    if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
        qCritical().noquote() << "UI audit fixture Git command failed:" << args.join(QLatin1Char(' '))
                              << QString::fromUtf8(proc.readAllStandardError()).trimmed();
        return false;
    }
    return true;
}

QString prepareUiAuditFixture(const QString &projectPath)
{
    const QFileInfo targetInfo(projectPath);
    if (targetInfo.exists() || targetInfo.isSymLink()) {
        if (targetInfo.isSymLink() || !targetInfo.isDir()) {
            qCritical().noquote() << "Refusing to create UI audit fixture at non-directory path:"
                                  << QDir::toNativeSeparators(projectPath);
            return {};
        }
        const QDir existingDir(projectPath);
        const bool hasGit = existingDir.exists(QStringLiteral(".git"));
        const bool nonEmpty =
            !existingDir.entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot).isEmpty();
        if (hasGit || nonEmpty) {
            qCritical().noquote() << "Refusing to mutate non-empty directory or Git repository for UI audit fixture:"
                                  << QDir::toNativeSeparators(projectPath);
            return {};
        }
    }
    if (span::core::toolExecutable(span::core::ExternalTool::Git).isEmpty()) {
        qCritical().noquote() << "UI audit fixture aborted: Git executable not found.";
        return {};
    }
    if (!QDir().mkpath(projectPath)) {
        qCritical().noquote() << "Cannot create UI audit fixture directory:" << QDir::toNativeSeparators(projectPath);
        return {};
    }
    const QString samplePath = QDir(projectPath).filePath(QStringLiteral("sample.py"));
    const QString nestedPath = QDir(projectPath).filePath(QStringLiteral("nested/helper.py"));
    if (!writeUtf8File(samplePath, QByteArrayLiteral("_REPO_ROOT = \"base\"\n_TOOLS_DIR = \"tools\"\n"))
        || !writeUtf8File(nestedPath, QByteArrayLiteral("def helper():\n    return 1\n"))) {
        qCritical().noquote() << "Cannot write initial UI audit fixture files in:"
                              << QDir::toNativeSeparators(projectPath);
        return {};
    }

    if (!runGitFixtureCmd(projectPath, {QStringLiteral("init"), QStringLiteral("-q")})
        || !runGitFixtureCmd(projectPath, {QStringLiteral("add"), QStringLiteral(".")})
        || !runGitFixtureCmd(projectPath,
                             {QStringLiteral("-c"), QStringLiteral("user.name=Audit"), QStringLiteral("-c"),
                              QStringLiteral("user.email=audit@example.test"), QStringLiteral("-c"),
                              QStringLiteral("commit.gpgsign=false"), QStringLiteral("commit"), QStringLiteral("-q"),
                              QStringLiteral("-m"), QStringLiteral("init audit fixture")})
        || !runGitFixtureCmd(projectPath,
                             {QStringLiteral("branch"), QStringLiteral("-f"), QStringLiteral("feature/audit")})
        || !runGitFixtureCmd(projectPath, {QStringLiteral("tag"), QStringLiteral("-f"), QStringLiteral("v0.0.1")})) {
        return {};
    }

    if (!writeUtf8File(samplePath, QByteArrayLiteral("_REPO_ROOT = \"changed\"\n_TOOLS_DIR = \"tools\"\n"))
        || !writeUtf8File(nestedPath, QByteArrayLiteral("def helper():\n    return 2\n"))) {
        qCritical().noquote() << "Cannot write modified UI audit fixture files in:"
                              << QDir::toNativeSeparators(projectPath);
        return {};
    }
    return samplePath;
}

void collectObjectsImpl(QObject *root, QSet<const QObject *> &seen, const std::function<void(QObject *)> &visit)
{
    if (!root || seen.contains(root)) {
        return;
    }
    seen.insert(root);
    visit(root);
    if (auto *win = qobject_cast<QQuickWindow *>(root)) {
        collectObjectsImpl(win->contentItem(), seen, visit);
    }
    if (auto *item = qobject_cast<QQuickItem *>(root)) {
        for (QQuickItem *childItem : item->childItems()) {
            collectObjectsImpl(childItem, seen, visit);
        }
    }
    for (QObject *child : root->children()) {
        collectObjectsImpl(child, seen, visit);
    }
}

void collectObjects(QObject *root, const std::function<void(QObject *)> &visit)
{
    QSet<const QObject *> seen;
    collectObjectsImpl(root, seen, visit);
}

bool classMatchesPrefix(const QObject *obj, const char *prefix)
{
    if (!obj || !obj->metaObject()) {
        return false;
    }
    const QByteArrayView name(obj->metaObject()->className());
    return name.startsWith(prefix);
}

void sendSyntheticHover(QQuickItem *item)
{
    if (!item || !item->isVisible() || item->width() <= 0.0 || item->height() <= 0.0) {
        return;
    }
    const QPointF center(item->width() * kAuditLineCenterFactor, item->height() * kAuditLineCenterFactor);
    const QPointF outside(-1.0, -1.0);
    QHoverEvent enter(QEvent::HoverEnter, center, center, outside, Qt::NoModifier);
    QCoreApplication::sendEvent(item, &enter);
    QHoverEvent move(QEvent::HoverMove, center, center, center, Qt::NoModifier);
    QCoreApplication::sendEvent(item, &move);
    QHoverEvent leave(QEvent::HoverLeave, outside, outside, center, Qt::NoModifier);
    QCoreApplication::sendEvent(item, &leave);
}

void sweepVisibleHovers(QQuickWindow *window)
{
    if (!window) {
        return;
    }
    int visited = 0;
    collectObjects(window->contentItem(), [&visited](QObject *obj) {
        if (visited >= kAuditMaxHoverItems) {
            return;
        }
        auto *item = qobject_cast<QQuickItem *>(obj);
        if (!item || !item->isVisible() || item->width() <= 0.0 || item->height() <= 0.0) {
            return;
        }
        if (classMatchesPrefix(obj, "ChromeButton") || classMatchesPrefix(obj, "SegmentedControl")
            || classMatchesPrefix(obj, "WorkspaceTab") || classMatchesPrefix(obj, "HelpTooltip")
            || classMatchesPrefix(obj, "Stepper") || classMatchesPrefix(obj, "AppSwitch")
            || classMatchesPrefix(obj, "DiffFileRow") || classMatchesPrefix(obj, "QQuickMouseArea")) {
            sendSyntheticHover(item);
            ++visited;
        }
    });
}

QObject *findFirstByClassPrefix(QObject *root, const char *prefix, bool visibleOnly = false)
{
    QObject *found = nullptr;
    collectObjects(root, [&](QObject *obj) {
        if (found || !classMatchesPrefix(obj, prefix)) {
            return;
        }
        if (visibleOnly) {
            if (auto *item = qobject_cast<QQuickItem *>(obj); !item || !item->isVisible()) {
                return;
            }
        }
        found = obj;
    });
    return found;
}

void runWorkspaceUiAudit(const InternalLaunchOptions &options, QQuickWindow *window,
                         const WorkspaceVisualHarnessContext &context)
{
    auto failureLog = std::make_shared<QStringList>();
    auto steps = std::make_shared<std::vector<std::function<void()>>>();
    const QPointer<QQuickWindow> safeWindow(window);
    const QPointer<AppearanceSettings> appearance(context.appearance);
    const QPointer<span::workspace::WorkspaceLayout> layout(context.layout);

    auto reached = std::make_shared<QSet<QString>>();
    steps->push_back([safeWindow]() { sweepVisibleHovers(safeWindow); });

    steps->push_back([safeWindow]() {
        if (safeWindow) {
            safeWindow->setProperty("page", QStringLiteral("settings"));
        }
    });

    const QStringList sections = {
        QStringLiteral("general"),     QStringLiteral("interface"), QStringLiteral("terminal"),
        QStringLiteral("colors"),      QStringLiteral("shortcuts"), QStringLiteral("remote"),
        QStringLiteral("environment"), QStringLiteral("developer"), QStringLiteral("interface"),
    };
    for (const QString &section : sections) {
        steps->push_back([safeWindow, section, reached]() {
            if (QObject *settings = findFirstByClassPrefix(safeWindow, "Settings")) {
                reached->insert(QStringLiteral("Settings"));
                settings->setProperty("activeSection", section);
            }
        });
    }

    steps->push_back([appearance]() {
        if (appearance) {
            appearance->setFontPreset(QStringLiteral("custom"));
        }
    });
    steps->push_back([safeWindow, reached]() {
        sweepVisibleHovers(safeWindow);
        if (QObject *picker = findFirstByClassPrefix(safeWindow, "FontPicker", true)) {
            reached->insert(QStringLiteral("FontPicker"));
            QMetaObject::invokeMethod(picker, "openPopup");
            if (QObject *popup = picker->property("popup").value<QObject *>()) {
                QMetaObject::invokeMethod(popup, "close");
            }
        }
        if (QObject *weightPicker = findFirstByClassPrefix(safeWindow, "FontWeightPicker", true)) {
            reached->insert(QStringLiteral("FontWeightPicker"));
            QMetaObject::invokeMethod(weightPicker, "openPopup");
            if (QObject *popup = weightPicker->property("popup").value<QObject *>()) {
                QMetaObject::invokeMethod(popup, "close");
            }
        }
    });
    steps->push_back([appearance]() {
        if (appearance) {
            appearance->setFontPreset(QStringLiteral("span"));
            appearance->setFontPreset(QStringLiteral("system"));
            appearance->setFontPreset(QStringLiteral("custom"));
            appearance->setFontPreset(QStringLiteral("span"));
        }
    });
    steps->push_back([safeWindow, appearance]() {
        if (QObject *settings = findFirstByClassPrefix(safeWindow, "Settings")) {
            settings->setProperty("activeSection", QStringLiteral("colors"));
        }
        if (appearance) {
            appearance->setThemeMode(kThemeLight);
            appearance->setThemeMode(kThemeDark);
        }
    });
    steps->push_back([safeWindow, reached]() {
        if (QObject *schemes = findFirstByClassPrefix(safeWindow, "TerminalColorSchemeSettings")) {
            reached->insert(QStringLiteral("TerminalColorSchemeSettings"));
            const QVariantList list = schemes->property("schemes").toList();
            if (!list.isEmpty()) {
                QMetaObject::invokeMethod(schemes, "openEditor", Q_ARG(QVariant, list.constFirst()), Q_ARG(bool, true));
                QMetaObject::invokeMethod(schemes, "closeEditor");
            }
        }
        if (safeWindow) {
            safeWindow->setProperty("page", QStringLiteral("workspace"));
        }
    });

    steps->push_back([layout]() {
        if (layout) {
            layout->setSideCollapsed(QStringLiteral("right"), false);
            layout->setRightPage(QStringLiteral("files"));
        }
    });
    steps->push_back([safeWindow, layout]() {
        sweepVisibleHovers(safeWindow);
        if (layout) {
            layout->setRightPage(QStringLiteral("diff"));
        }
    });
    steps->push_back([safeWindow, reached]() {
        if (QObject *diffList = findFirstByClassPrefix(safeWindow, "GitCommitDiffList")) {
            reached->insert(QStringLiteral("GitCommitDiffList"));
            diffList->setProperty("grouped", false);
            diffList->setProperty("grouped", true);
            QMetaObject::invokeMethod(diffList, "toggleDir", Q_ARG(QString, QStringLiteral("nested")));
            QMetaObject::invokeMethod(diffList, "toggleDir", Q_ARG(QString, QStringLiteral("nested")));
            QMetaObject::invokeMethod(diffList, "setAllExpanded", Q_ARG(bool, true));
        }
    });
    steps->push_back([safeWindow]() {
        sweepVisibleHovers(safeWindow);
        if (QObject *diffList = findFirstByClassPrefix(safeWindow, "GitCommitDiffList")) {
            QMetaObject::invokeMethod(diffList, "setAllExpanded", Q_ARG(bool, false));
            diffList->setProperty("grouped", false);
            diffList->setProperty("grouped", true);
        }
    });
    steps->push_back([layout]() {
        if (layout) {
            layout->setRightPage(QStringLiteral("history"));
        }
    });
    steps->push_back([safeWindow, reached]() {
        if (QObject *logView = findFirstByClassPrefix(safeWindow, "GitLogView")) {
            reached->insert(QStringLiteral("GitLogView"));
            logView->setProperty("query", QStringLiteral("init"));
            QMetaObject::invokeMethod(logView, "clearQuery");
        }
    });
    steps->push_back([safeWindow]() {
        if (auto *header = qobject_cast<QQuickItem *>(findFirstByClassPrefix(safeWindow, "TerminalHeaderRow", true))) {
            QMetaObject::invokeMethod(header, "branchClicked", Q_ARG(QQuickItem *, header));
        }
    });
    steps->push_back([safeWindow, reached]() {
        if (QObject *refsTree = findFirstByClassPrefix(safeWindow, "GitRefsTree")) {
            reached->insert(QStringLiteral("GitRefsTree"));
            refsTree->setProperty("query", QStringLiteral("feature"));
            refsTree->setProperty("query", QStringLiteral("v0.0.1"));
            refsTree->setProperty("query", QStringLiteral("nonexistent-branch-xyz"));
            refsTree->setProperty("query", QString());
            refsTree->setProperty("localExpanded", false);
            refsTree->setProperty("localExpanded", true);
            refsTree->setProperty("tagExpanded", false);
            refsTree->setProperty("tagExpanded", true);
            sweepVisibleHovers(safeWindow);
        }
        if (QObject *branchPopup = findFirstByClassPrefix(safeWindow, "BranchPopup")) {
            QMetaObject::invokeMethod(branchPopup, "close");
        }
    });
    steps->push_back([safeWindow, failureLog, reached]() {
        CodeViewportItem *editorViewport = nullptr;
        collectObjects(safeWindow, [&editorViewport](QObject *obj) {
            if (editorViewport) {
                return;
            }
            if (auto *vp = qobject_cast<CodeViewportItem *>(obj)) {
                if (vp->mode() == QLatin1String("editor") && vp->controller() && vp->controller()->hasDocument()) {
                    editorViewport = vp;
                }
            }
        });
        if (!editorViewport) {
            failureLog->append(QStringLiteral("Editor CodeViewportItem missing during UI audit."));
            return;
        }
        reached->insert(QStringLiteral("CodeViewportItem"));
        const QPointF wordPos(editorViewport->pinnedLeftInset() + kAuditWordOffsetX,
                              kAuditEditorTopInset + editorViewport->lineHeight() * kAuditLineCenterFactor);
        const auto sendMouse = [&](QEvent::Type type, Qt::MouseButtons buttons) {
            QMouseEvent event(type, wordPos, wordPos, wordPos, Qt::LeftButton, buttons, Qt::NoModifier);
            QCoreApplication::sendEvent(editorViewport, &event);
        };
        sendMouse(QEvent::MouseButtonPress, Qt::LeftButton);
        sendMouse(QEvent::MouseButtonRelease, Qt::NoButton);
        sendMouse(QEvent::MouseButtonPress, Qt::LeftButton);
        sendMouse(QEvent::MouseButtonDblClick, Qt::LeftButton);
        sendMouse(QEvent::MouseButtonRelease, Qt::NoButton);
        EditorController *controller = editorViewport->controller();
        if (controller->cursorLine() != 1 || controller->selectedText() != QLatin1String("_REPO_ROOT")) {
            failureLog->append(QStringLiteral("Double-click regression: line=%1 selected='%2'")
                                   .arg(controller->cursorLine())
                                   .arg(controller->selectedText()));
        }
    });
    steps->push_back([safeWindow]() {
        if (safeWindow) {
            QMetaObject::invokeMethod(safeWindow, "openInbox", Q_ARG(QQuickItem *, safeWindow->contentItem()));
        }
    });
    steps->push_back([safeWindow]() {
        if (QObject *popup = findFirstByClassPrefix(safeWindow, "MessageCenterPopup")) {
            QMetaObject::invokeMethod(popup, "close");
        }
        if (auto *messages = MessageCenter::instance()) {
            messages->setInboxOpen(false);
        }
    });
    steps->push_back([safeWindow, options, expectedNotice = context.expectedGraphicsNotice, failureLog, reached]() {
        const QStringList required = {
            QStringLiteral("Settings"),          QStringLiteral("FontPicker"),
            QStringLiteral("FontWeightPicker"),  QStringLiteral("TerminalColorSchemeSettings"),
            QStringLiteral("GitCommitDiffList"), QStringLiteral("GitLogView"),
            QStringLiteral("GitRefsTree"),       QStringLiteral("CodeViewportItem"),
        };
        for (const QString &name : required) {
            if (!reached->contains(name)) {
                failureLog->append(QStringLiteral("UI audit did not reach required component: %1").arg(name));
            }
        }
        if (auto *messages = MessageCenter::instance()) {
            const int rows = messages->rowCount();
            for (int r = 0; r < rows; ++r) {
                const QModelIndex idx = messages->index(r, 0);
                const QString kind = messages->data(idx, MessageCenter::KindRole).toString();
                const QString body = messages->data(idx, MessageCenter::BodyRole).toString();
                if ((kind == QLatin1String("warning") || kind == QLatin1String("error"))
                    && (expectedNotice.isEmpty() || body != expectedNotice)) {
                    failureLog->append(QStringLiteral("[%1] %2").arg(kind, body));
                }
            }
        }
        if (safeWindow && !options.workspaceShotPath.isEmpty()) {
            const QImage shot = safeWindow->grabWindow();
            if (shot.isNull() || !shot.save(options.workspaceShotPath)) {
                failureLog->append(
                    QStringLiteral("Cannot save workspace screenshot: %1").arg(options.workspaceShotPath));
            }
        }
        if (!failureLog->isEmpty()) {
            for (const QString &line : *failureLog) {
                fprintf(stderr, "UI_AUDIT_FAIL: %s\n", qUtf8Printable(line));
            }
            fflush(stderr);
            QCoreApplication::exit(1);
            return;
        }
        QCoreApplication::quit();
    });

    auto nextIndex = std::make_shared<size_t>(0);
    auto *timer = new QTimer(window);
    timer->setSingleShot(true);
    QObject::connect(timer, &QTimer::timeout, window, [timer, steps, nextIndex]() {
        if (*nextIndex >= steps->size()) {
            return;
        }
        const auto action = (*steps)[(*nextIndex)++];
        action();
        if (*nextIndex < steps->size()) {
            timer->start(kAuditStepDelayMs);
        }
    });
    timer->start(options.workspaceShotDelayMs);
}

} // namespace

void applyVisualHarnessState(const InternalLaunchOptions &options, AppearanceSettings &appearance,
                             span::application::ProjectWorkspaceRegistry &projects,
                             span::application::WorkspaceController &workspaceController)
{
    if (!options.workspaceShot) {
        return;
    }
    appearance.setThemeMode(options.workspaceShotTheme);
    QString projectPath = options.workspaceShotProjectPath;
    if (projectPath.isEmpty() && !options.workspaceShotFilePath.isEmpty()) {
        projectPath = QFileInfo(options.workspaceShotFilePath).absolutePath();
    }
    if (projectPath.isEmpty()) {
        return;
    }
    QString fileToOpen = options.workspaceShotFilePath;
    if (options.workspaceUiAudit && fileToOpen.isEmpty()) {
        fileToOpen = prepareUiAuditFixture(projectPath);
        if (fileToOpen.isEmpty()) {
            return;
        }
    }
    projects.addProject(projectPath);
    if (!fileToOpen.isEmpty()) {
        workspaceController.openFile(projectPath, fileToOpen);
    }
    if (options.workspaceShotTerminal) {
        workspaceController.createSession(projectPath, QStringLiteral("Terminal"), projectPath);
    }
}

void createVisualHarnessTerminals(
    const InternalLaunchOptions &options,
    const SessionModel &sessionModel,
    span::terminal::TerminalManager &terminalManager)
{
    if (!options.workspaceShot) {
        return;
    }

    for (const SessionRecord &session : sessionModel.records()) {
        terminalManager.createSession(session.id, session.cwd, {});
    }
}

void configureGalleryWindow(const InternalLaunchOptions &options, QQuickWindow *window)
{
    window->setProperty("darkMode", options.galleryTheme != kThemeLight);
    window->setVisibility(QWindow::Windowed);
    if (options.galleryShotPath.isEmpty()) {
        return;
    }
    QTimer::singleShot(800, window, [window, path = options.galleryShotPath]() {
        const QImage shot = window->grabWindow();
        if (shot.isNull() || !shot.save(path)) {
            qWarning().noquote() << "Cannot save gallery screenshot:" << path;
        }
        QCoreApplication::quit();
    });
}

void configureWorkspaceShotWindow(const InternalLaunchOptions &options, QQuickWindow *window,
                                  const WorkspaceVisualHarnessContext &context)
{
    window->showNormal();
    window->setGeometry(0, 0, options.workspaceShotViewport.width(), options.workspaceShotViewport.height());
    window->setProperty("page", options.workspaceShotPage);
    if (!options.workspaceShotRightTool.isEmpty()) {
        window->setProperty("shotRightPage", options.workspaceShotRightTool);
    }
    if (options.workspaceUiAudit) {
        runWorkspaceUiAudit(options, window, context);
        return;
    }
    QTimer::singleShot(options.workspaceShotDelayMs, window, [window, path = options.workspaceShotPath]() {
        const QImage shot = window->grabWindow();
        if (shot.isNull() || !shot.save(path)) {
            qWarning().noquote() << "Cannot save workspace screenshot:" << path;
        }
        QCoreApplication::quit();
    });
}

}
