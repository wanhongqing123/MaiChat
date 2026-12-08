#include "ui/ConversationHistoryTrigger.h"

#include <QApplication>
#include <QScrollArea>
#include <QTest>

class ConversationHistoryTriggerTest : public QObject {
    Q_OBJECT
private slots:
    void onlyUpwardIntentLoads();
    void thumbDirectionAndNoMovementAreRespected();
    void heldThumbAndPageReplacementDoNotLoad();
};

static void wheel(QScrollArea& area, int delta) {
    const QPointF point(area.viewport()->rect().center());
    QWheelEvent event(point, point, {}, QPoint(0, delta), Qt::NoButton, Qt::NoModifier,
                      Qt::NoScrollPhase, false);
    QApplication::sendEvent(area.viewport(), &event);
}

void ConversationHistoryTriggerTest::onlyUpwardIntentLoads() {
    QObject owner;
    QScrollArea area;
    int loads = 0;
    bool available = true;
    ConversationHistoryTrigger trigger(&area, &owner, [&] { return available; }, [&] { ++loads; });
    auto* bar = area.verticalScrollBar();
    bar->setRange(0, 1000); bar->setPageStep(300); bar->setValue(100);
    QTest::qWait(10);
    QCOMPARE(loads, 0); // no range/setValue/onAppear drainage
    wheel(area, -120); QTest::qWait(10); QCOMPARE(loads, 0);
    wheel(area, 120); QTRY_COMPARE(loads, 1);
    available = false; wheel(area, 120); QTest::qWait(10); QCOMPARE(loads, 1);
}

void ConversationHistoryTriggerTest::thumbDirectionAndNoMovementAreRespected() {
    QObject owner;
    QScrollArea area;
    int loads = 0;
    ConversationHistoryTrigger trigger(&area, &owner, [] { return true; }, [&] { ++loads; });
    auto* bar = area.verticalScrollBar();
    bar->setRange(0, 1000); bar->setPageStep(300);
    bar->setValue(50); bar->setSliderDown(true); bar->setSliderPosition(100); bar->setSliderDown(false);
    QTest::qWait(10); QCOMPARE(loads, 0); // downward release is still near the top
    bar->setSliderDown(true); bar->setSliderDown(false);
    QTest::qWait(10); QCOMPARE(loads, 0); // no movement is not upward intent
    bar->setValue(500); bar->setSliderDown(true); bar->setSliderPosition(100); bar->setSliderDown(false);
    QTRY_COMPARE(loads, 1);
}

void ConversationHistoryTriggerTest::heldThumbAndPageReplacementDoNotLoad() {
    QObject owner;
    QScrollArea area;
    int loads = 0;
    ConversationHistoryTrigger trigger(&area, &owner, [] { return true; }, [&] { ++loads; });
    auto* bar = area.verticalScrollBar();
    bar->setRange(0, 1000); bar->setPageStep(300); bar->setValue(500);
    bar->setSliderDown(true); bar->setSliderPosition(100);
    QTest::qWait(10); QCOMPARE(loads, 0);
    trigger.reset(); bar->setSliderDown(false);
    QTest::qWait(10); QCOMPARE(loads, 0);
    wheel(area, 120); trigger.reset();
    QTest::qWait(10); QCOMPARE(loads, 0);
}

QTEST_MAIN(ConversationHistoryTriggerTest)
#include "ConversationHistoryTriggerTest.moc"
