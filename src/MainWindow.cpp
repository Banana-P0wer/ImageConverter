#include "MainWindow.h"

#include "ImageConverter.h"
#include "RecycleBin.h"

#include <QCloseEvent>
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
#include <QPushButton>
#include <QScreen>
#include <QSet>
#include <QUrl>
#include <QVBoxLayout>

#include <atomic>
#include <limits>

namespace {

const QString resultsFolderName = QStringLiteral("JPG");

struct Summary {
    int found = 0;
    int converted = 0;
    int alreadyJpeg = 0;
    int alreadyConverted = 0;
    int trashed = 0;
    int errors = 0;
    int warnings = 0;
    QStringList firstErrors;
    QStringList firstWarnings;
    QString firstSourceFolder;

    void addWarning(const QString &name, const QString &message)
    {
        if (++warnings <= 10) {
            firstWarnings.append(QStringLiteral("%1 — %2").arg(name, message));
        }
    }

    void addError(const QString &name, const QString &message)
    {
        if (++errors <= 10) {
            firstErrors.append(QStringLiteral("%1 — %2").arg(name, message));
        }
    }
};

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
    const long double estimate = static_cast<long double>(elapsedMs)
        * (totalBytes - doneBytes) / doneBytes / 1000;
    if (estimate >= std::numeric_limits<qint64>::max() - 60) {
        return {};
    }
    const auto seconds = static_cast<qint64>(estimate);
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
    const QSize available = screen()->availableGeometry().size() - QSize(20, 52);
    const bool compact = available.width() < 820;
    setMinimumSize(QSize(compact ? 510 : 820, compact ? 240 : 220).boundedTo(available));
    resize(QSize(980, 260).boundedTo(available));

    auto *central = new QWidget(this);
    auto *root = new QVBoxLayout(central);
    const int margin = compact ? 12 : 22;
    root->setContentsMargins(margin, margin, margin, margin);
    root->setSpacing(compact ? 10 : 18);

