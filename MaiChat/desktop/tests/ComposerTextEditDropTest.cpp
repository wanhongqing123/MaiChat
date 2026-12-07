// Owned Qt drag-boundary regression; never accesses Explorer, the clipboard or user files.
// Native-window execution complements, rather than replaces, Windows OLE drag acceptance.
#include <QApplication>
#include <QDir>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileInfo>
#include <QMimeData>
#include <QTemporaryDir>
#include <QTextCursor>
#include <QUrl>
#include <QtTest>

#include "ui/ComposerTextEdit.h"

// Opt-in Windows OLE helpers are separate from the synthetic Qt event cases.
#if defined(Q_OS_WIN)
#include <QDateTime>
#include <QDrag>
#include <QEventLoop>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMouseEvent>
#include <QScreen>
#include <QTimer>
#include <atomic>
#include <chrono>
#include <thread>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace {
class OwnedDragSource final : public QLabel {
public:
    explicit OwnedDragSource(const QString& file, QWidget* parent) : QLabel(parent), path(file) {
        setText(QStringLiteral("Owned native file source\nDrag stays inside this fixture"));
        setAlignment(Qt::AlignCenter);
        setStyleSheet(QStringLiteral("background:#d4e7fa;color:#172638;border:1px solid #5189bd;"));
    }
    QString path;
    QPoint pressed;
    bool started = false, finished = false;
    Qt::DropAction result = Qt::IgnoreAction;
protected:
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton) pressed = event->position().toPoint();
    }
    void mouseMoveEvent(QMouseEvent* event) override {
        if (started || !(event->buttons() & Qt::LeftButton)
                || (event->position().toPoint() - pressed).manhattanLength() < QApplication::startDragDistance()) return;
        started = true;
        auto* mime = new QMimeData;
        mime->setUrls({QUrl::fromLocalFile(path)});
        QDrag drag(this);
        drag.setMimeData(mime);
        result = drag.exec(Qt::CopyAction | Qt::MoveAction, Qt::MoveAction);
        finished = true;
    }
};

// Observe virtual calls while retaining the production editor's exact routing/actions.
class ObservedComposer final : public ComposerTextEdit {
public:
    explicit ObservedComposer(QWidget* parent) : ComposerTextEdit(parent) {}
    int enters = 0, drops = 0;
    Qt::DropAction proposed = Qt::IgnoreAction, acceptedEnter = Qt::IgnoreAction;
protected:
    void dragEnterEvent(QDragEnterEvent* event) override {
        ++enters;
        proposed = event->proposedAction();
        ComposerTextEdit::dragEnterEvent(event);
        acceptedEnter = event->isAccepted() ? event->dropAction() : Qt::IgnoreAction;
    }
    void dropEvent(QDropEvent* event) override {
        ++drops;
        ComposerTextEdit::dropEvent(event);
    }
};

struct OwnedNativePointer {
    HWND window = nullptr;
    POINT original{}, safe{};
    std::atomic<bool> button{false}, stop{false}, guarded{true};
    bool owns(POINT point) const {
        const HWND hit = WindowFromPoint(point);
        DWORD process = 0;
        GetWindowThreadProcessId(hit, &process);
        return hit && process == GetCurrentProcessId() && GetAncestor(hit, GA_ROOT) == window;
    }
    bool move(POINT point) {
        if (stop || !owns(point)) { guarded = false; return false; }
        if (!SetCursorPos(point.x, point.y)) { guarded = false; return false; }
        return true;
    }
    void release() {
        if (!button.exchange(false)) return;
        // Pair only this fixture's injected down. Prefer the guarded owned source
        // if a human moved the pointer while OLE was pumping its native loop.
        POINT current{};
        if (GetCursorPos(&current) && !owns(current) && owns(safe)) SetCursorPos(safe.x, safe.y);
        INPUT input{};
        input.type = INPUT_MOUSE;
        input.mi.dwFlags = MOUSEEVENTF_LEFTUP;
        if (SendInput(1, &input, sizeof(input)) != 1) guarded = false;
    }
    ~OwnedNativePointer() {
        QDrag::cancel();
        release();
        // Never restore onto an unrelated window; no click accompanies restoration.
        if (owns(original)) SetCursorPos(original.x, original.y);
    }
};

POINT nativePoint(QWidget& surface, QWidget& child, QPoint point) {
    const QPoint logical = child.mapTo(&surface, point);
    const qreal scale = surface.devicePixelRatioF();
    POINT native{qRound(logical.x() * scale), qRound(logical.y() * scale)};
    if (!ClientToScreen(reinterpret_cast<HWND>(surface.winId()), &native)) return {-1, -1};
    return native;
}
QJsonArray pointJson(POINT value) { return {int(value.x), int(value.y)}; }
} // namespace
#endif

