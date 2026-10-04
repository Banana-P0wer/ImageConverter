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

    window.selectInput(imagePath);
    QVERIFY(imageButton->isChecked());
    QCOMPARE(pathEdit->text(), QDir::toNativeSeparators(imagePath));
    QVERIFY(processButton->isEnabled());

    window.selectInput(temporary.path());
    QVERIFY(folderButton->isChecked());
    QCOMPARE(pathEdit->text(), QDir::toNativeSeparators(temporary.path()));
    QVERIFY(processButton->isEnabled());

    window.selectInput(textPath);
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

QTEST_MAIN(TestMainWindow)
#include "TestMainWindow.moc"
