#include "MainWindow.h"

#include <QCheckBox>
#include <QDesktopServices>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QImage>
#include <QLineEdit>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QTemporaryDir>
#include <QUrl>
#include <QtTest>

namespace {

QPushButton *buttonWithText(const MainWindow &window, const QString &text)
{
    for (QPushButton *button : window.findChildren<QPushButton *>()) {
        if (button->text() == text) {
            return button;
        }
    }
    return nullptr;
}

} // namespace

class FolderCapture final : public QObject {
    Q_OBJECT
public:
    FolderCapture() { QDesktopServices::setUrlHandler("file", this, "record"); }
    ~FolderCapture() override { QDesktopServices::unsetUrlHandler("file"); }
    QString path;
public slots:
    void record(const QUrl &url) { path = url.toLocalFile(); }
};

class TestMainWindow final : public QObject {
    Q_OBJECT

private slots:
    void longErrorsUseScrollableDetails();
    void startsInFolderModeWithProcessingDisabled();
    void clickingActiveModeKeepsSelection();
    void selectInputPicksModeFromPath();
    void droppingFolderSelectsIt();
    void cancellingSinglePathCheckKeepsPreviousSelection();
    void selectsSeveralImages();
    void estimatesRemainingTime();
    void convertBatchKeepsWindowResponsive();
    void openFolderNeverOpensAFileNamedJpg();
    void cancelAndCloseStopFurtherWork();
    void largeSelectionsAreDeduplicatedAndBounded();
};

void TestMainWindow::startsInFolderModeWithProcessingDisabled()
{
    MainWindow window;
    const QList<QPushButton *> buttons = window.findChildren<QPushButton *>();
    QPushButton *folderButton = nullptr;
    QPushButton *processButton = nullptr;
    for (QPushButton *button : buttons) {
        if (button->text() == QStringLiteral("ПАПКА")) {
            folderButton = button;
        } else if (button->text() == QStringLiteral("Обработать")) {
            processButton = button;
        }
    }

    QVERIFY(folderButton);
    QVERIFY(folderButton->isChecked());
    QVERIFY(processButton);
    QVERIFY(!processButton->isEnabled());
}

void TestMainWindow::clickingActiveModeKeepsSelection()
{
    MainWindow window;
    QPushButton *folderButton = nullptr;
    QPushButton *imageButton = nullptr;
    for (QPushButton *button : window.findChildren<QPushButton *>()) {
        if (button->text() == QStringLiteral("ПАПКА")) {
            folderButton = button;
        } else if (button->text() == QStringLiteral("КАРТИНКА")) {
            imageButton = button;
        }
    }
    QVERIFY(folderButton);
    QVERIFY(imageButton);
    auto *pathEdit = window.findChild<QLineEdit *>();
    QVERIFY(pathEdit);

    pathEdit->setText(QStringLiteral("C:/photos"));
    folderButton->click();
    QVERIFY(folderButton->isChecked());
    QCOMPARE(pathEdit->text(), QStringLiteral("C:/photos"));

    imageButton->click();
    QVERIFY(imageButton->isChecked());
    QVERIFY(!folderButton->isChecked());
    QVERIFY(pathEdit->text().isEmpty());

    folderButton->click();
    QVERIFY(folderButton->isChecked());
    QVERIFY(!imageButton->isChecked());
}

void TestMainWindow::selectInputPicksModeFromPath()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const QString imagePath = temporary.filePath(QStringLiteral("picture.png"));
    QVERIFY(QImage(4, 4, QImage::Format_RGB32).save(imagePath, "PNG"));
    const QString textPath = temporary.filePath(QStringLiteral("note.txt"));
    QFile text(textPath);
    QVERIFY(text.open(QIODevice::WriteOnly));
    text.close();

    MainWindow window;
    QPushButton *folderButton = buttonWithText(window, QStringLiteral("ПАПКА"));
    QPushButton *imageButton = buttonWithText(window, QStringLiteral("КАРТИНКА"));
    QPushButton *processButton = buttonWithText(window, QStringLiteral("Обработать"));
    auto *pathEdit = window.findChild<QLineEdit *>();
    QVERIFY(folderButton && imageButton && processButton && pathEdit);

    window.selectInputs({imagePath});
    QTRY_VERIFY(window.centralWidget()->isEnabled());
    QVERIFY(imageButton->isChecked());
    QCOMPARE(pathEdit->text(), QDir::toNativeSeparators(imagePath));
    QVERIFY(processButton->isEnabled());

    window.selectInputs({temporary.path()});
    QTRY_VERIFY(window.centralWidget()->isEnabled());
    QVERIFY(folderButton->isChecked());
    QCOMPARE(pathEdit->text(), QDir::toNativeSeparators(temporary.path()));
    QVERIFY(processButton->isEnabled());

    window.selectInputs({textPath});
    QTRY_VERIFY(window.centralWidget()->isEnabled());
    QVERIFY(folderButton->isChecked());
    QCOMPARE(pathEdit->text(), QDir::toNativeSeparators(temporary.path()));
}