namespace {
class MimeComposer final : public ComposerTextEdit {
public:
    using ComposerTextEdit::insertFromMimeData;
};
} // namespace

class ComposerTextEditDropTest : public QObject {
    Q_OBJECT
private slots:
    void localUrlDropsUseCopyAndPreserveDraftAndSource_data();
    void localUrlDropsUseCopyAndPreserveDraftAndSource();
    void unhandledPasteKeepsLiteralPlainText();
#if defined(Q_OS_WIN)
    void ownedNativeOleFileDropCopies_data();
    void ownedNativeOleFileDropCopies();
#endif
};

void ComposerTextEditDropTest::localUrlDropsUseCopyAndPreserveDraftAndSource_data() {
    QTest::addColumn<bool>("editorFrame");
    QTest::addColumn<int>("actionKind");
    QTest::addColumn<QString>("sourceKind");
    for (const bool frame : {false, true}) {
        for (int action = 0; action < 3; ++action) {
            for (const QString& source : {QStringLiteral("file"), QStringLiteral("folder"),
                                         QStringLiteral("missing")}) {
                const QByteArray name = QStringLiteral("%1-%2-%3")
                    .arg(frame ? QStringLiteral("frame") : QStringLiteral("viewport"),
                         action == 0 ? QStringLiteral("copy") : action == 1
                             ? QStringLiteral("move-and-copy") : QStringLiteral("move-only"), source)
                    .toLatin1();
                QTest::newRow(name.constData()) << frame << action << source;
            }
        }
    }
}

void ComposerTextEditDropTest::localUrlDropsUseCopyAndPreserveDraftAndSource() {
    QFETCH(bool, editorFrame);
    QFETCH(int, actionKind);
    QFETCH(QString, sourceKind);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString originalPath = directory.filePath(QStringLiteral("owned clip 视频.mp4"));
    const QByteArray originalBytes("OWNED SOURCE MUST REMAIN UNCHANGED");
    {
        QFile original(originalPath);
        QVERIFY(original.open(QIODevice::WriteOnly));
        QCOMPARE(original.write(originalBytes), qint64(originalBytes.size()));
    }
    QString selectedPath = originalPath;
    if (sourceKind == QStringLiteral("folder")) {
        selectedPath = directory.filePath(QStringLiteral("owned folder"));
        QVERIFY(QDir().mkpath(selectedPath));
    } else if (sourceKind == QStringLiteral("missing")) {
        selectedPath = directory.filePath(QStringLiteral("owned missing.mp4"));
        QVERIFY(!QFileInfo::exists(selectedPath));
    }

    ComposerTextEdit editor;
    const QString draft = QStringLiteral("Existing draft stays literal **unchanged**.");
    editor.setPlainText(draft);
    editor.resize(520, 180);
    int calls = 0;
    QList<QUrl> received;
    editor.setMimeHandler([&](const QMimeData* source) {
        ++calls;
        received = source->urls();
        // Business handlers own file eligibility, including rejection notices
        // for folders/missing paths. The shared editor must deliver exactly once.
        return true;
    });
    editor.show();
    QVERIFY(QTest::qWaitForWindowExposed(&editor));

    QMimeData mime;
    const QUrl selectedUrl = QUrl::fromLocalFile(selectedPath);
    mime.setUrls({selectedUrl});
    QWidget* target = editorFrame ? static_cast<QWidget*>(&editor) : editor.viewport();
    const QPoint point = editorFrame ? QPoint(1, 1)
        : QPoint(target->width() / 2, target->height() / 2);
    const Qt::DropActions actions = actionKind == 0 ? Qt::CopyAction : actionKind == 1
        ? (Qt::MoveAction | Qt::CopyAction) : Qt::MoveAction;
    Qt::KeyboardModifiers modifiers = Qt::NoModifier;
    if (actionKind != 0) {
#ifdef Q_OS_MACOS
        modifiers = Qt::ControlModifier;
#else
        modifiers = Qt::ShiftModifier;
#endif
    }
    const Qt::DropAction proposed = actionKind == 0 ? Qt::CopyAction : Qt::MoveAction;
    QDragEnterEvent enter(point, actions, &mime, Qt::LeftButton, modifiers);
    QCOMPARE(enter.proposedAction(), proposed);
    QApplication::sendEvent(target, &enter);
    QDragMoveEvent move(point, actions, &mime, Qt::LeftButton, modifiers);
    QApplication::sendEvent(target, &move);
    QDropEvent drop(QPointF(point), actions, &mime, Qt::LeftButton, modifiers);
    QCOMPARE(drop.proposedAction(), proposed);
    QApplication::sendEvent(target, &drop);

    // Verify the owned source and draft even when action negotiation is RED.
    QCOMPARE(editor.toPlainText(), draft);
    QFile original(originalPath);
    QVERIFY(original.open(QIODevice::ReadOnly));
    QCOMPARE(original.readAll(), originalBytes);
    if (sourceKind == QStringLiteral("folder")) QVERIFY(QFileInfo(selectedPath).isDir());
    if (sourceKind == QStringLiteral("missing")) QVERIFY(!QFileInfo::exists(selectedPath));
    const bool copyAllowed = actionKind != 2;
    QCOMPARE(enter.isAccepted(), copyAllowed);
    QCOMPARE(move.isAccepted(), copyAllowed);
    QCOMPARE(drop.isAccepted(), copyAllowed);
    QCOMPARE(calls, copyAllowed ? 1 : 0);
    if (copyAllowed) {
        QCOMPARE(enter.dropAction(), Qt::CopyAction);
        QCOMPARE(move.dropAction(), Qt::CopyAction);
        QCOMPARE(drop.dropAction(), Qt::CopyAction);
        QCOMPARE(received, QList<QUrl>{selectedUrl});
    } else {
        QVERIFY(received.isEmpty());
    }
}

