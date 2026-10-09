#pragma once

#include <QMainWindow>

class QCheckBox;
class QDragEnterEvent;
class QDropEvent;
class QLabel;
class QLineEdit;
class QPushButton;

class MainWindow final : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);

    // Switches to folder or image mode to match what the path points to.
    void selectInput(const QString &path);

protected:
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    void buildUi();
    void connectUi();
    void setFolderMode(bool folderMode);
    void chooseInput();
    void setSelectedPath(const QString &path);
    void processImages();

    QString selectedPath_;

    QPushButton *folderModeButton_ = nullptr;
    QPushButton *imageModeButton_ = nullptr;
    QLabel *pathCaption_ = nullptr;
    QLineEdit *pathEdit_ = nullptr;
    QPushButton *browseButton_ = nullptr;
    QCheckBox *resultsFolderCheck_ = nullptr;
    QLabel *statusLabel_ = nullptr;
    QPushButton *processButton_ = nullptr;
};
