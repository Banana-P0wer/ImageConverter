#include "ImageConverter.h"

#include <QColorSpace>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QImageWriter>
#include <QPainter>
#include <QSaveFile>
#include <QSet>

namespace {

constexpr qint64 maximumInputPixels = 250'000'000;

bool isJpegFormat(QByteArray format)
{
    format = format.toLower();
    return format == "jpeg" || format == "jpg";
}

// Marker written into every JPEG this program creates, so later runs recognise their own output.
const QString convertedFromKey = QStringLiteral("ConvertedFrom");

// Qt ships its own messages in English only; the toolchain has no Qt translations.
QString readErrorText(QImageReader::ImageReaderError error)
{
    switch (error) {
    case QImageReader::FileNotFoundError:
        return QStringLiteral("Файл не найден");
    case QImageReader::DeviceError:
        return QStringLiteral("Не удалось прочитать файл");
    case QImageReader::UnsupportedFormatError:
    case QImageReader::InvalidDataError:
        return QStringLiteral("Файл повреждён или не является изображением");
    default:
        return QStringLiteral("Не удалось прочитать изображение");
    }
}

QString convertedFrom(const QString &jpegPath)
{
    QImageReader reader(jpegPath);
    reader.setDecideFormatFromContent(true);
    return reader.text(convertedFromKey);
}

// Returns an empty string when an earlier run already converted this source.
QString outputPathFor(const QString &sourcePath, QSet<QString> &reserved)
{
    const QFileInfo sourceInfo(sourcePath);
    const QDir directory = sourceInfo.dir();
    const QString baseName = sourceInfo.completeBaseName();

    for (int attempt = 0;; ++attempt) {
        const QString candidate = directory.absoluteFilePath(
            attempt == 0 ? baseName + QStringLiteral(".jpg")
            : attempt == 1 ? baseName + QStringLiteral("_converted.jpg")
            : QStringLiteral("%1_converted_%2.jpg").arg(baseName).arg(attempt));
        if (QFileInfo::exists(candidate)) {
            if (convertedFrom(candidate).compare(sourceInfo.fileName(), Qt::CaseInsensitive) == 0) {
                return {};
            }
            continue;
        }
        if (reserved.contains(candidate.toCaseFolded())) {
            continue;
        }
        reserved.insert(candidate.toCaseFolded());
        return candidate;
    }
}

} // namespace

bool ImageConverter::isSupportedImage(const QString &filePath)
{
    static const QSet<QString> extensions = {
        QStringLiteral("jpg"),
        QStringLiteral("jpeg"),
        QStringLiteral("png"),
        QStringLiteral("webp")
    };
    return extensions.contains(QFileInfo(filePath).suffix().toLower());
}

bool ImageConverter::isActualJpeg(const QString &filePath)
{
    QImageReader reader(filePath);
    reader.setDecideFormatFromContent(true);
    return isJpegFormat(reader.format());
}

QStringList ImageConverter::discoverImages(const QString &inputPath)
{
    const QFileInfo input(inputPath);
    if (input.isFile()) {
        return isSupportedImage(input.absoluteFilePath())
            ? QStringList {input.absoluteFilePath()}
            : QStringList {};
    }
    if (!input.isDir()) {
        return {};
    }

    QStringList result;
    QDirIterator iterator(
        input.absoluteFilePath(),
        QDir::Files | QDir::Readable | QDir::NoSymLinks | QDir::NoDotAndDotDot,
        QDirIterator::Subdirectories);
    while (iterator.hasNext()) {
        const QString path = iterator.next();
        if (isSupportedImage(path)) {
            result.append(QFileInfo(path).absoluteFilePath());
        }
    }
    result.sort(Qt::CaseInsensitive);
    return result;
}

ConversionPlan ImageConverter::plan(const QStringList &sourcePaths)
{
    ConversionPlan result;
    QSet<QString> reserved;
    for (const QString &sourcePath : sourcePaths) {
        reserved.insert(QFileInfo(sourcePath).absoluteFilePath().toCaseFolded());
    }

    for (const QString &sourcePath : sourcePaths) {
        const QFileInfo sourceInfo(sourcePath);
        if (!sourceInfo.isFile() || !sourceInfo.isReadable()) {
            result.errors.append(
                QStringLiteral("%1 — файл недоступен").arg(sourceInfo.fileName()));
            continue;
        }
        if (!isSupportedImage(sourcePath)) {
            result.errors.append(
                QStringLiteral("%1 — формат не поддерживается").arg(sourceInfo.fileName()));
            continue;
        }

        if (isJpegFormat(sourceInfo.suffix().toLatin1()) && isActualJpeg(sourcePath)) {
            // Output of an earlier run is not one of the user's pictures.
            if (convertedFrom(sourcePath).isEmpty()) {
                ++result.alreadyJpegCount;
            }
            continue;
        }

        const QString outputPath = outputPathFor(sourceInfo.absoluteFilePath(), reserved);
        if (outputPath.isEmpty()) {
            ++result.alreadyConvertedCount;
            continue;
        }
        result.items.append({sourceInfo.absoluteFilePath(), outputPath});
    }
    return result;
}

ConversionResult ImageConverter::convert(
    const QString &sourcePath,
    const QString &outputPath,
    const std::atomic_bool *cancelRequested)
{
    const auto isCancelled = [cancelRequested] {
        return cancelRequested && cancelRequested->load();
    };
    const ConversionResult cancelledResult {{}, QStringLiteral("Отменено")};

    QImageReader reader(sourcePath);
    reader.setDecideFormatFromContent(true);
    reader.setAutoTransform(true);

    const QSize encodedSize = reader.size();
    if (encodedSize.isValid()
        && static_cast<qint64>(encodedSize.width()) * encodedSize.height()
            > maximumInputPixels) {
        return {{}, QStringLiteral("Изображение слишком большое для безопасной обработки")};
    }

    const bool animated = reader.imageCount() > 1;
    const QImage source = reader.read();
    if (source.isNull()) {
        return {{}, readErrorText(reader.error())};
    }
    if (static_cast<qint64>(source.width()) * source.height() > maximumInputPixels) {
        return {{}, QStringLiteral("Изображение слишком большое для безопасной обработки")};
    }
    if (isCancelled()) {
        return cancelledResult;
    }

    QImage flattened(source.size(), QImage::Format_RGB32);
    if (flattened.isNull()) {
        return {{}, QStringLiteral("Недостаточно памяти для создания JPEG")};
    }
    flattened.fill(Qt::white);
    flattened.setDotsPerMeterX(source.dotsPerMeterX());
    flattened.setDotsPerMeterY(source.dotsPerMeterY());
    if (source.colorSpace().isValid()) {
        flattened.setColorSpace(source.colorSpace());
    }

    QPainter painter(&flattened);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    painter.drawImage(0, 0, source);
    painter.end();

    QSaveFile output(outputPath);
    if (!output.open(QIODevice::WriteOnly)) {
        return {{}, output.errorString()};
    }

    QImageWriter writer(&output, "jpg");
    writer.setQuality(95);
    writer.setOptimizedWrite(true);
    writer.setText(convertedFromKey, QFileInfo(sourcePath).fileName());
    if (!writer.write(flattened)) {
        output.cancelWriting();
        return {{}, QStringLiteral("Не удалось записать JPEG")};
    }
    if (isCancelled()) {
        output.cancelWriting();
        return cancelledResult;
    }
    if (!output.commit()) {
        return {{}, output.errorString()};
    }
    return {
        QFileInfo(outputPath).absoluteFilePath(),
        {},
        animated ? QStringLiteral("анимация, сохранён только первый кадр") : QString()
    };
}
