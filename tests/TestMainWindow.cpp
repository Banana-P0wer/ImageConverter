#include "MainWindow.h"

#include <QLineEdit>
#include <QPushButton>
#include <QtTest>

class TestMainWindow final : public QObject {
    Q_OBJECT

private slots:
    void startsInFolderModeWithProcessingDisabled();
    void clickingActiveModeKeepsSelection();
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

QTEST_MAIN(TestMainWindow)
#include "TestMainWindow.moc"
