#pragma once

#include <QMainWindow>

class QButtonGroup;
class QLabel;
class QLineEdit;
class QPushButton;

class MainWindow final : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);

private:
    void buildUi();
    void connectUi();
    void setFolderMode(bool folderMode);
    void chooseInput();
    void processImages();

    bool folderMode_ = true;
    QString selectedPath_;

    QButtonGroup *modeGroup_ = nullptr;
    QPushButton *folderModeButton_ = nullptr;
    QPushButton *imageModeButton_ = nullptr;
    QLabel *pathCaption_ = nullptr;
    QLineEdit *pathEdit_ = nullptr;
    QPushButton *browseButton_ = nullptr;
    QLabel *statusLabel_ = nullptr;
    QPushButton *processButton_ = nullptr;
};
