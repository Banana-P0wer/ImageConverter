#include "MainWindow.h"

#include "ImageConverter.h"

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QDesktopServices>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMimeData>
#include <QProgressDialog>
#include <QPushButton>
#include <QStorageInfo>
#include <QUrl>
#include <QVBoxLayout>

#include <atomic>
#include <chrono>
#include <future>

#include <windows.h>
#include <shellapi.h>

namespace {

const QString resultsFolderName = QStringLiteral("JPG");

// Runs work on a worker thread, keeping the window responsive and Cancel live until it finishes.
template <typename Work>
auto runInBackground(QProgressDialog &progress, std::atomic_bool &cancelRequested, Work work)
{
    auto pending = std::async(std::launch::async, std::move(work));
    while (pending.wait_for(std::chrono::milliseconds(30)) != std::future_status::ready) {
        QApplication::processEvents();
        cancelRequested = progress.wasCanceled();
    }
    return pending.get();
}

// QFile::moveToTrash deletes for good on drives without a Recycle Bin (network shares,
// many USB sticks), so sources there are kept instead.
bool hasRecycleBin(const QString &path)
{
    SHQUERYRBINFO info {};
    info.cbSize = sizeof info;
    const QString root = QDir::toNativeSeparators(QStorageInfo(path).rootPath());
    return SUCCEEDED(SHQueryRecycleBinW(reinterpret_cast<LPCWSTR>(root.utf16()), &info));
}

QStringList draggedPaths(const QMimeData *mimeData)
{
    QStringList paths;
    for (const QUrl &url : mimeData->urls()) {
        if (url.isLocalFile()) {
            paths.append(url.toLocalFile());
        }
    }
    return paths;
}

} // namespace

QString remainingTimeText(qint64 elapsedMs, qint64 doneBytes, qint64 totalBytes)
{
    if (elapsedMs < 1500 || doneBytes <= 0 || totalBytes <= doneBytes) {
        return {};
    }
    const qint64 seconds = elapsedMs * (totalBytes - doneBytes) / doneBytes / 1000;
    if (seconds < 60) {
        return QStringLiteral("Осталось меньше минуты");
    }
    const qint64 minutes = (seconds + 59) / 60;
    if (minutes < 60) {
        return QStringLiteral("Осталось примерно %1 мин").arg(minutes);
    }
    return QStringLiteral("Осталось примерно %1 ч %2 мин").arg(minutes / 60).arg(minutes % 60);
}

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
    setAcceptDrops(true);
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
    auto *modeGroup = new QButtonGroup(this);
    modeGroup->addButton(folderModeButton_);
    modeGroup->addButton(imageModeButton_);

    pathCaption_ = new QLabel;
    pathEdit_ = new QLineEdit;
    pathEdit_->setReadOnly(true);
    pathEdit_->setPlaceholderText(
        QStringLiteral("Ничего не выбрано — можно перетащить папку или картинку в окно"));
    browseButton_ = new QPushButton(QStringLiteral("Обзор…"));

    topRow->addWidget(folderModeButton_);
    topRow->addWidget(imageModeButton_);
    topRow->addSpacing(12);
    topRow->addWidget(pathCaption_);
    topRow->addWidget(pathEdit_, 1);
    topRow->addWidget(browseButton_);
    root->addLayout(topRow);

    auto *optionsRow = new QHBoxLayout;
    resultsFolderCheck_ = new QCheckBox(
        QStringLiteral("Складывать JPEG в подпапку «%1»").arg(resultsFolderName));
    trashSourcesCheck_ = new QCheckBox(
        QStringLiteral("Отправлять исходники в Корзину после конвертации"));
    optionsRow->addWidget(resultsFolderCheck_);
    optionsRow->addSpacing(24);
    optionsRow->addWidget(trashSourcesCheck_);
    optionsRow->addStretch();
    root->addLayout(optionsRow);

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
    pathCaption_->setText(folderMode
        ? QStringLiteral("Путь к папке")
        : QStringLiteral("Путь к картинке"));
    selectedPaths_.clear();
    pathEdit_->clear();
    pathEdit_->setToolTip({});
    processButton_->setEnabled(false);
    statusLabel_->setText(folderMode
        ? QStringLiteral("Будут обработаны изображения в выбранной папке и её подпапках")
        : QStringLiteral("PNG, JPG, JPEG и WebP будут преобразованы в настоящий JPEG"));
}

