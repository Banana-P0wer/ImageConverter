#include "MainWindow.h"

#include <QApplication>

int main(int argc, char *argv[])
{
    QApplication application(argc, argv);

    MainWindow window;
    // Explorer passes a file or folder dropped onto the exe or its shortcut as the first argument.
    if (const QStringList arguments = QApplication::arguments(); arguments.size() > 1) {
        window.selectInput(arguments.at(1));
    }
    window.show();
    return application.exec();
}
