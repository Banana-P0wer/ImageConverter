#include "AtomicOutput.h"
#include "FileStamp.h"

#include <QCoreApplication>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

#include <barrier>
#include <thread>
#include <vector>

class TestAtomicOutput final : public QObject {
    Q_OBJECT

private slots:
    void cancellationPreservesOldFile();
    void detectsInPlaceChangeWithRestoredDate();
    void cannotReplaceUnexpectedFile();
    void simultaneousWritersPublishOnlyOnce();
    void publishesOnlyCompleteFile();
    void reservedHeaderCannotExtendFileOrBypassCancellation();
    void processDeathDiscardsPartialFile();
    void childWriter();
};

namespace {

QByteArray contents(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return file.readAll();
}

bool createFile(const QString &path, const QByteArray &data)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::NewOnly) && file.write(data) == data.size();
}

QStringList files(const QTemporaryDir &folder)
{
    return QDir(folder.path()).entryList(QDir::Files | QDir::Hidden | QDir::System);
}

} // namespace

void TestAtomicOutput::detectsInPlaceChangeWithRestoredDate()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("photo.jpg");
    const auto modified = QDateTime::fromMSecsSinceEpoch(1600000000000);
    QFile file(path);
    const auto rewrite = [&](const QByteArray &data) {
        QVERIFY(file.open(QIODevice::ReadWrite));
        QCOMPARE(file.write(data), qint64(data.size()));
        QVERIFY(file.flush());
        QVERIFY(file.setFileTime(modified, QFileDevice::FileModificationTime));
        file.close();
    };
    rewrite("before");
    const auto confirmed = FileStamp::read(path);
    QVERIFY(confirmed.matches(path));
    QTest::qWait(25);
    rewrite("edited");
    const auto now = FileStamp::read(path);
    QCOMPARE(now.index, confirmed.index);
    QCOMPARE(now.size, confirmed.size);
    QCOMPARE(now.modified, confirmed.modified);
    QCOMPARE(now.created, confirmed.created);
    QVERIFY(!confirmed.matches(path));
}

void TestAtomicOutput::cancellationPreservesOldFile()
{
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    const QString target = folder.filePath(QStringLiteral("тест.jpg"));
    QVERIFY(createFile(target, "previous"));
    {
        std::atomic_bool cancel {false};
        AtomicOutput file(&cancel);
        QVERIFY2(file.begin(target), qPrintable(file.errorString()));
        QCOMPARE(file.write("partial"), 7);
        cancel = true;
        QCOMPARE(file.write("more"), -1);
        QVERIFY(!file.commit());
    }
    QCOMPARE(contents(target), QByteArray("previous"));
    QCOMPARE(files(folder).size(), 1);
}

void TestAtomicOutput::cannotReplaceUnexpectedFile()
{
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    const QString target = folder.filePath(QStringLiteral("photo.jpg"));
    {
        AtomicOutput file;
        QVERIFY(file.begin(target));
        QCOMPARE(file.write("new"), 3);
        QVERIFY(createFile(target, "someone else"));
        QVERIFY(!file.commit());
    }
    QCOMPARE(contents(target), QByteArray("someone else"));
    QCOMPARE(files(folder).size(), 1);
}

void TestAtomicOutput::publishesOnlyCompleteFile()
{
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    const QString target = folder.filePath(QStringLiteral("тест с пробелами.jpg"));
    AtomicOutput file;
    QVERIFY(file.begin(target));
    QCOMPARE(file.write("complete"), 8);
    QVERIFY(!QFileInfo::exists(target));
    QVERIFY2(file.commit(), qPrintable(file.errorString()));
    QCOMPARE(contents(target), QByteArray("complete"));
    QCOMPARE(files(folder).size(), 1);
}

void TestAtomicOutput::reservedHeaderCannotExtendFileOrBypassCancellation()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("reserved.jpg");
    for (bool cancel : {false, true}) {
        std::atomic_bool cancelled {false};
        AtomicOutput output(&cancelled);
        QVERIFY(output.begin(path));
        QCOMPARE(output.write("123456"), qint64(6));
        cancelled.store(cancel);
        QVERIFY(!output.fillHeader(cancel ? 1 : 5, "XX"));
        QVERIFY(!output.commit());
    }
    QVERIFY(files(directory).isEmpty());
    AtomicOutput output;
    QVERIFY(output.begin(path));
    QCOMPARE(output.write("123456"), qint64(6));
    QVERIFY(output.fillHeader(1, "XX"));
    QCOMPARE(output.write("7"), qint64(1));
    QVERIFY(output.commit());
    QCOMPARE(contents(path), QByteArray("1XX4567"));
}

void TestAtomicOutput::simultaneousWritersPublishOnlyOnce()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    constexpr int count = 6;
    for (int attempt = 0; attempt < 8; ++attempt) {
        const QString path = directory.filePath(QString::number(attempt) + QStringLiteral(".jpg"));
        std::barrier<> start(count);
        std::atomic_int prepared {0};
        std::atomic_int published {0};
        std::vector<std::thread> writers;
        for (int i = 0; i < count; ++i) {
            writers.emplace_back([&, i] {
                AtomicOutput output;
                const bool ready = output.begin(path)
                    && output.write(QByteArray(8192, char('A' + i))) == 8192;
                if (ready) ++prepared;
                start.arrive_and_wait();
                if (ready && output.commit()) ++published;
            });
        }
        for (auto &writer : writers) {
            writer.join();
        }
        QCOMPARE(prepared.load(), count);
        QCOMPARE(published.load(), 1);
        const auto data = contents(path);
        QCOMPARE(data.size(), 8192);
        QCOMPARE(data, QByteArray(8192, data.front()));
        QCOMPARE(files(directory).size(), attempt + 1);
    }
}

void TestAtomicOutput::processDeathDiscardsPartialFile()
{
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    const QString target = folder.filePath(QStringLiteral("old.jpg"));
    QVERIFY(createFile(target, "previous"));
    QProcess child;
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("TEST_ATOMIC_OUTPUT_PATH"), target);
    child.setProcessEnvironment(environment);
    child.start(QCoreApplication::applicationFilePath(), {QStringLiteral("childWriter")});
    QVERIFY(child.waitForStarted());
    const QString ready = folder.filePath(QStringLiteral("ready"));
    QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(ready), 5000);
    child.kill();
    QVERIFY(child.waitForFinished());
    QTRY_COMPARE(files(folder).size(), 2);
    QCOMPARE(contents(target), QByteArray("previous"));
    QCOMPARE(contents(ready), QByteArray("ready"));
}

void TestAtomicOutput::childWriter()
{
    const QString target = qEnvironmentVariable("TEST_ATOMIC_OUTPUT_PATH");
    if (target.isEmpty()) {
        return;
    }
    AtomicOutput file;
    QVERIFY(file.begin(target));
    constexpr int size = 2 * 1024 * 1024;
    QCOMPARE(file.write(QByteArray(size, 'x')), size);
    QVERIFY(createFile(QFileInfo(target).dir().filePath(QStringLiteral("ready")), "ready"));
    QTest::qSleep(15000);
}

QTEST_GUILESS_MAIN(TestAtomicOutput)
#include "TestAtomicOutput.moc"