void MainWindow::chooseInput()
{
    QStringList selected;
    if (folderModeButton_->isChecked()) {
        const QString folder = QFileDialog::getExistingDirectory(
            this,
            QStringLiteral("Выберите папку с изображениями"));
        if (!folder.isEmpty()) {
            selected.append(folder);
        }
    } else {
        selected = QFileDialog::getOpenFileNames(
            this,
            QStringLiteral("Выберите изображения"),
            {},
            QStringLiteral("Изображения (*.png *.jpg *.jpeg *.webp)"));
    }
    if (!selected.isEmpty()) {
        selectInputs(selected);
    }
}

void MainWindow::selectInputs(const QStringList &paths)
{
    for (const QString &path : paths) {
        if (QFileInfo(path).isDir()) {
            folderModeButton_->setChecked(true);
            setSelection({QFileInfo(path).absoluteFilePath()});
            return;
        }
    }

    QStringList images;
    for (const QString &path : paths) {
        const QFileInfo info(path);
        if (info.isFile() && ImageConverter::isSupportedImage(path)) {
            images.append(info.absoluteFilePath());
        }
    }
    if (images.isEmpty()) {
        statusLabel_->setText(QStringLiteral(
            "Не подходит: %1\nНужна папка или картинки PNG, JPG, JPEG или WebP.")
            .arg(QDir::toNativeSeparators(paths.value(0))));
        return;
    }
    imageModeButton_->setChecked(true);
    setSelection(images);
}

void MainWindow::dragEnterEvent(QDragEnterEvent *event)
{
    if (!draggedPaths(event->mimeData()).isEmpty()) {
        event->acceptProposedAction();
    }
}

void MainWindow::dropEvent(QDropEvent *event)
{
    selectInputs(draggedPaths(event->mimeData()));
    event->acceptProposedAction();
}

void MainWindow::setSelection(const QStringList &paths)
{
    selectedPaths_ = paths;
    QStringList nativePaths;
    QStringList names;
    for (const QString &path : paths) {
        nativePaths.append(QDir::toNativeSeparators(path));
        names.append(QFileInfo(path).fileName());
    }
    pathEdit_->setText(paths.size() == 1
        ? nativePaths.first()
        : QStringLiteral("Выбрано картинок: %1 — %2%3")
              .arg(paths.size())
              .arg(names.mid(0, 3).join(QStringLiteral(", ")))
              .arg(paths.size() > 3 ? QStringLiteral(", …") : QString()));
    pathEdit_->setToolTip(nativePaths.join(QLatin1Char('\n')));
    processButton_->setEnabled(true);
    statusLabel_->setText(QStringLiteral(
        "Размеры картинок не изменяются."));
}