void TestMainWindow::cancellingSinglePathCheckKeepsPreviousSelection()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("file.png");
    QVERIFY(QImage(4, 4, QImage::Format_RGB32).save(path));
    MainWindow window;
    window.show();
    window.selectInputs({directory.path()});
    QTRY_VERIFY(window.centralWidget()->isEnabled());
    window.selectInputs({path});
    QVERIFY(!window.centralWidget()->isEnabled());
    auto *cancel = window.findChild<QPushButton *>("cancelTask");
    QVERIFY(cancel && cancel->isEnabled());
    cancel->click();
    QTRY_VERIFY(window.centralWidget()->isEnabled());
    QCOMPARE(window.findChild<QLineEdit *>()->text(), QDir::toNativeSeparators(directory.path()));
    QVERIFY(buttonWithText(window, QStringLiteral("ПАПКА"))->isChecked());
    QTest::qWait(200);
    QVERIFY(!QApplication::activeModalWidget());
}

void TestMainWindow::droppingFolderSelectsIt()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());

    MainWindow window;
    QVERIFY(window.acceptDrops());
    QMimeData mimeData;
    mimeData.setUrls({QUrl::fromLocalFile(temporary.path())});
    QDragEnterEvent enter(QPoint(10, 10), Qt::CopyAction, &mimeData, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &enter);
    QVERIFY(enter.isAccepted());
    QDropEvent drop(QPointF(10, 10), Qt::CopyAction, &mimeData, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &drop);
    QTRY_VERIFY(window.centralWidget()->isEnabled());

    QCOMPARE(window.findChild<QLineEdit *>()->text(), QDir::toNativeSeparators(temporary.path()));
    QVERIFY(buttonWithText(window, QStringLiteral("Обработать"))->isEnabled());
}

void TestMainWindow::selectsSeveralImages()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    QStringList paths;
    for (const QString &name : {QStringLiteral("a.png"), QStringLiteral("b.webp")}) {
        paths.append(temporary.filePath(name));
        QVERIFY(QImage(4, 4, QImage::Format_RGB32).save(paths.last()));
    }
    paths.append(temporary.filePath(QStringLiteral("note.txt")));

    MainWindow window;
    window.selectInputs(paths);
    QTRY_VERIFY(window.centralWidget()->isEnabled());
    QVERIFY(buttonWithText(window, QStringLiteral("КАРТИНКА"))->isChecked());
    QVERIFY(buttonWithText(window, QStringLiteral("Обработать"))->isEnabled());
    auto *pathEdit = window.findChild<QLineEdit *>();
    QCOMPARE(pathEdit->text(), QStringLiteral("Выбрано картинок: 2 — a.png, b.webp"));
    QCOMPARE(pathEdit->toolTip().count(QLatin1Char('\n')), 1);

    window.selectInputs({paths.first(), temporary.path()});
    QTRY_VERIFY(window.centralWidget()->isEnabled());
    QVERIFY(buttonWithText(window, QStringLiteral("ПАПКА"))->isChecked());
    QCOMPARE(pathEdit->text(), QDir::toNativeSeparators(temporary.path()));
}

