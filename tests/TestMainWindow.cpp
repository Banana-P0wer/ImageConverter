#include "MainWindow.h"

#include <QPushButton>
#include <QtTest>

class TestMainWindow final : public QObject {
    Q_OBJECT

private slots:
    void startsInFolderModeWithProcessingDisabled();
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

QTEST_MAIN(TestMainWindow)
#include "TestMainWindow.moc"
