#include "MainWindow.h"

#include "ImageConverter.h"

#include <QApplication>
#include <QButtonGroup>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QVBoxLayout>

#include <atomic>
#include <chrono>
#include <future>

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
{
    buildUi();
    connectUi();
    folderModeButton_->setChecked(true);
}

void MainWindow::buildUi()
{
    setWindowTitle(QStringLiteral("Конвертер изображений в JPG"));
    setMinimumSize(820, 220);
    resize(980, 260);

    auto *central = new QWidget(this);
    auto *root = new QVBoxLayout(central);
    root->setContentsMargins(24, 22, 24, 20);
    root->setSpacing(18);

    auto *topRow = new QHBoxLayout;
    folderModeButton_ = new QPushButton(QStringLiteral("ПАПКА"));
    imageModeButton_ = new QPushButton(QStringLiteral("КАРТИНКА"));
    for (QPushButton *button : {folderModeButton_, imageModeButton_}) {
        button->setCheckable(true);
        button->setMinimumWidth(110);
    }
    modeGroup_ = new QButtonGroup(this);
    modeGroup_->setExclusive(true);
    modeGroup_->addButton(folderModeButton_);
    modeGroup_->addButton(imageModeButton_);

    pathCaption_ = new QLabel;
    pathEdit_ = new QLineEdit;
    pathEdit_->setReadOnly(true);
    pathEdit_->setPlaceholderText(QStringLiteral("Ничего не выбрано"));
    browseButton_ = new QPushButton(QStringLiteral("Обзор…"));

    topRow->addWidget(folderModeButton_);
    topRow->addWidget(imageModeButton_);
    topRow->addSpacing(12);
    topRow->addWidget(pathCaption_);
    topRow->addWidget(pathEdit_, 1);
    topRow->addWidget(browseButton_);
    root->addLayout(topRow);

    root->addStretch();
    statusLabel_ = new QLabel;
    statusLabel_->setAlignment(Qt::AlignCenter);
    statusLabel_->setWordWrap(true);
    root->addWidget(statusLabel_);
    root->addStretch();

    auto *bottomRow = new QHBoxLayout;
    auto *closeButton = new QPushButton(QStringLiteral("Закрыть"));
    processButton_ = new QPushButton(QStringLiteral("Обработать"));
    closeButton->setMinimumWidth(150);
    processButton_->setMinimumWidth(150);
    processButton_->setEnabled(false);
    bottomRow->addStretch();
    bottomRow->addWidget(closeButton);
    bottomRow->addSpacing(18);
    bottomRow->addWidget(processButton_);
    bottomRow->addStretch();
    root->addLayout(bottomRow);

    connect(closeButton, &QPushButton::clicked, this, &QWidget::close);
    setCentralWidget(central);
}

void MainWindow::connectUi()
{
    // toggled fires only on a real mode change, so clicking the active mode keeps the selection.
    connect(folderModeButton_, &QPushButton::toggled, this, &MainWindow::setFolderMode);
    connect(browseButton_, &QPushButton::clicked, this, &MainWindow::chooseInput);
    connect(processButton_, &QPushButton::clicked, this, &MainWindow::processImages);
}

void MainWindow::setFolderMode(bool folderMode)
{
    folderMode_ = folderMode;
    pathCaption_->setText(folderMode_
        ? QStringLiteral("Путь к папке")
        : QStringLiteral("Путь к картинке"));
    selectedPath_.clear();
    pathEdit_->clear();
    processButton_->setEnabled(false);
    statusLabel_->setText(folderMode_
        ? QStringLiteral("Будут обработаны изображения в выбранной папке и её подпапках")
        : QStringLiteral("PNG, JPG, JPEG и WebP будут преобразованы в настоящий JPEG"));
}

