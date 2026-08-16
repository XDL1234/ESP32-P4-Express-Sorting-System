#include "../llmreplygenerator.h"

#include <QSet>
#include <QTest>

class LlmReplyGeneratorTests : public QObject
{
    Q_OBJECT

private slots:
    void reportsNoResultWhenDisconnected();
    void reportsNoResultWhenConnectedWithoutData();
    void fillsRealSnapshotValues();
    void describesTiedLeaders();
    void cyclesAcrossAllTemplates();
    void allTemplatesAreExpandedAndUseRealMetrics();
};

void LlmReplyGeneratorTests::reportsNoResultWhenDisconnected()
{
    LlmReplySnapshot snapshot;
    snapshot.total = 50;
    snapshot.jtCount = 18;
    snapshot.ydCount = 14;
    snapshot.ztCount = 18;
    snapshot.averageConfidence = 96;

    QCOMPARE(LlmReplyGenerator::generate(snapshot, 0), QStringLiteral("当前无分拣结果。"));
}

void LlmReplyGeneratorTests::reportsNoResultWhenConnectedWithoutData()
{
    LlmReplySnapshot snapshot;
    snapshot.connected = true;

    QCOMPARE(LlmReplyGenerator::generate(snapshot, 2), QStringLiteral("当前无分拣结果。"));
}

void LlmReplyGeneratorTests::fillsRealSnapshotValues()
{
    const LlmReplySnapshot snapshot{true, 12, 3, 7, 2, 91};
    const QString reply = LlmReplyGenerator::generate(snapshot, 0);

    QVERIFY(reply.contains(QStringLiteral("12 件")));
    QVERIFY(reply.contains(QStringLiteral("韵达数量最多，共 7 件")));
    QVERIFY(reply.contains(QStringLiteral("极兔 3 件、韵达 7 件、中通 2 件")));
    QVERIFY(reply.contains(QStringLiteral("平均识别置信度为 91%")));
    QVERIFY(!reply.contains(QStringLiteral("正确率")));
}

void LlmReplyGeneratorTests::describesTiedLeaders()
{
    const LlmReplySnapshot snapshot{true, 10, 4, 2, 4, 88};
    const QString reply = LlmReplyGenerator::generate(snapshot, 1);

    QVERIFY(reply.contains(QStringLiteral("极兔和中通并列最多，均为 4 件")));
}

void LlmReplyGeneratorTests::cyclesAcrossAllTemplates()
{
    const LlmReplySnapshot snapshot{true, 9, 3, 3, 3, 90};
    QStringList replies;
    for (int index = 0; index < LlmReplyGenerator::templateCount(); ++index) {
        replies.append(LlmReplyGenerator::generate(snapshot, index));
    }

    const QSet<QString> uniqueReplies(replies.begin(), replies.end());
    QCOMPARE(uniqueReplies.size(), LlmReplyGenerator::templateCount());
    QCOMPARE(LlmReplyGenerator::generate(snapshot, LlmReplyGenerator::templateCount()), replies.first());
    QVERIFY(replies.first().contains(QStringLiteral("极兔、韵达和中通并列最多，均为 3 件")));
}

void LlmReplyGeneratorTests::allTemplatesAreExpandedAndUseRealMetrics()
{
    const LlmReplySnapshot snapshot{true, 15, 5, 7, 3, 92};
    for (int index = 0; index < LlmReplyGenerator::templateCount(); ++index) {
        const QString reply = LlmReplyGenerator::generate(snapshot, index);
        QVERIFY2(reply.contains(QStringLiteral("15 件")), qPrintable(reply));
        QVERIFY2(reply.contains(QStringLiteral("平均识别置信度")), qPrintable(reply));
        QVERIFY2(reply.contains(QStringLiteral("92%")), qPrintable(reply));
        QVERIFY2(!reply.contains(QStringLiteral("正确率")), qPrintable(reply));
        QVERIFY2(reply.size() >= 150, qPrintable(reply));
    }
}

QTEST_MAIN(LlmReplyGeneratorTests)
#include "llmreplygenerator_tests.moc"
