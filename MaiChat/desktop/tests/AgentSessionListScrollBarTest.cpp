// Verify the production creation-center sidebar with owned in-memory sessions.
// No provider, account database, clipboard or desktop capture participates.
#include <QApplication>
#include <QDir>
#include <QImage>
#include <QJsonArray>
#include <QListWidget>
#include <QPushButton>
#include <QScrollBar>
#include <QSignalSpy>
#include <QStyleOptionSlider>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QWheelEvent>
#include <QtTest>

#include "agent/AgentController.h"
#include "agent/AgentSessionList.h"
#include "ui/UiZoom.h"

namespace {
class IdleModel final : public MaiModelClient {
public:
    MaiWireApi wireApi() const override { return MaiWireApi::Responses; }
    MaiError stream(const MaiModelRequest&, const MaiStreamSink&, const std::atomic<bool>&) override {
        return {MaiErrorCode::Internal, "The sidebar fixture must not invoke a model."};
    }
};

struct OwnedSidebar {
    QTemporaryDir workspace;
    AgentController controller{std::make_unique<IdleModel>(), QString()};
    AgentSessionList sidebar{controller};

    void populate() {
        for (int index = 0; index < 3; ++index)
            controller.createSession(workspace.path(), QStringLiteral("Owned local task %1").arg(index + 1));
        const QJsonObject device{{QStringLiteral("device_slot"), QStringLiteral("ios_phone")},
                                 {QStringLiteral("device_id"), QStringLiteral("owned-phone")},
                                 {QStringLiteral("device_name"), QStringLiteral("iPhone fixture")},
                                 {QStringLiteral("online"), true}};
        sidebar.setRemoteDevices(QJsonArray{device});
        QJsonArray sessions;
        for (int index = 0; index < 22; ++index) {
            auto session = device;
            session.insert(QStringLiteral("id"), QStringLiteral("owned_remote_%1").arg(index));
            session.insert(QStringLiteral("title"), QStringLiteral("Owned phone conversation %1").arg(index + 1));
            sessions.append(session);
        }
        sidebar.setRemoteSessions(sessions);
    }
};

QStyleOptionSlider scrollOption(QScrollBar* bar) {
    QStyleOptionSlider option;
    option.initFrom(bar);
    option.orientation = bar->orientation();
    option.minimum = bar->minimum();
    option.maximum = bar->maximum();
    option.sliderPosition = bar->sliderPosition();
    option.sliderValue = bar->value();
    option.pageStep = bar->pageStep();
    option.singleStep = bar->singleStep();
    return option;
}

QRect subcontrol(QScrollBar* bar, QStyle::SubControl control) {
    const auto option = scrollOption(bar);
    return bar->style()->subControlRect(QStyle::CC_ScrollBar, &option, control, bar);
}

QColor renderedColor(QScrollBar* bar, const QPoint& logicalPoint) {
    const auto image = bar->grab().toImage();
    return image.pixelColor((QPointF(logicalPoint) * image.devicePixelRatio()).toPoint());
}

bool capture(AgentSessionList& sidebar, const QString& name) {
    const auto directory = qEnvironmentVariable("MAICHAT_SIDEBAR_CAPTURE_DIR");
    if (directory.isEmpty()) return true;
    return QDir().mkpath(directory) && sidebar.grab().save(QDir(directory).filePath(name + QStringLiteral(".png")));
}
}  // namespace