void TestMainWindow::estimatesRemainingTime()
{
    QVERIFY(remainingTimeText(500, 10, 100).isEmpty());
    QVERIFY(remainingTimeText(5000, 0, 100).isEmpty());
    QVERIFY(remainingTimeText(5000, 100, 100).isEmpty());
    QCOMPARE(remainingTimeText(10'000, 50, 100), QStringLiteral("Осталось меньше минуты"));
    QCOMPARE(remainingTimeText(60'000, 25, 100), QStringLiteral("Осталось примерно 3 мин"));
    QCOMPARE(remainingTimeText(600'000, 10, 100), QStringLiteral("Осталось примерно 1 ч 30 мин"));
    QCOMPARE(remainingTimeText(60'000'000, 1'000'000'000'000LL, 2'000'000'000'000LL),
             QStringLiteral("Осталось примерно 16 ч 40 мин"));
}

void TestMainWindow::convertBatchKeepsWindowResponsive()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QImage photo(150, 100, QImage::Format_RGB32);
    photo.fill(Qt::green);
    for (int i = 0; i < 80; ++i) {
        QVERIFY(photo.save(directory.filePath(QString::number(i) + QStringLiteral(".png"))));
    }
    MainWindow window;
    window.show();
    window.selectInputs({directory.path()});
    QTRY_VERIFY(window.centralWidget()->isEnabled());
    auto *start = buttonWithText(window, QStringLiteral("Обработать"));
    QVERIFY(start);
    int ticks = 0;
    QString summary;
    QTimer heartbeat;
    connect(&heartbeat, &QTimer::timeout, &window, [&] {
        if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
            summary = box->text();
            box->accept();
        } else if (!start->isEnabled()) {
            ++ticks;
        }
    });
    heartbeat.start(2);
    start->click();
    QVERIFY(!start->isEnabled());
    start->click();
    QTRY_VERIFY_WITH_TIMEOUT(!summary.isEmpty(), 15000);
    QVERIFY(ticks > 0);
    QVERIFY(start->isEnabled());
    QVERIFY2(summary.contains(QStringLiteral("Создано JPEG: 80")), qPrintable(summary));
    QCOMPARE(QDir(directory.path()).entryList({"*.jpg"}, QDir::Files).size(), 80);
    QCOMPARE(QDir(directory.path()).entryList({"*.png"}, QDir::Files).size(), 80);
}

void TestMainWindow::openFolderNeverOpensAFileNamedJpg()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QImage photo(90, 60, QImage::Format_RGB32);
    photo.fill(Qt::green);
    QVERIFY(photo.save(directory.filePath("photo.png")));
    QFile occupied(directory.filePath("JPG"));
    QVERIFY(occupied.open(QIODevice::NewOnly | QIODevice::WriteOnly));
    occupied.close();
    MainWindow window;
    window.show();
    window.selectInputs({directory.path()});
    QTRY_VERIFY(window.centralWidget()->isEnabled());
    auto *start = buttonWithText(window, QStringLiteral("Обработать"));
    QVERIFY(start && start->isEnabled());
    bool grouped = false;
    for (auto *option : window.findChildren<QCheckBox *>()) {
        if (option->text().contains("JPG")) {
            option->setChecked(true);
            grouped = true;
        }
    }
    QVERIFY(grouped);
    FolderCapture capture;
    QTimer answer;
    connect(&answer, &QTimer::timeout, &window, [&] {
        if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
            for (auto *button : box->buttons()) {
                if (button->text() == QStringLiteral("Открыть папку")) {
                    button->click();
                    return;
                }
            }
            box->reject();
        }
    });
    answer.start(5);
    start->click();
    QTRY_VERIFY(!capture.path.isEmpty());
    QCOMPARE(capture.path, directory.path());
    QVERIFY(occupied.remove());
    capture.path.clear();
    start->click();
    QTRY_VERIFY(!capture.path.isEmpty());
    QCOMPARE(capture.path, directory.filePath("JPG"));
    QVERIFY(QFileInfo(directory.filePath("JPG/photo.jpg")).isFile());
}

void TestMainWindow::cancelAndCloseStopFurtherWork()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QImage photo(1800, 1300, QImage::Format_RGB32);
    photo.fill(Qt::cyan);
    QVERIFY(photo.save(directory.filePath("original.png")));
    MainWindow window;
    window.show();
    window.selectInputs({directory.path()});
    QTRY_VERIFY(window.centralWidget()->isEnabled());
    auto *start = buttonWithText(window, QStringLiteral("Обработать"));
    QVERIFY(start);
    start->click();
    auto *cancel = window.findChild<QPushButton *>("cancelTask");
    QVERIFY(cancel && cancel->isEnabled());
    cancel->click();
    QTRY_VERIFY(start->isEnabled());
    start->click();
    window.close();
    QTRY_VERIFY(!window.isVisible());
    QCOMPARE(QDir(directory.path()).entryList(QDir::Files | QDir::Hidden),
             QStringList {QStringLiteral("original.png")});
}

void TestMainWindow::largeSelectionsAreDeduplicatedAndBounded()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QStringList paths;
    for (int i = 0; i < 50; ++i) {
        QFile photo(directory.filePath(QStringLiteral("%1.png").arg(i)));
        QVERIFY(photo.open(QIODevice::WriteOnly));
        paths.append(photo.fileName());
        paths.append(photo.fileName());
    }
    MainWindow window;
    window.show();
    window.selectInputs(paths);
    QTRY_VERIFY(window.centralWidget()->isEnabled());
    auto *path = window.findChild<QLineEdit *>();
    QVERIFY(path);
    QTRY_VERIFY(path->text().startsWith(QStringLiteral("Выбрано картинок: 50")));
    QCOMPARE(path->toolTip().count('\n'), 12);
    QVERIFY(path->toolTip().endsWith(QStringLiteral("ещё 38")));
}

void TestMainWindow::longErrorsUseScrollableDetails()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString name(100, QChar(0x0444));
    for (int i = 0; i < 30; ++i) {
        QFile photo(directory.filePath(name + QStringLiteral("%1.png").arg(i)));
        QVERIFY(photo.open(QIODevice::WriteOnly));
        photo.write("incomplete");
    }
    MainWindow window;
    window.show();
    window.selectInputs({directory.path()});
    QTRY_VERIFY(window.centralWidget()->isEnabled());
    QString summary, details;
    QTimer answer;
    connect(&answer, &QTimer::timeout, &window, [&] {
        if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
            summary = box->text();
            details = box->detailedText();
            box->accept();
        }
    });
    answer.start(5);
    buttonWithText(window, QStringLiteral("Обработать"))->click();
    QTRY_VERIFY(!summary.isEmpty());
    QVERIFY2(summary.contains(QStringLiteral("30")), qPrintable(summary));
    QVERIFY(summary.size() < 250);
    QCOMPARE(details.count(name), 10);
    QCOMPARE(QDir(directory.path()).entryList(QDir::Files | QDir::Hidden).size(), 30);
}

QTEST_MAIN(TestMainWindow)
#include "TestMainWindow.moc"
