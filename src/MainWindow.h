#pragma once

#include "BackgroundTask.h"

#include <QMainWindow>
#include <QStringList>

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

    // Switches to folder or image mode to match what the paths point to:
    // the first folder if there is one, otherwise every supported picture.
    void selectInputs(const QStringList &paths);

protected:
    void closeEvent(QCloseEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    void buildUi();
    void connectUi();
    void setFolderMode(bool folderMode);
    void chooseInput();
    void setSelection(const QStringList &paths);
    void processImages();
    void openResultFolder(const QString &base, const QString &subfolder);

    QStringList selectedPaths_;

    QPushButton *folderModeButton_ = nullptr;
    QPushButton *imageModeButton_ = nullptr;
    QLabel *pathCaption_ = nullptr;
    QLineEdit *pathEdit_ = nullptr;
    QPushButton *browseButton_ = nullptr;
    QCheckBox *resultsFolderCheck_ = nullptr;
    QCheckBox *trashSourcesCheck_ = nullptr;
    QLabel *statusLabel_ = nullptr;
    QPushButton *processButton_ = nullptr;
    BackgroundTask task_ {this};
};

// "Осталось …" for the progress dialog, estimated from the bytes converted so far;
// empty while there is too little data for a useful estimate.
QString remainingTimeText(qint64 elapsedMs, qint64 doneBytes, qint64 totalBytes);