    auto *topRow = new QHBoxLayout;
    folderModeButton_ = new QPushButton(QStringLiteral("ПАПКА"));
    imageModeButton_ = new QPushButton(QStringLiteral("КАРТИНКА"));
    for (QPushButton *button : {folderModeButton_, imageModeButton_}) {
        button->setCheckable(true);
        button->setMinimumWidth(compact ? 86 : 110);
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

    auto *optionsRow = new QBoxLayout(compact ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    optionsRow->setSpacing(compact ? 5 : 24);
    resultsFolderCheck_ = new QCheckBox(
        QStringLiteral("Складывать JPEG в подпапку «%1»").arg(resultsFolderName));
    trashSourcesCheck_ = new QCheckBox(
        QStringLiteral("Отправлять исходники в Корзину после конвертации"));
    optionsRow->addWidget(resultsFolderCheck_);
    optionsRow->addWidget(trashSourcesCheck_);
    if (!compact) {
        optionsRow->addStretch();
    }
    root->addLayout(optionsRow);

    root->addStretch();
    statusLabel_ = new QLabel;
    statusLabel_->setTextFormat(Qt::PlainText);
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
    if (task_.active() || paths.isEmpty()) {
        return;
    }
    struct Selection {
        QStringList paths;
        bool folder = false;
    };
    const auto classify = [paths](const std::atomic_bool &cancel, const BackgroundTask::Report &) {
        Selection result;
        QSet<QString> seen;
        for (const QString &path : paths) {
            if (cancel.load()) {
                return Selection {};
            }
            const QFileInfo info(path);
            if (info.isDir()) {
                return Selection {{info.absoluteFilePath()}, true};
            }
            if (ImageConverter::isSupportedImage(path) && info.isFile()) {
                const auto absolute = info.absoluteFilePath();
                const auto key = absolute.toCaseFolded();
                if (!seen.contains(key)) {
                    seen.insert(key);
                    result.paths.append(absolute);
                }
            }
        }
        return result;
    };
    const auto apply = [this, first = paths.first()](const Selection &selection, bool cancelled) {
        if (cancelled) {
            return;
        }
        if (selection.paths.isEmpty()) {
            const auto issue = QStringLiteral(
                "Не подходит: %1\nНужна папка или картинки PNG, JPG, JPEG или WebP.")
                .arg(statusLabel_->fontMetrics().elidedText(
                    QDir::toNativeSeparators(first), Qt::ElideMiddle, qMax(240, width() - 180)));
            statusLabel_->setText(selectedPaths_.isEmpty() ? issue
                : issue + QStringLiteral(" Сохранён прежний выбор."));
            return;
        }
        (selection.folder ? folderModeButton_ : imageModeButton_)->setChecked(true);
        setSelection(selection.paths);
    };
    // Even a single drive-letter path can point to a slow mapped share.
    // Keep fast checks silent and show a cancel button only if needed.
    task_.start(QStringLiteral("Проверка выбранных файлов…"), classify, apply, 150);
}

void MainWindow::dragEnterEvent(QDragEnterEvent *event)
{
    if (!task_.active() && !draggedPaths(event->mimeData()).isEmpty()) {
        event->acceptProposedAction();
    }
}

void MainWindow::dropEvent(QDropEvent *event)
{
    if (task_.active()) {
        event->ignore();
        return;
    }
    selectInputs(draggedPaths(event->mimeData()));
    event->acceptProposedAction();
}

void MainWindow::setSelection(const QStringList &paths)
{
    selectedPaths_ = paths;
    QStringList nativePaths;
    QStringList names;
    constexpr int maxTooltipPaths = 12;
    for (const QString &path : paths.mid(0, maxTooltipPaths)) {
        nativePaths.append(QDir::toNativeSeparators(path));
        names.append(QFileInfo(path).fileName());
    }
    if (paths.size() > maxTooltipPaths) {
        nativePaths.append(QStringLiteral("… и ещё %1").arg(paths.size() - maxTooltipPaths));
    }
    pathEdit_->setText(paths.size() == 1
        ? nativePaths.first()
        : QStringLiteral("Выбрано картинок: %1 — %2%3")
              .arg(paths.size())
              .arg(names.mid(0, 3).join(QStringLiteral(", ")),
                   paths.size() > 3 ? QStringLiteral(", …") : QString()));
    pathEdit_->setToolTip(nativePaths.join(QLatin1Char('\n')));
    processButton_->setEnabled(true);
    statusLabel_->setText(QStringLiteral(
        "Размеры картинок не изменяются."));
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (task_.deferClose()) {
        event->ignore();
        return;
    }
    QMainWindow::closeEvent(event);
}

void MainWindow::processImages()
{
    if (selectedPaths_.isEmpty() || task_.active()) {
        return;
    }
    const QStringList paths = selectedPaths_;
    const bool folder = folderModeButton_->isChecked();
    const bool recycle = trashSourcesCheck_->isChecked();
    const OutputLocation location = resultsFolderCheck_->isChecked()
        ? OutputLocation {resultsFolderName, folder ? paths.first() : QString()}
        : OutputLocation {};

    task_.start(QStringLiteral("Поиск изображений…"),
        [paths, folder, location, recycle](const std::atomic_bool &cancel,
                                           const BackgroundTask::Report &report) {
            Summary summary;
            const QStringList files = folder
                ? ImageConverter::discoverImages(paths.first(), &cancel, location.resultsFolderName) : paths;
            summary.found = files.size();
            if (files.isEmpty() || cancel.load()) {
                return summary;
            }
            const auto plan = ImageConverter::plan(files, location, &cancel);
            summary.alreadyJpeg = plan.alreadyJpegCount;
            summary.alreadyConverted = plan.alreadyConvertedCount;
            summary.errors = plan.errorCount;
            summary.firstErrors = plan.errors;
            qint64 totalBytes = 0;
            for (const auto &item : plan.items) {
                if (cancel.load()) {
                    return summary;
                }
                totalBytes += item.sourceSize;
            }

            QElapsedTimer elapsed;
            elapsed.start();
            qint64 doneBytes = 0;
            for (int i = 0; i < plan.items.size() && !cancel.load(); ++i) {
                const auto &item = plan.items.at(i);
                const QString name = QFileInfo(item.sourcePath).fileName();
                const QString remaining = remainingTimeText(elapsed.elapsed(), doneBytes, totalBytes);
                report(i, plan.items.size(), QStringLiteral("Конвертация %1 из %2\n%3%4")
                    .arg(i + 1).arg(plan.items.size()).arg(name,
                        remaining.isEmpty() ? QString() : QLatin1Char('\n') + remaining));
                doneBytes += item.sourceSize;
                const auto result = ImageConverter::convert(
                    item.sourcePath, item.outputPath, &cancel, item.version);
                if (!result.ok()) {
                    if (!cancel.load()) {
                        summary.addError(name, result.error);
                    }
                    continue;
                }
                ++summary.converted;
                if (summary.firstSourceFolder.isEmpty()) {
                    summary.firstSourceFolder = QFileInfo(item.sourcePath).absolutePath();
                }
                if (!result.warning.isEmpty()) {
                    summary.addWarning(name, result.warning + (recycle
                        ? QStringLiteral(". Исходник оставлен на месте") : QString()));
                } else if (recycle && !cancel.load()) {
                    const RecycleRequest request {item, result.published};
                    if (request.recycle(cancel)) {
                        ++summary.trashed;
                    } else if (!cancel.load()) {
                        summary.addWarning(name, QStringLiteral("Не удалось безопасно отправить исходник в Корзину"));
                    }
                }
            }
            return summary;
        },
        [this, paths, folder, location](const Summary &result, bool cancelled) {
            if (cancelled && result.converted == 0 && result.errors == 0) {
                statusLabel_->setText(QStringLiteral("Обработка отменена"));
                return;
            }
            if (!result.found) {
                QMessageBox::information(this, QStringLiteral("Нет изображений"),
                    QStringLiteral("Не найдено файлов PNG, JPG, JPEG или WebP."));
                return;
            }
            QString summary = QStringLiteral(
                "Создано JPEG: %1\nУже были настоящими JPG: %2\n"
                "Уже сконвертированы ранее: %3\nОшибок: %4")
                .arg(result.converted).arg(result.alreadyJpeg).arg(result.alreadyConverted).arg(result.errors);
            if (cancelled) {
                summary.prepend(QStringLiteral("Обработка отменена.\n\n"));
            }
            QStringList details;
            if (result.errors) {
                details << QStringLiteral("Первые ошибки") << result.firstErrors;
            }
            if (result.warnings) {
                summary += QStringLiteral("\nПредупреждений: %1").arg(result.warnings);
                details << QStringLiteral("Предупреждения") << result.firstWarnings;
            }
            summary += result.trashed > 0
                ? QStringLiteral("\n\nИсходники отправлены в Корзину: %1").arg(result.trashed)
                : QStringLiteral("\n\nИсходные файлы не изменены.");
            statusLabel_->setText(QStringLiteral("Последняя обработка: создано %1 JPEG").arg(result.converted));
            QMessageBox box(QMessageBox::Information,
                cancelled ? QStringLiteral("Отменено") : QStringLiteral("Готово"),
                summary, QMessageBox::Ok, this);
            box.setTextFormat(Qt::PlainText);
            if (!details.isEmpty()) {
                const auto text = details.join(QLatin1Char('\n'));
                if (details.size() > 3 || text.size() > 180) {
                    box.setDetailedText(text);
                } else {
                    box.setText(summary + QStringLiteral("\n\n") + text);
                }
            }
            auto *openButton = box.addButton(QStringLiteral("Открыть папку"), QMessageBox::ActionRole);
            box.exec();
            if (box.clickedButton() == openButton) {
                const auto base = folder ? paths.first() : (result.firstSourceFolder.isEmpty()
                    ? QFileInfo(paths.first()).absolutePath() : result.firstSourceFolder);
                openResultFolder(base, location.resultsFolderName);
            }
        });
}

void MainWindow::openResultFolder(const QString &base, const QString &subfolder)
{
    // Recheck after the summary closes. JPG might have been occupied by a
    // regular file or a junction, or the user may have moved the results.
    task_.start(QStringLiteral("Проверка папки…"),
        [base, subfolder](const std::atomic_bool &cancel, const auto &) -> QString {
            if (!subfolder.isEmpty()) {
                const QFileInfo target(QDir(base), subfolder);
                if (!target.isSymLink() && !target.isJunction() && target.isDir()) {
                    return target.absoluteFilePath();
                }
            }
            return !cancel.load() && QFileInfo(base).isDir() ? base : QString();
        },
        [this](const QString &target, bool cancelled) {
            if (!cancelled && (target.isEmpty() || !QDesktopServices::openUrl(QUrl::fromLocalFile(target)))) {
                statusLabel_->setText(QStringLiteral("Не удалось открыть папку с изображениями"));
            }
        }, 150);
}
