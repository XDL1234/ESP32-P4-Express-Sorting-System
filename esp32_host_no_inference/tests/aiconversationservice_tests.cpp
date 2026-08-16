#include "../aiconversationservice.h"
#include "../historyrepository.h"

#include <QSettings>
#include <QTemporaryDir>
#include <QTest>

class AiConversationServiceTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void cleanupTestCase();
    void persistsConfigurationAcrossInstances();
    void rejectsInvalidApiUrls();
    void rejectsEmptyInitialApiKey();
    void exposesOnlyWhitelistedTools();
    void validatesAndExecutesDateQueries();

private:
    QByteArray m_previousApiKey;
    QTemporaryDir m_settingsDirectory;
};

void AiConversationServiceTests::initTestCase()
{
    QVERIFY(m_settingsDirectory.isValid());
    m_previousApiKey = qgetenv("DEEPSEEK_API_KEY");
    qunsetenv("DEEPSEEK_API_KEY");
    QCoreApplication::setOrganizationName(QStringLiteral("KazeFormTests"));
    QCoreApplication::setApplicationName(QStringLiteral("AiConversationServiceTests"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsDirectory.path());
    QSettings().clear();
}

void AiConversationServiceTests::init()
{
    QSettings().clear();
}

void AiConversationServiceTests::cleanupTestCase()
{
    if (m_previousApiKey.isNull()) {
        qunsetenv("DEEPSEEK_API_KEY");
    } else {
        qputenv("DEEPSEEK_API_KEY", m_previousApiKey);
    }
}

void AiConversationServiceTests::persistsConfigurationAcrossInstances()
{
    QTemporaryDir directory;
    HistoryRepository repository;
    QString error;
    QVERIFY(repository.open(directory.filePath(QStringLiteral("history.sqlite")), &error));
    AiConversationService service(&repository);

    const QString apiUrl = QStringLiteral("https://api.deepseek.com/chat/completions");
    QVERIFY(service.configure(QStringLiteral("test-api-key"), apiUrl));
    QVERIFY(service.configured());
    QCOMPARE(service.apiKey(), QStringLiteral("test-api-key"));
    QCOMPARE(service.apiUrl(), apiUrl);
    QCOMPARE(QSettings().value(QStringLiteral("ai/apiKey")).toByteArray(),
             QByteArrayLiteral("test-api-key"));
    QCOMPARE(QSettings().value(QStringLiteral("ai/apiUrl")).toString(), apiUrl);

    AiConversationService restoredService(&repository);
    QVERIFY(restoredService.configured());
    QCOMPARE(restoredService.apiKey(), QStringLiteral("test-api-key"));
    QCOMPARE(restoredService.apiUrl(), apiUrl);

    const QString updatedUrl = QStringLiteral("https://api.deepseek.com/v1/chat/completions");
    QVERIFY(restoredService.configure(QStringLiteral("updated-api-key"), updatedUrl));
    AiConversationService updatedService(&repository);
    QCOMPARE(updatedService.apiKey(), QStringLiteral("updated-api-key"));
    QCOMPARE(updatedService.apiUrl(), updatedUrl);
}

void AiConversationServiceTests::rejectsInvalidApiUrls()
{
    QTemporaryDir directory;
    HistoryRepository repository;
    QString error;
    QVERIFY(repository.open(directory.filePath(QStringLiteral("history.sqlite")), &error));
    AiConversationService service(&repository);

    QVERIFY(!service.configure(QStringLiteral("test-api-key"), QStringLiteral("http://api.deepseek.com")));
    QVERIFY(!service.configured());
    QCOMPARE(service.statusText(), QStringLiteral("配置失败"));
    QVERIFY(service.errorText().contains(QStringLiteral("HTTPS")));

    QVERIFY(!service.configure(QStringLiteral("test-api-key"), QStringLiteral("not-a-url")));
    QVERIFY(!service.configured());
}

void AiConversationServiceTests::rejectsEmptyInitialApiKey()
{
    QTemporaryDir directory;
    HistoryRepository repository;
    QString error;
    QVERIFY(repository.open(directory.filePath(QStringLiteral("history.sqlite")), &error));
    AiConversationService service(&repository);

    QVERIFY(!service.configure(QString(), QStringLiteral("https://api.deepseek.com/chat/completions")));
    QVERIFY(!service.configured());
    QCOMPARE(service.statusText(), QStringLiteral("配置失败"));
    QVERIFY(service.errorText().contains(QStringLiteral("API Key")));
}

void AiConversationServiceTests::exposesOnlyWhitelistedTools()
{
    QTemporaryDir directory;
    HistoryRepository repository;
    QString error;
    QVERIFY(repository.open(directory.filePath(QStringLiteral("history.sqlite")), &error));
    AiConversationService service(&repository);

    const QJsonArray tools = service.toolDefinitions();
    QCOMPARE(tools.size(), 4);
    QStringList names;
    for (const QJsonValue &value : tools) {
        names.append(value.toObject().value(QStringLiteral("function")).toObject()
                         .value(QStringLiteral("name")).toString());
    }
    QCOMPARE(names, QStringList({QStringLiteral("get_current_sorting_data"),
                                 QStringLiteral("list_history_dates"),
                                 QStringLiteral("get_sorting_summary"),
                                 QStringLiteral("get_conversation_history")}));

    const QJsonObject rejected = service.executeTool(QStringLiteral("read_file"), {});
    QCOMPARE(rejected.value(QStringLiteral("ok")).toBool(), false);
}

void AiConversationServiceTests::validatesAndExecutesDateQueries()
{
    QTemporaryDir directory;
    HistoryRepository repository;
    QString error;
    QVERIFY(repository.open(directory.filePath(QStringLiteral("history.sqlite")), &error));
    const QDateTime time(QDate(2026, 8, 10), QTime(12, 0), QTimeZone::LocalTime);
    QVERIFY(repository.recordSortingResult(time, QStringLiteral("中通"), 93, &error));
    AiConversationService service(&repository);

    const QJsonObject valid = service.executeTool(
        QStringLiteral("get_sorting_summary"),
        QJsonObject{{QStringLiteral("start_date"), QStringLiteral("2026-08-10")},
                    {QStringLiteral("end_date"), QStringLiteral("2026-08-10")}});
    QCOMPARE(valid.value(QStringLiteral("ok")).toBool(), true);
    QCOMPARE(valid.value(QStringLiteral("records")).toArray().size(), 1);

    const QJsonObject invalid = service.executeTool(
        QStringLiteral("get_sorting_summary"),
        QJsonObject{{QStringLiteral("start_date"), QStringLiteral("2026-08-11")},
                    {QStringLiteral("end_date"), QStringLiteral("2026-08-10")}});
    QCOMPARE(invalid.value(QStringLiteral("ok")).toBool(), false);

    const QJsonObject oversized = service.executeTool(
        QStringLiteral("get_conversation_history"),
        QJsonObject{{QStringLiteral("start_date"), QStringLiteral("2025-01-01")},
                    {QStringLiteral("end_date"), QStringLiteral("2026-08-10")}});
    QCOMPARE(oversized.value(QStringLiteral("ok")).toBool(), false);
}

QTEST_GUILESS_MAIN(AiConversationServiceTests)
#include "aiconversationservice_tests.moc"
