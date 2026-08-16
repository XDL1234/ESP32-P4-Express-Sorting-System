#include "../historyrepository.h"

#include <QTemporaryDir>
#include <QTest>

class HistoryRepositoryTests : public QObject
{
    Q_OBJECT

private slots:
    void aggregatesDailySortingResults();
    void persistsConversationSessions();
};

void HistoryRepositoryTests::aggregatesDailySortingResults()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());

    HistoryRepository repository;
    QString error;
    QVERIFY2(repository.open(directory.filePath(QStringLiteral("history.sqlite")), &error),
             qPrintable(error));
    const QDateTime morning(QDate(2026, 8, 11), QTime(9, 30), QTimeZone::LocalTime);
    QVERIFY(repository.recordSortingResult(morning, QStringLiteral("韵达"), 90, &error));
    QVERIFY(repository.recordSortingResult(morning.addSecs(10), QStringLiteral("韵达"), 94, &error));
    QVERIFY(repository.recordSortingResult(morning.addSecs(20), QStringLiteral("极兔"), 88, &error));

    const QJsonArray rows = repository.sortingSummary(QDate(2026, 8, 11), QDate(2026, 8, 11));
    QCOMPARE(rows.size(), 1);
    const QJsonObject row = rows.first().toObject();
    QCOMPARE(row.value(QStringLiteral("total")).toInt(), 3);
    QCOMPARE(row.value(QStringLiteral("jt_count")).toInt(), 1);
    QCOMPARE(row.value(QStringLiteral("yd_count")).toInt(), 2);
    QCOMPARE(row.value(QStringLiteral("average_confidence")).toInt(), 91);
}

void HistoryRepositoryTests::persistsConversationSessions()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());

    HistoryRepository repository;
    QString error;
    QVERIFY2(repository.open(directory.filePath(QStringLiteral("history.sqlite")), &error),
             qPrintable(error));
    const QDateTime askedAt(QDate(2026, 8, 11), QTime(15, 32, 8), QTimeZone::LocalTime);
    const QJsonObject snapshot{{QStringLiteral("total"), 12}};
    QVERIFY2(repository.saveConversationTurn(QStringLiteral("session-a"), askedAt,
                                             QStringLiteral("当前情况如何？"),
                                             QStringLiteral("当前共有12件。"),
                                             QStringLiteral("deepseek-chat"),
                                             QStringLiteral("success"), QString(), snapshot, &error),
             qPrintable(error));

    const QVariantList sessions = repository.conversationSessions();
    QCOMPARE(sessions.size(), 1);
    QCOMPARE(sessions.first().toMap().value(QStringLiteral("turnCount")).toInt(), 1);

    const QVariantList turns = repository.conversationForSession(QStringLiteral("session-a"));
    QCOMPARE(turns.size(), 1);
    QCOMPARE(turns.first().toMap().value(QStringLiteral("timestamp")).toString(),
             QStringLiteral("2026-08-11 15:32:08"));
    QCOMPARE(turns.first().toMap().value(QStringLiteral("snapshot")).toMap()
                 .value(QStringLiteral("total")).toInt(), 12);
}

QTEST_GUILESS_MAIN(HistoryRepositoryTests)
#include "historyrepository_tests.moc"