class AgentSessionListScrollBarTest final : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        // This standalone sidebar test has no MainWindow to register the shared icon resources.
        Q_INIT_RESOURCE(resources);
    }

    void remoteConnectorIconsFollowDeviceAvailability() {
        AgentSessionList sidebar;
        sidebar.setConnectorReady(true);
        sidebar.resize(360, 532);
        sidebar.show();
        sidebar.setCodexSessions({{"local", "本地项目", "model"}});
        const QJsonObject pc{{"device_slot", "windows"}, {"device_id", "pc"},
                             {"device_name", "WIN-TEST"}, {"online", true}};
        const QJsonObject mac{{"device_slot", "mac"}, {"device_id", "mac"},
                              {"device_name", "MacBook"}, {"online", false}};
        QJsonArray sessions;
        const auto append = [&](QJsonObject device, const QString& id, const QString& title, int unread) {
            device["id"] = id;
            device["title"] = title;
            device["unread_count"] = unread;
            sessions.append(device);
        };
        append(pc, "hcx_1", "player-trial", 4);
        append(pc, "hcx_2", "桌面端播放器", 0);
        append(pc, "hcx_3", "player-pcwebtest-customer-issue-regression", 105);
        append(pc, "hcx_4", "player-codeclean", 0);
        append(pc, "hcx_5", "播放器崩溃排查", 1);
        append(pc, "hcx_6", "desktop-flutter", 0);
        append(mac, "hcx_1", "player-trial", 2);
        sidebar.setRemoteDevices({pc, mac});
        sidebar.setRemoteSessions(sessions);
        sidebar.setCurrentRemote(sessions.at(1).toObject());
        auto* list = sidebar.findChild<QListWidget*>("agentSessionEntries");
        QVERIFY(list);
        QVERIFY(QTest::qWaitForWindowExposed(&sidebar));
        QVERIFY(capture(sidebar, QStringLiteral("connector-remote")));
        QCOMPARE(list->count(), 11);
        QCOMPARE(list->currentRow(), 4);
        // Icon shape distinguishes local and remote conversations without changing routing or titles.
        const auto* local = list->item(1);
        QCOMPARE(local->text(), QStringLiteral("本地项目"));
        QVERIFY(!local->data(Qt::UserRole + 1).toBool());
        QCOMPARE(local->toolTip(), QStringLiteral("model"));
        QVERIFY(!local->icon().isNull());
        QVERIFY(local->icon().pixmap(24).toImage() != list->item(3)->icon().pixmap(24).toImage());
        const auto* selected = list->item(4);
        QVERIFY(!selected->icon().isNull());
        // The selected laptop is filled. Its frame stays transparent inside at rest.
        const auto bubble = [&](QIcon::Mode mode) {
            return selected->icon().pixmap(QSize(20, 20), 1.0, mode).toImage();
        };
        const auto idle = bubble(QIcon::Normal);
        const auto active = bubble(QIcon::Selected);
        const auto muted = bubble(QIcon::Disabled);
        QVERIFY(!idle.isNull() && !active.isNull() && !muted.isNull());
        QCOMPARE(idle.pixelColor(10, 10).alpha(), 0);
        QCOMPARE(muted.pixelColor(10, 10).alpha(), 0);
        QCOMPARE(active.pixelColor(10, 10).alpha(), 255);
        QCOMPARE(active.pixelColor(0, 0).alpha(), 0);
        // The source changes the silhouette, never the navigation tint.
        for (const auto* item : {local, selected}) {
            for (auto mode : {QIcon::Normal, QIcon::Selected, QIcon::Disabled}) {
                const auto image = item->icon().pixmap(QSize(24, 24), 1.0, mode).toImage();
                const QColor expected(mode == QIcon::Disabled ? "#b4b4b4" :
                                      mode == QIcon::Selected ? "#0984e3" : "#737373");
                const auto sample = image.pixelColor(12, mode == QIcon::Selected ? 6 : 3);
                QVERIFY(sample.alpha() > 230);
                QVERIFY(qAbs(sample.red() - expected.red()) <= 1);
                QVERIFY(qAbs(sample.green() - expected.green()) <= 1);
                QVERIFY(qAbs(sample.blue() - expected.blue()) <= 1);
            }
        }
        QCOMPARE(selected->text(), QStringLiteral("桌面端播放器"));
        QVERIFY(list->item(5)->toolTip().contains(list->item(5)->text()));
        QCOMPARE(list->item(5)->data(Qt::UserRole + 2).toJsonObject()["unread_count"].toInt(), 105);
        const auto* offline = list->item(10);
        QVERIFY(!offline->icon().isNull());
        QVERIFY(offline->data(Qt::UserRole + 12).toBool());
        QVERIFY(offline->data(Qt::AccessibleDescriptionRole).toString().contains(QStringLiteral("离线")));

        // The icon shares the row's click target, including when two devices use the same thread ID.
        QSignalSpy opened(&sidebar, &AgentSessionList::remoteSelected);
        const QRect row = list->visualItemRect(list->item(3));
        QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier,
                          QPoint(row.left() + UiZoom::s(48), row.center().y()));
        QCOMPARE(opened.size(), 1);
        QCOMPARE(opened.first().first().toJsonObject(), sessions.first().toObject());

        // The ellipsis next to 99+ must still act on the original, unelided title.
        QSignalSpy renamed(&sidebar, &AgentSessionList::connectorRenameRequested);
        QTimer::singleShot(30, &sidebar, [] {
            for (auto* popup : QApplication::topLevelWidgets()) {
                if (!popup->isVisible() || popup->objectName() != "messageActionPopup") continue;
                if (auto* action = popup->findChild<QToolButton*>("messageActionPopupItem"))
                    action->click();
                else
                    popup->close();
                return;
            }
        });
        const QRect longRow = list->visualItemRect(list->item(5));
        QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier,
                          QPoint(longRow.right() - UiZoom::s(25), longRow.center().y()));
        QCOMPARE(renamed.size(), 1);
        QCOMPARE(renamed.first().at(1).toJsonObject(), sessions.at(2).toObject());
        QCOMPARE(opened.size(), 1);

        // A presence refresh restores actions without replacing the local task indicator.
        QJsonObject reconnected = sessions.last().toObject();
        reconnected["online"] = true;
        sessions.replace(sessions.size() - 1, reconnected);
        const QIcon running = sidebar.style()->standardIcon(QStyle::SP_MediaPlay);
        sidebar.setCodexSessions({{"local", "本地项目", "model"}}, false, {{"local", {running, "正在执行"}}});
        sidebar.setRemoteSessions(sessions);
        QVERIFY(!list->item(10)->data(Qt::UserRole + 12).toBool());
        QVERIFY(list->item(10)->data(Qt::AccessibleDescriptionRole).toString().contains(QStringLiteral("在线")));
        QCOMPARE(list->item(1)->icon().cacheKey(), running.cacheKey());
        QCOMPARE(list->item(1)->data(Qt::AccessibleDescriptionRole).toString(), QStringLiteral("正在执行"));
        QVERIFY(capture(sidebar, QStringLiteral("connector-reconnected")));

        // Once a task indicator clears, the selected local row returns to the filled conversation icon.
        sidebar.setCodexSessions({{"local", "本地项目", "model"}, {"other", "播放器调试", "model"},
                                  {"web", "desktop-flutter", "model"}, {"docs", "使用说明", "model"}});
        sidebar.resize(360, 658);
        sidebar.setCurrentCodex("local");
        QCoreApplication::processEvents();
        QCOMPARE(list->currentRow(), 1);
        QCOMPARE(list->item(1)->icon().cacheKey(), list->item(2)->icon().cacheKey());
        QVERIFY(list->item(1)->icon().cacheKey() != list->item(6)->icon().cacheKey());
        QVERIFY(list->item(1)->data(Qt::AccessibleDescriptionRole).toString() != QStringLiteral("正在执行"));
        // Check the delegate, too. A selected local bubble must paint the same filled center.
        const QRect current = list->visualItemRect(list->item(1));
        const auto rowImage = list->viewport()->grab(current).toImage();
        const QPoint center(UiZoom::s(49), current.height() / 2);
        QCOMPARE(rowImage.pixelColor((QPointF(center) * rowImage.devicePixelRatio()).toPoint()),
                 active.pixelColor(10, 10));
        QVERIFY(capture(sidebar, QStringLiteral("connector-local")));
        QSignalSpy localOpened(&sidebar, &AgentSessionList::codexSelected);
        const QRect other = list->visualItemRect(list->item(2));
        QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier,
                          QPoint(other.left() + UiZoom::s(48), other.center().y()));
        QCOMPARE(localOpened.size(), 1);
        QCOMPARE(localOpened.first().first().toString(), QStringLiteral("other"));
        QCOMPARE(opened.size(), 1);
    }

    void creatorDistinguishesLocalAndRemoteSessions() {
        OwnedSidebar fixture;
        auto& sidebar = fixture.sidebar;
        sidebar.resize(360, 658);
        sidebar.show();
        for (const auto& title : {"我的项目", "桌面播放器", "每日构建", "周报整理"})
            fixture.controller.createSession(fixture.workspace.path(), QString::fromUtf8(title));
        const QJsonObject phone{{"device_slot","ios_phone"},{"device_id","phone"},
                                {"device_name","iPhone 14 Pro Max"},{"online",true}};
        const QJsonObject mac{{"device_slot","mac"},{"device_id","mac"},
                              {"device_name","MacBook"},{"online",true}};
        QJsonArray sessions;
        for (const auto& device : {phone, mac}) {
            for (const auto& title : {"我的项目", "相册整理", "桌面播放器"}) {
                auto session = device;
                session["id"] = QString::number(sessions.size());
                session["title"] = QString::fromUtf8(title);
                sessions.append(session);
            }
        }
        sidebar.setRemoteDevices({phone,mac});
        sidebar.setRemoteSessions(sessions);
        auto* list = sidebar.findChild<QListWidget*>("agentSessionEntries");
        QVERIFY(list && QTest::qWaitForWindowExposed(&sidebar));
        QCOMPARE(list->count(), 13);
        QSignalSpy local(&sidebar, &AgentSessionList::selected);
        QSignalSpy remote(&sidebar, &AgentSessionList::remoteSelected);
        const auto click = [&](int index) {
            const auto rect = list->visualItemRect(list->item(index));
            QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier,
                              QPoint(rect.left()+UiZoom::s(49), rect.center().y()));
        };
        click(1);
        QCOMPARE(local.size(), 1);
        QVERIFY(capture(sidebar, "creator-local"));
        click(6);
        QCOMPARE(local.size(), 1);
        QCOMPARE(remote.size(), 1);
        QCOMPARE(remote.first().first().toJsonObject(), sessions.first().toObject());
        QVERIFY(capture(sidebar, "creator-remote"));
        const auto here = list->item(1)->icon();
        const auto away = list->item(6)->icon();
        QVERIFY(!here.isNull() && !away.isNull());
        const auto computer = list->item(10)->icon();
        QVERIFY(!computer.isNull());
        QVERIFY(away.pixmap(24).toImage() != computer.pixmap(24).toImage());
        QVERIFY(here.pixmap(24).toImage() != computer.pixmap(24).toImage());
        for (auto mode : {QIcon::Normal, QIcon::Selected})
            QVERIFY(here.pixmap(24, mode).toImage() != away.pixmap(24, mode).toImage());
    }

    void selectionKeepsCatalogOrder_data() {
        QTest::addColumn<bool>("connector");
        QTest::newRow("creator") << false;
        QTest::newRow("connector") << true;
    }

    void selectionKeepsCatalogOrder() {
        QFETCH(bool, connector);
        AgentSessionList sidebar;
        if (connector) sidebar.setConnectorReady(true);
        sidebar.resize(340, 480);
        sidebar.show();
        std::vector<MaiConversationSessionInfo> rows{{"a", "First", "model"}, {"b", "Second", "model"}};
        sidebar.setCodexSessions(rows);
        const QJsonObject device{{"device_slot", "windows"}, {"device_id", "pc"}, {"online", true}};
        const QJsonObject other{{"device_slot", "mac"}, {"device_id", "mac"}, {"online", false}};
        auto first = device, second = device;
        first["id"] = "a";
        first["title"] = "Remote first";
        second["id"] = "b";
        second["title"] = "Remote second";
        second["unread_count"] = 3;
        sidebar.setRemoteDevices({device, other});
        sidebar.setRemoteSessions({first, second});
        auto* list = sidebar.findChild<QListWidget*>("agentSessionEntries");
        QVERIFY(list);
        QVERIFY(QTest::qWaitForWindowExposed(&sidebar));
        connect(&sidebar, &AgentSessionList::codexSelected, &sidebar, &AgentSessionList::setCurrentCodex);
        connect(&sidebar, &AgentSessionList::remoteSelected, &sidebar, &AgentSessionList::setCurrentRemote);
        const auto click = [&](int row) {
            QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier,
                              list->visualItemRect(list->item(row)).center());
        };
        QVERIFY(!list->item(1)->icon().isNull());
        QVERIFY(!list->item(4)->icon().isNull());
        QVERIFY(list->item(1)->icon().cacheKey() != list->item(4)->icon().cacheKey());
        click(2);
        QCOMPARE(list->currentRow(), 2);
        // A focus/receipt refresh may list the selected thread first.
        rows[1].title = "Second renamed";
        rows[1].updatedMillis = 3000;
        sidebar.setCodexSessions({rows[1], rows[0]});
        QCOMPARE(list->item(2)->text(), QStringLiteral("Second renamed"));
        QCOMPARE(list->currentRow(), 2);
        click(5);
        second["unread_count"] = 0;
        second["title"] = "Read";
        sidebar.setRemoteSessions({second, first});
        sidebar.setRemoteDevices({other, device});
        QCOMPARE(list->item(3)->data(Qt::UserRole + 9).toJsonObject()["device_id"].toString(), QStringLiteral("pc"));
        QCOMPARE(list->item(5)->text(), QStringLiteral("Read"));
        QCOMPARE(list->item(5)->data(Qt::UserRole + 2).toJsonObject()["unread_count"].toInt(-1), 0);
        QCOMPARE(list->currentRow(), 5);
        QVERIFY(capture(sidebar, connector ? "connector-selection" : "creator-selection"));

        // New entries retain their catalog slots. Deleted entries must not reappear.
        sidebar.setCodexSessions({{"new", "New", "model"}, rows[1], rows[0], {"page", "Older", "model"}});
        QCOMPARE(list->item(1)->text(), QStringLiteral("New"));
        QCOMPARE(list->item(2)->text(), QStringLiteral("First"));
        QCOMPARE(list->item(4)->text(), QStringLiteral("Older"));
        sidebar.setRemoteSessions({first});
        QCOMPARE(list->selectedItems().size(), 0);
        sidebar.setRemoteSessions({});
        sidebar.setRemoteDevices({});
        sidebar.setRemoteDevices({other, device});
        QCOMPARE(list->item(5)->data(Qt::UserRole + 9).toJsonObject()["device_id"].toString(), QStringLiteral("mac"));
    }

    void selectingVisibleThreadDoesNotResetScrolledList() {
        AgentSessionList sidebar;
        sidebar.setConnectorReady(true);
        sidebar.resize(310, 350);
        std::vector<MaiConversationSessionInfo> rows;
        for (int n = 0; n < 40; ++n)
            rows.push_back({std::to_string(n), "Item " + std::to_string(n), "model"});
        sidebar.setCodexSessions(rows);
        sidebar.show();
        QVERIFY(QTest::qWaitForWindowExposed(&sidebar));
        auto* list = sidebar.findChild<QListWidget*>("agentSessionEntries");
        QVERIFY(list);
        // Cocoa scrolls by pixel, other styles can scroll by row. Place the
        // target in view without assuming either unit, then test scroll stability.
        list->scrollToItem(list->item(17), QAbstractItemView::PositionAtCenter);
        const int scroll = list->verticalScrollBar()->value();
        QVERIFY(scroll > 0);
        const auto rect = list->visualItemRect(list->item(17));
        QVERIFY(list->viewport()->rect().contains(rect.center()));
        connect(&sidebar, &AgentSessionList::codexSelected, &sidebar, &AgentSessionList::setCurrentCodex);
        QPersistentModelIndex before(list->model()->index(17, 0));
        QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier, rect.center());
        QCoreApplication::processEvents();
        QVERIFY(before.isValid()); // Selecting a thread must not rebuild its list.
        rows[16].title = "Updated title";
        sidebar.setCodexSessions(rows);
        QCoreApplication::processEvents();
        QCOMPARE(list->currentRow(), 17);
        QCOMPARE(list->verticalScrollBar()->value(), scroll);
        QCOMPARE(list->visualItemRect(list->item(17)), rect);
    }

    void codexCatalogUsesAnIndependentSourceIdentity() {
        OwnedSidebar fixture;
        fixture.sidebar.resize(340, 700);
        fixture.sidebar.show();
        fixture.sidebar.setCodexSessions({{"original-thread", "Owned Codex thread", "owned-model"}});
        auto* entries = fixture.sidebar.findChild<QListWidget*>(QStringLiteral("agentSessionEntries"));
        QVERIFY(!fixture.sidebar.findChild<QPushButton*>(QStringLiteral("agentCodexCreateSessionButton")));
        auto* create = fixture.sidebar.findChild<QPushButton*>(QStringLiteral("agentLocalCreateSessionButton"));
        QVERIFY(entries && create);
        QSignalSpy local(&fixture.sidebar, &AgentSessionList::selected);
        QSignalSpy codex(&fixture.sidebar, &AgentSessionList::codexSelected);
        QSignalSpy createRequests(&fixture.sidebar, &AgentSessionList::newSessionRequested);
        create->click();
        QCOMPARE(createRequests.size(), 1);
        const auto clickCodex = [&] {
            for (int row = 0; row < entries->count(); ++row) {
                auto* item = entries->item(row);
                if (item->data(Qt::UserRole + 10).toString() != QStringLiteral("original-thread")) continue;
                entries->scrollToItem(item);
                QTest::mouseClick(entries->viewport(), Qt::LeftButton, Qt::NoModifier,
                                  entries->visualItemRect(item).center());
                return true;
            }
            return false;
        };
        QVERIFY(clickCodex());
        QCOMPARE(codex.size(), 1);
        QCOMPARE(codex.front().front().toString(), QStringLiteral("original-thread"));
        QCOMPARE(local.size(), 0);
        fixture.sidebar.setCurrentCodex(QStringLiteral("original-thread"));
        fixture.sidebar.refresh();
        QVERIFY(clickCodex());
        QCOMPARE(codex.size(), 1); // Refresh must not reopen or change the source.
        fixture.sidebar.setCurrent(QStringLiteral("original-thread"));
        QVERIFY(clickCodex());
        QCOMPARE(codex.size(), 2); // Equal local/backend IDs do not share selection.
        QCOMPARE(local.size(), 0);
    }
    void themedScrollbarKeepsNativeScrolling_data() {
        QTest::addColumn<int>("width");
        QTest::addColumn<int>("height");
        QTest::addColumn<qreal>("zoom");
        QTest::newRow("long-list") << 300 << 700 << qreal(1);
        QTest::newRow("narrow-list") << 230 << 360 << qreal(1);
        QTest::newRow("zoomed-list") << 360 << 650 << qreal(1.5);
    }

    void themedScrollbarKeepsNativeScrolling() {
        QFETCH(int, width);
        QFETCH(int, height);
        QFETCH(qreal, zoom);
        const auto previousZoom = UiZoom::factor();
        struct RestoreZoom {
            qreal value;
            ~RestoreZoom() { UiZoom::setFactor(value); }
        } restore{previousZoom};
        UiZoom::setFactor(zoom);
        QScrollBar peer(Qt::Vertical);
        peer.resize(30, 240);
        peer.setRange(0, 100);
        peer.show();
        QVERIFY(QTest::qWaitForWindowExposed(&peer));
        const QRect peerAddLine = subcontrol(&peer, QStyle::SC_ScrollBarAddLine);
        const QRect peerSubLine = subcontrol(&peer, QStyle::SC_ScrollBarSubLine);
        const int peerExtent = peer.style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, &peer);
        OwnedSidebar fixture;
        QVERIFY(fixture.workspace.isValid());
        fixture.populate();
        fixture.sidebar.resize(width, height);
        fixture.sidebar.show();
        QVERIFY(QTest::qWaitForWindowExposed(&fixture.sidebar));
        auto* list = fixture.sidebar.findChild<QListWidget*>();
        QVERIFY(list);
        auto* bar = list->verticalScrollBar();
        QTRY_VERIFY(bar->isVisible() && bar->maximum() > 0);
        // Deliver movement via the test window. Moving the system cursor can
        // miss enter events on Cocoa and at fractional desktop scale factors.
        const auto moveTo = [&](QWidget* target, QPoint point) {
            QTest::mouseMove(fixture.sidebar.windowHandle(), target->mapTo(&fixture.sidebar, point));
        };
        moveTo(list->viewport(), list->viewport()->rect().center());
        QCoreApplication::processEvents();
        qInfo() << "[owned-sidebar]" << QTest::currentDataTag() << "width" << bar->width()
                << "add-line" << subcontrol(bar, QStyle::SC_ScrollBarAddLine)
                << "sub-line" << subcontrol(bar, QStyle::SC_ScrollBarSubLine)
                << "range" << bar->maximum();
        QVERIFY(capture(fixture.sidebar, QString::fromLatin1(QTest::currentDataTag())));
        QCOMPARE(bar->width(), UiZoom::s(8));
        QVERIFY(subcontrol(bar, QStyle::SC_ScrollBarAddLine).isEmpty());
        QVERIFY(subcontrol(bar, QStyle::SC_ScrollBarSubLine).isEmpty());
        const QRect handle = subcontrol(bar, QStyle::SC_ScrollBarSlider);
        QVERIFY(handle.height() >= UiZoom::s(24));
        QCOMPARE(renderedColor(bar, handle.center()), QColor(QStringLiteral("#dedede")));
        // Rounded thumb corners expose the transparent track rather than a square block.
        QVERIFY(renderedColor(bar, handle.topLeft()) != QColor(QStringLiteral("#dedede")));
        const QPoint track(bar->width() / 2, handle.bottom() + UiZoom::s(12));
        QCOMPARE(renderedColor(bar, track).alpha(), 0);
        moveTo(bar, handle.center());
        QTRY_COMPARE(renderedColor(bar, handle.center()), QColor(QStringLiteral("#b3b3b3")));
        QVERIFY(capture(fixture.sidebar, QString::fromLatin1(QTest::currentDataTag()) + QStringLiteral("-hover")));

        auto* create = fixture.sidebar.findChild<QPushButton*>(QStringLiteral("agentLocalCreateSessionButton"));
        QVERIFY(create && create->isVisible());
        QVERIFY(list->visualItemRect(list->item(0)).contains(create->geometry()));
        QVERIFY(list->viewport()->rect().contains(create->geometry()));
        QSignalSpy local(&fixture.sidebar, &AgentSessionList::newSessionRequested);
        QSignalSpy remote(&fixture.sidebar, &AgentSessionList::remoteCreateRequested);
        QTest::mouseClick(create, Qt::LeftButton);
        QCOMPARE(local.count(), 1);
        const auto phoneHeader = list->visualItemRect(list->item(4));
        QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier,
                          QPoint(create->geometry().center().x(), phoneHeader.center().y()));
        QCOMPARE(remote.count(), 1);
        QCOMPARE(list->count(), 27);

        // Transparent page regions still keep native click-to-page behavior.
        QTest::mouseClick(bar, Qt::LeftButton, Qt::NoModifier, track);
        QTRY_VERIFY(bar->value() > 0);
        bar->setValue(0);
        const QPoint point = list->viewport()->rect().center();
        QWheelEvent wheel(QPointF(point), QPointF(list->viewport()->mapToGlobal(point)),
                          QPoint(), QPoint(0, -120), Qt::NoButton, Qt::NoModifier,
                          Qt::NoScrollPhase, false);
        QApplication::sendEvent(list->viewport(), &wheel);
        QTRY_VERIFY(bar->value() > 0);
        bar->setValue(bar->maximum());
        QTRY_VERIFY(!create->isVisible());
        const auto last = list->visualItemRect(list->item(list->count() - 1));
        QVERIFY(list->viewport()->rect().intersects(last));
        bar->setValue(0);
        QTRY_VERIFY(create->isVisible());
        QVERIFY(list->visualItemRect(list->item(0)).contains(create->geometry()));

        // The sidebar stylesheet must not change unrelated application scrollbars.
        QCOMPARE(subcontrol(&peer, QStyle::SC_ScrollBarAddLine), peerAddLine);
        QCOMPARE(subcontrol(&peer, QStyle::SC_ScrollBarSubLine), peerSubLine);
        QCOMPARE(peer.style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, &peer), peerExtent);
    }
};

QTEST_MAIN(AgentSessionListScrollBarTest)
#include "AgentSessionListScrollBarTest.moc"
