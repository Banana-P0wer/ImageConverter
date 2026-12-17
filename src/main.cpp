#include "MainWindow.h"

#include <QApplication>

int main(int argc, char *argv[])
{
    // Scale the whole window with the Windows display setting (125%, 150%), not just the fonts.
    QApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QApplication application(argc, argv);

    MainWindow window;
    window.show();
    // Explorer passes files or a folder dropped onto the exe or its shortcut as arguments.
    if (const QStringList arguments = QApplication::arguments(); arguments.size() > 1) {
        window.selectInputs(arguments.mid(1));
    }
    return application.exec();
}