void ComposerTextEditDropTest::unhandledPasteKeepsLiteralPlainText() {
    MimeComposer editor;
    int calls = 0;
    editor.setMimeHandler([&](const QMimeData*) { ++calls; return false; });
    editor.setPlainText(QStringLiteral("Existing draft: "));
    editor.moveCursor(QTextCursor::End);
    const QString literal = QStringLiteral("**literal** [link](https://example.invalid)");
    QMimeData source;
    source.setText(literal);
    source.setHtml(QStringLiteral("<b>Formatted content must not replace plain text</b>"));
    source.setData(QStringLiteral("text/markdown"), QByteArray("Different Markdown payload"));
    editor.insertFromMimeData(&source);
    QCOMPARE(calls, 1);
    QCOMPARE(editor.toPlainText(), QStringLiteral("Existing draft: ") + literal);
}

#if defined(Q_OS_WIN)
void ComposerTextEditDropTest::ownedNativeOleFileDropCopies_data() {
    QTest::addColumn<bool>("editorFrame");
    QTest::newRow("viewport") << false;
    QTest::newRow("editor-frame") << true;
}

void ComposerTextEditDropTest::ownedNativeOleFileDropCopies() {
    if (!qEnvironmentVariableIsSet("MAICHAT_RUN_NATIVE_FILE_DROP")) QSKIP("Explicit owned native file-drop opt-in required");
    QCOMPARE(QGuiApplication::platformName(), QStringLiteral("windows"));
    QFETCH(bool, editorFrame);
    QTemporaryDir files;
    QVERIFY(files.isValid());
    const QString path = files.filePath(QStringLiteral("owned local clip.mp4"));
    const QByteArray bytes("OWNED FILE DROP INPUT; NO MEDIA DECODER IS INVOKED");
    { QFile source(path); QVERIFY(source.open(QIODevice::WriteOnly)); QCOMPARE(source.write(bytes), qint64(bytes.size())); }
    QWidget surface;
    surface.setWindowFlags(Qt::Window | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    surface.setWindowTitle(QStringLiteral("MaiChat owned native OLE file-drop acceptance"));
    auto* layout = new QHBoxLayout(&surface);
    layout->setContentsMargins(20, 20, 20, 20);
    layout->setSpacing(40);
    OwnedDragSource source(path, &surface);
    ObservedComposer editor(&surface);
    layout->addWidget(&source, 1);
    layout->addWidget(&editor, 2);
    const QString draft = QStringLiteral("Owned draft remains unchanged.");
    editor.setPlainText(draft);
    int calls = 0;
    QList<QUrl> received;
    QStringList formats;
    editor.setMimeHandler([&](const QMimeData* mime) {
        ++calls; received = mime->urls(); formats = mime->formats(); return true;
    });
    surface.resize(800, 280);
    surface.move(QGuiApplication::primaryScreen()->availableGeometry().center() - QPoint(400, 140));
    surface.show();
    QVERIFY(QTest::qWaitForWindowExposed(&surface));
    OwnedNativePointer pointer;
    pointer.window = reinterpret_cast<HWND>(surface.winId());
    QVERIFY(GetCursorPos(&pointer.original));
    const POINT start = nativePoint(surface, source, source.rect().center());
    pointer.safe = start;
    const POINT threshold = nativePoint(surface, source,
        source.rect().center() + QPoint(QApplication::startDragDistance() + 12, 0));
    const POINT destination = editorFrame ? nativePoint(surface, editor, QPoint(0, editor.height() / 2))
        : nativePoint(surface, *editor.viewport(), editor.viewport()->rect().center());
    // Guard both endpoints and every intervening point against another process/window.
    QVERIFY(pointer.owns(start));
    QVERIFY(pointer.owns(threshold));
    QVERIFY(pointer.owns(destination));
    std::atomic<bool> workerDone{false};
    std::thread input([&] {
        auto pause = [] { std::this_thread::sleep_for(std::chrono::milliseconds(140)); };
        pause();
        if (pointer.move(start)) {
            INPUT press{}; press.type = INPUT_MOUSE; press.mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
            if (SendInput(1, &press, sizeof(press)) == 1) pointer.button = true;
            else pointer.guarded = false;
            pause();
            if (pointer.guarded && pointer.move(threshold)) {
                pause();
                for (int step = 1; step <= 10 && !pointer.stop; ++step) {
                    const POINT point{threshold.x + (destination.x - threshold.x) * step / 10,
                                      threshold.y + (destination.y - threshold.y) * step / 10};
                    if (!pointer.move(point)) break;
                    pause();
                }
            }
        }
        pointer.release();
        workerDone = true;
    });
    bool timedOut = false;
    QTimer watchdog;
    watchdog.setSingleShot(true);
    connect(&watchdog, &QTimer::timeout, &surface, [&] {
        timedOut = true; pointer.stop = true; QDrag::cancel(); pointer.release();
    });
    watchdog.start(5000);
    QEventLoop wait;
    QTimer poll;
    connect(&poll, &QTimer::timeout, &wait, [&] {
        if ((workerDone && source.finished) || timedOut) wait.quit();
    });
    poll.start(25);
    wait.exec();
    pointer.stop = true;
    if (timedOut) QDrag::cancel();
    input.join();
    watchdog.stop();
    pointer.release();
    QFile original(path);
    const bool readable = original.open(QIODevice::ReadOnly);
    const bool unchanged = readable && original.readAll() == bytes;
    const QString root = qEnvironmentVariable("MAICHAT_NATIVE_FILE_DROP_EVIDENCE", QDir::tempPath());
    const QString run = QDir(root).filePath(QStringLiteral("owned-ole-%1-%2")
        .arg(QDateTime::currentMSecsSinceEpoch()).arg(editorFrame ? QStringLiteral("frame") : QStringLiteral("viewport")));
    QVERIFY(QDir().mkpath(run));
    QVERIFY(surface.grab().save(QDir(run).filePath(QStringLiteral("surface.png"))));
    const QJsonObject proof{{"platform", QGuiApplication::platformName()}, {"editorFrame", editorFrame},
        {"dpr", surface.devicePixelRatioF()}, {"source", pointJson(start)}, {"destination", pointJson(destination)},
        {"inputOwnershipGuardsPassed", bool(pointer.guarded)}, {"timedOut", timedOut},
        {"oleStarted", source.started}, {"oleFinished", source.finished}, {"returnedAction", int(source.result)},
        {"dragEnters", editor.enters}, {"proposedAction", int(editor.proposed)},
        {"acceptedEnterAction", int(editor.acceptedEnter)}, {"drops", editor.drops}, {"handlerCalls", calls},
        {"receivedUrl", received.isEmpty() ? QString() : received.first().toString()},
        {"receivedFormats", QJsonArray::fromStringList(formats)}, {"draftPreserved", editor.toPlainText() == draft},
        {"sourceBytesPreserved", unchanged}};
    QFile report(QDir(run).filePath(QStringLiteral("observations.json")));
    QVERIFY(report.open(QIODevice::WriteOnly));
    QVERIFY(report.write(QJsonDocument(proof).toJson()) > 0);
    report.close();
    qInfo().noquote() << "Owned Windows OLE evidence:" << run;
    QVERIFY(pointer.guarded);
    QVERIFY(!timedOut);
    QVERIFY(source.started && source.finished);
    QCOMPARE(editor.proposed, Qt::MoveAction);
    QCOMPARE(source.result, Qt::CopyAction);
    QCOMPARE(editor.acceptedEnter, Qt::CopyAction);
    QCOMPARE(calls, 1);
    QCOMPARE(received, QList<QUrl>{QUrl::fromLocalFile(path)});
    QCOMPARE(editor.toPlainText(), draft);
    QVERIFY(unchanged);
}
#endif

QTEST_MAIN(ComposerTextEditDropTest)
#include "ComposerTextEditDropTest.moc"