void MainWindow::chooseInput()
{
    QString selected;
    if (folderMode_) {
        selected = QFileDialog::getExistingDirectory(
            this,
            QStringLiteral("Выберите папку с изображениями"));
    } else {
        selected = QFileDialog::getOpenFileName(
            this,
            QStringLiteral("Выберите изображение"),
            {},
            QStringLiteral("Изображения (*.png *.jpg *.jpeg *.webp)"));
    }
    if (selected.isEmpty()) {
        return;
    }

    selectedPath_ = QFileInfo(selected).absoluteFilePath();
    pathEdit_->setText(QDir::toNativeSeparators(selectedPath_));
    processButton_->setEnabled(true);
    statusLabel_->setText(QStringLiteral(
        "Размеры не изменяются. Исходники сохраняются, результат создаётся рядом."));
}

void MainWindow::processImages()
{
    const QStringList sourceFiles = ImageConverter::discoverImages(selectedPath_);
    if (sourceFiles.isEmpty()) {
        QMessageBox::information(
            this,
            QStringLiteral("Нет изображений"),
            QStringLiteral("Не найдено файлов PNG, JPG, JPEG или WebP."));
        return;
    }

    const ConversionPlan plan = ImageConverter::plan(sourceFiles);
    int converted = 0;
    QStringList errors = plan.errors;
    QStringList warnings;
    bool cancelled = false;
    std::atomic_bool cancelRequested {false};

    QProgressDialog progress(
        QStringLiteral("Конвертация изображений…"),
        QStringLiteral("Отмена"),
        0,
        plan.items.size(),
        this);
    progress.setWindowTitle(QStringLiteral("Обработка"));
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(0);

    for (int index = 0; index < plan.items.size(); ++index) {
        if (progress.wasCanceled()) {
            cancelled = true;
            break;
        }
        const ConversionPlanItem &item = plan.items[index];
        progress.setLabelText(
            QStringLiteral("Конвертация: %1").arg(QFileInfo(item.sourcePath).fileName()));
        progress.setValue(index);

        // Convert on a worker thread so the window stays responsive and Cancel works mid-file.
        auto pending = std::async(std::launch::async, [&item, &cancelRequested] {
            return ImageConverter::convert(item.sourcePath, item.outputPath, &cancelRequested);
        });
        while (pending.wait_for(std::chrono::milliseconds(30)) != std::future_status::ready) {
            QApplication::processEvents();
            cancelRequested = progress.wasCanceled();
        }
        const ConversionResult result = pending.get();
        if (result.ok()) {
            ++converted;
            if (!result.warning.isEmpty()) {
                warnings.append(QStringLiteral("%1 — %2")
                    .arg(QFileInfo(item.sourcePath).fileName(), result.warning));
            }
        } else if (!cancelRequested) {
            errors.append(QStringLiteral("%1 — %2")
                .arg(QFileInfo(item.sourcePath).fileName(), result.error));
        }
        if (cancelRequested) {
            cancelled = true;
            break;
        }
    }
    progress.setValue(plan.items.size());

    QString summary = QStringLiteral(
        "Создано JPEG: %1\nУже были настоящими JPG: %2\n"
        "Уже сконвертированы ранее: %3\nОшибок: %4")
        .arg(converted)
        .arg(plan.alreadyJpegCount)
        .arg(plan.alreadyConvertedCount)
        .arg(errors.size());
    if (cancelled) {
        summary.prepend(QStringLiteral("Обработка отменена.\n\n"));
    }
    if (!errors.isEmpty()) {
        summary += QStringLiteral("\n\nПервые ошибки:\n");
        summary += errors.mid(0, 10).join(QLatin1Char('\n'));
    }
    if (!warnings.isEmpty()) {
        summary += QStringLiteral("\n\nПредупреждения:\n");
        summary += warnings.mid(0, 10).join(QLatin1Char('\n'));
    }
    summary += QStringLiteral("\n\nИсходные файлы не изменены.");

    statusLabel_->setText(QStringLiteral("Последняя обработка: создано %1 JPEG").arg(converted));
    QMessageBox::information(
        this,
        cancelled ? QStringLiteral("Отменено") : QStringLiteral("Готово"),
        summary);
}
