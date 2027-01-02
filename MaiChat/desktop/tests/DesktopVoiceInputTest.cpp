#include "voice/DesktopVoiceInput.h"
#include "voice/DesktopVoiceAudio.h"
#include "ui/ComposerTextEdit.h"
#include <QPushButton>
#include <QStandardPaths>
#include <QtTest>
#include <QtEndian>

namespace {
// Drive the actual editor with synthetic PCM only, never a real device.
class SyntheticInput final : public DesktopMicrophone {
public:
    void start(std::function<void(QByteArray)> pcm, std::function<void(QString)>) override {
        QByteArray data(DesktopVoiceAudio::bytesPerSecond, 0);
        for (int i = 0; i < data.size(); i += 2)
            qToLittleEndian<qint16>((i % 80 - 40) * 450, data.data() + i);
        pcm(data);
    }
    void stop() override {}
};
}

class DesktopVoiceInputTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void composer() {
        ComposerTextEdit editor;
        QPushButton command(&editor), send(&editor);
        command.setFixedSize(30,30);
        send.setFixedSize(36,36);
        editor.setLeadingAction(&command);
        editor.setCornerAction(&send);
        QString room = "studio/one", notice, file;
        int sends = 0, duration = 0;
        QByteArray encoded;
        DesktopSpeech::Reply reply;
        DesktopVoiceInput::Actions actions;
        actions.scope = [&] { return room; };
        actions.microphone = [] { return std::make_unique<SyntheticInput>(); };
        actions.recognize = [&](QByteArray, DesktopSpeech::Cancel, DesktopSpeech::Reply cb) { reply = std::move(cb); };
        actions.notice = [&](QString text) { notice = text; };
        actions.send = [&](QString path, int seconds) {
            ++sends;
            file = path;
            QFile f(path);
            if (f.open(QIODevice::ReadOnly)) encoded = f.readAll();
            duration = seconds;
            return QString();
        };
        DesktopVoiceInput bar(&editor,&command,&send,actions);
        editor.resize(640,150);
        editor.setPlainText("AB");
        auto cursor = editor.textCursor();
        cursor.setPosition(1);
        editor.setTextCursor(cursor);
        editor.show();
        QVERIFY(QTest::qWaitForWindowExposed(&editor));
        auto* mic = editor.findChild<QPushButton*>("voiceInputButton");
        auto* voice = bar.findChild<QPushButton*>("voiceSend");
        auto* text = bar.findChild<QPushButton*>("voiceToText");
        QVERIFY(mic && voice && text);
        QVERIFY(mic->x() > command.geometry().right());
        mic->click();
        QTRY_VERIFY(voice->isVisible() && voice->isEnabled());
        const auto dir = qEnvironmentVariable("MAICHAT_VOICE_SHOT");
        if (!dir.isEmpty()) QVERIFY(editor.grab().save(dir + "/record.png"));
        editor.resize(400,150);
        QCoreApplication::processEvents();
        QVERIFY(bar.geometry().right() < editor.width());
        QVERIFY(voice->geometry().right() < bar.width());
        if (!dir.isEmpty()) QVERIFY(editor.grab().save(dir + "/narrow.png"));
        text->click();
        QVERIFY(reply);
        reply({}, "offline");
        QCOMPARE(notice, "offline");
        QVERIFY(text->isVisible() && text->isEnabled());
        text->click();
        reply("中", {});
        QCOMPARE(editor.toPlainText(), "A中B");
        QVERIFY(!bar.active() && !editor.isReadOnly() && mic->x() > command.geometry().right());
        mic->click();
        QTRY_VERIFY(text->isEnabled());
        text->click();
        room = "studio/two";
        reply("late", {});
        QVERIFY(!bar.active());
        QCOMPARE(editor.toPlainText(), "A中B");
        mic->click();
        QTest::keyClick(&editor, Qt::Key_Escape);
        QVERIFY(!bar.active());
        QCOMPARE(sends, 0);
        mic->click();
        QTRY_VERIFY(voice->isEnabled());
        voice->click();
        QTRY_COMPARE(sends, 1);
        QCOMPARE(duration, 1);
        QCOMPARE(encoded.mid(4,4), "ftyp");
        QVERIFY(encoded.contains("moov") && encoded.contains("mdat"));
        if (!dir.isEmpty()) {
            QFile out(dir + "/voice.m4a");
            QVERIFY(out.open(QIODevice::WriteOnly));
            QCOMPARE(out.write(encoded), encoded.size());
        }
        QTRY_VERIFY(!QFile::exists(file));
        QCOMPARE(editor.toPlainText(), "A中B");
    }

    void connectorDictation() {
        ComposerTextEdit editor;
        QPushButton command(&editor), send(&editor), stop(&editor);
        command.setFixedSize(36,36);
        editor.setLeadingAction(&command);
        editor.setCornerAction(&send);
        stop.hide();
        DesktopSpeech::Reply reply;
        DesktopVoiceInput::Actions actions;
        actions.scope = [] { return QString("owner"); };
        actions.microphone = [] { return std::make_unique<SyntheticInput>(); };
        actions.recognize = [&](QByteArray, DesktopSpeech::Cancel, DesktopSpeech::Reply cb) { reply = std::move(cb); };
        actions.notice = [](QString) { QFAIL("Unexpected voice error"); };
        DesktopVoiceInput bar(&editor,&command,&send,actions);
        bar.setDictationTarget("local", &stop);
        editor.resize(500,150);
        editor.setPlainText("AB");
        auto cursor = editor.textCursor();
        cursor.setPosition(1);
        editor.setTextCursor(cursor);
        editor.show();
        QVERIFY(QTest::qWaitForWindowExposed(&editor));
        auto* mic = editor.findChild<QPushButton*>("voiceInputButton");
        auto* text = bar.findChild<QPushButton*>("voiceToText");
        QVERIFY(mic && text && mic->isVisible());
        QCOMPARE(mic->geometry().center().y(), command.geometry().center().y());
        mic->click();
        QTRY_VERIFY(text->isEnabled() && text->isVisible());
        QVERIFY(!bar.findChild<QPushButton*>("voiceSend")->isVisible());
        QVERIFY(!send.isVisible() && !command.isVisible());
        const auto dir = qEnvironmentVariable("MAICHAT_VOICE_SHOT");
        if (!dir.isEmpty()) QVERIFY(editor.grab().save(dir + "/connector-record.png"));
        text->click();
        QVERIFY(reply);
        reply("中", {});
        QCOMPARE(editor.toPlainText(), QString("A中B"));
        QVERIFY(mic->isVisible() && send.isVisible());
        command.hide(); // Google has no slash command button.
        mic->click();
        QTRY_VERIFY(text->isEnabled());
        text->click();
        bar.setDictationTarget("remote", &stop);
        reply("late", {});
        QCOMPARE(editor.toPlainText(), QString("A中B"));
        QVERIFY(!bar.active() && !command.isVisible());
        mic->click();
        QTest::keyClick(&editor, Qt::Key_Escape);
        QVERIFY(!bar.active() && !editor.isReadOnly());
        bar.setDictationTarget({}, &stop);
        QVERIFY(!mic->isVisible());
    }

    void longSpeech() {
        const auto token = std::make_shared<std::atomic_bool>(false);
        const QByteArray pcm(61 * DesktopVoiceAudio::bytesPerSecond, 0);
        int calls = 0;
        auto result = DesktopSpeech::recognize(pcm, token, [&](QByteArray) {
            if (++calls == 1) return DesktopSpeech::Result{"partial", {}};
            return DesktopSpeech::Result{{}, "offline"};
        });
        QCOMPARE(calls, 2);
        QVERIFY(result.text.isEmpty());
        QCOMPARE(result.error, "offline");
        token->store(true);
        DesktopSpeech::recognize(pcm, token, [&](QByteArray) { ++calls; return DesktopSpeech::Result{}; });
        QCOMPARE(calls, 2);
    }
};
QTEST_MAIN(DesktopVoiceInputTest)
#include "DesktopVoiceInputTest.moc"