void MainWindow::processImages()
{
    std::atomic_bool cancelRequested {false};
    QProgressDialog progress(
        QStringLiteral("Поиск изображений…"),
        QStringLiteral("Отмена"),
        0,
        0,
        this);
    progress.setWindowTitle(QStringLiteral("Обработка"));
    progress.setWindowModality(Qt::WindowModal);
    // Shown at once so the window is blocked before a repeated click can start a second run.
    progress.show();

    const QStringList selectedPaths = selectedPaths_;
    const bool folderMode = folderModeButton_->isChecked();
    const OutputLocation location = resultsFolderCheck_->isChecked()
        ? OutputLocation {resultsFolderName, folderMode ? selectedPaths.first() : QString()}
        : OutputLocation {};
    int foundCount = 0;
    const ConversionPlan plan = runInBackground(progress, cancelRequested, [&] {
        const QStringList sourceFiles = folderMode
            ? ImageConverter::discoverImages(selectedPaths.first(), &cancelRequested)
            : selectedPaths;
        foundCount = sourceFiles.size();
        return ImageConverter::plan(sourceFiles, location, &cancelRequested);
    });
    if (cancelRequested) {
        statusLabel_->setText(QStringLiteral("Обработка отменена"));
        return;
    }
    if (foundCount == 0) {
        progress.hide();
        QMessageBox::information(
            this,
            QStringLiteral("Нет изображений"),
            QStringLiteral("Не найдено файлов PNG, JPG, JPEG или WebP."));
        return;
    }

    int converted = 0;
    QStringList errors = plan.errors;
    QStringList warnings;
    const bool trashSources = trashSourcesCheck_->isChecked();
    int trashed = 0;
    bool cancelled = false;
    progress.setRange(0, plan.items.size());
    qint64 totalBytes = 0;
    for (const ConversionPlanItem &item : plan.items) {
        totalBytes += item.sourceSize;
    }
    qint64 doneBytes = 0;
    QElapsedTimer elapsed;
    elapsed.start();

    for (int index = 0; index < plan.items.size(); ++index) {
        if (progress.wasCanceled()) {
            cancelled = true;
            break;
        }
        const ConversionPlanItem &item = plan.items[index];
        const QString remaining = remainingTimeText(elapsed.elapsed(), doneBytes, totalBytes);
        progress.setLabelText(QStringLiteral("Конвертация %1 из %2: %3%4")
            .arg(index + 1)
            .arg(plan.items.size())
            .arg(QFileInfo(item.sourcePath).fileName(),
                 remaining.isEmpty() ? QString() : QLatin1Char('\n') + remaining));
        progress.setValue(index);

        const ConversionResult result = runInBackground(progress, cancelRequested, [&item, &cancelRequested] {
            return ImageConverter::convert(item.sourcePath, item.outputPath, &cancelRequested);
        });
        doneBytes += item.sourceSize;
        if (result.ok()) {
            ++converted;
            if (!result.warning.isEmpty()) {
                warnings.append(QStringLiteral("%1 — %2")
                    .arg(QFileInfo(item.sourcePath).fileName(), result.warning));
            }
            if (trashSources) {
                if (!hasRecycleBin(item.sourcePath)) {
                    warnings.append(QStringLiteral("%1 — исходник оставлен: на этом диске нет Корзины")
                        .arg(QFileInfo(item.sourcePath).fileName()));
                } else if (QFile::moveToTrash(item.sourcePath)) {
                    ++trashed;
                } else {
                    errors.append(QStringLiteral("%1 — не удалось отправить в Корзину")
                        .arg(QFileInfo(item.sourcePath).fileName()));
                }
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
    progress.hide();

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
    summary += trashed > 0
        ? QStringLiteral("\n\nИсходники отправлены в Корзину: %1").arg(trashed)
        : QStringLiteral("\n\nИсходные файлы не изменены.");

    statusLabel_->setText(QStringLiteral("Последняя обработка: создано %1 JPEG").arg(converted));
    QMessageBox box(
        QMessageBox::Information,
        cancelled ? QStringLiteral("Отменено") : QStringLiteral("Готово"),
        summary,
        QMessageBox::Ok,
        this);
    QPushButton *openFolderButton = box.addButton(QStringLiteral("Открыть папку"), QMessageBox::ActionRole);
    box.exec();
    if (box.clickedButton() == openFolderButton) {
        const QDir base(folderMode ? selectedPaths.first() : QFileInfo(selectedPaths.first()).absolutePath());
        const bool hasResults = !location.resultsFolderName.isEmpty() && base.exists(location.resultsFolderName);
        QDesktopServices::openUrl(QUrl::fromLocalFile(
            hasResults ? base.filePath(location.resultsFolderName) : base.path()));
    }
}
