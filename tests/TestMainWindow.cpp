#include "MainWindow.h"

#include <QDragEnterEvent>
#include <QDropEvent>
#include <QImage>
#include <QLineEdit>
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

class TestMainWindow final : public QObject {
    Q_OBJECT

private slots:
    void startsInFolderModeWithProcessingDisabled();
    void clickingActiveModeKeepsSelection();
    void selectInputPicksModeFromPath();
    void droppingFolderSelectsIt();
    void selectsSeveralImages();
    void estimatesRemainingTime();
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
    QVERIFY(imageButton->isChecked());
    QCOMPARE(pathEdit->text(), QDir::toNativeSeparators(imagePath));
    QVERIFY(processButton->isEnabled());

    window.selectInputs({temporary.path()});
    QVERIFY(folderButton->isChecked());
    QCOMPARE(pathEdit->text(), QDir::toNativeSeparators(temporary.path()));
    QVERIFY(processButton->isEnabled());

    window.selectInputs({textPath});
    QVERIFY(folderButton->isChecked());
    QCOMPARE(pathEdit->text(), QDir::toNativeSeparators(temporary.path()));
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
    QVERIFY(buttonWithText(window, QStringLiteral("КАРТИНКА"))->isChecked());
    QVERIFY(buttonWithText(window, QStringLiteral("Обработать"))->isEnabled());
    auto *pathEdit = window.findChild<QLineEdit *>();
    QCOMPARE(pathEdit->text(), QStringLiteral("Выбрано картинок: 2 — a.png, b.webp"));
    QCOMPARE(pathEdit->toolTip().count(QLatin1Char('\n')), 1);

    window.selectInputs({paths.first(), temporary.path()});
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
}

QTEST_MAIN(TestMainWindow)
#include "TestMainWindow.moc"
