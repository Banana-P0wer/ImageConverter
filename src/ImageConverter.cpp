#include "ImageConverter.h"
#include "AtomicOutput.h"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QImageWriter>
#include <QSet>

namespace {

constexpr qint64 maximumInputPixels = 250'000'000;
constexpr qint64 maximumOptimizedPixels = 16'000'000;
constexpr int maximumJpegSide = 65'500;

bool isJpegFormat(QByteArray format)
{
    format = format.toLower();
    return format == "jpeg" || format == "jpg";
}

// Marker written into every JPEG this program creates, so later runs recognise their own output.
const QString convertedFromKey = QStringLiteral("ConvertedFrom");

bool isCancelled(const std::atomic_bool *cancelRequested)
{
    return cancelRequested && cancelRequested->load();
}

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

// Composites premultiplied pixels over white in place and relabels the buffer as opaque RGB32.
bool flattenOntoWhite(QImage &image, const std::atomic_bool *cancelRequested)
{
    for (int y = 0; y < image.height(); ++y) {
        if (isCancelled(cancelRequested)) {
            return false;
        }
        auto *line = reinterpret_cast<QRgb *>(image.scanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            const QRgb pixel = line[x];
            const int background = 255 - qAlpha(pixel);
            line[x] = qRgb(qRed(pixel) + background, qGreen(pixel) + background, qBlue(pixel) + background);
        }
    }
    return image.reinterpretAsFormat(QImage::Format_RGB32);
}

// Empty when the source itself lies inside the results folder: that is earlier output, not input.
QString outputDirectoryFor(const QFileInfo &sourceInfo, const OutputLocation &location)
{
    if (location.resultsFolderName.isEmpty()) {
        return sourceInfo.absolutePath();
    }
    const QDir root(location.sourceRoot.isEmpty() ? sourceInfo.absolutePath() : location.sourceRoot);
    const QString relative = root.relativeFilePath(sourceInfo.absolutePath());
    const QString &results = location.resultsFolderName;
    if (relative.compare(results, Qt::CaseInsensitive) == 0
        || relative.startsWith(results + QLatin1Char('/'), Qt::CaseInsensitive)) {
        return {};
    }
    return QDir::cleanPath(root.filePath(results + QLatin1Char('/') + relative));
}

// Returns an empty string when an earlier run already converted this source.
QString outputPathFor(const QFileInfo &sourceInfo, const QString &outputDirectory, QSet<QString> &reserved)
{
    const QDir directory(outputDirectory);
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

QStringList ImageConverter::discoverImages(
    const QString &inputPath,
    const std::atomic_bool *cancelRequested)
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
    while (!isCancelled(cancelRequested) && iterator.hasNext()) {
        // The iterator root is absolute, so the paths it yields already are.
        const QString path = iterator.next();
        if (isSupportedImage(path)) {
            result.append(path);
        }
    }
    if (isCancelled(cancelRequested)) {
        return {};
    }
    result.sort(Qt::CaseInsensitive);
    return result;
}

ConversionPlan ImageConverter::plan(
    const QStringList &sourcePaths,
    const OutputLocation &location,
    const std::atomic_bool *cancelRequested)
{
    ConversionPlan result;
    QSet<QString> reserved;
    for (const QString &sourcePath : sourcePaths) {
        if (isCancelled(cancelRequested)) {
            return {};
        }
        reserved.insert(QFileInfo(sourcePath).absoluteFilePath().toCaseFolded());
    }

    for (const QString &sourcePath : sourcePaths) {
        if (isCancelled(cancelRequested)) {
            break;
        }
        const QFileInfo sourceInfo(sourcePath);
        if (!sourceInfo.isFile() || !sourceInfo.isReadable()) {
            result.addError(
                QStringLiteral("%1 — файл недоступен").arg(sourceInfo.fileName()));
            continue;
        }
        if (!isSupportedImage(sourcePath)) {
            result.addError(
                QStringLiteral("%1 — формат не поддерживается").arg(sourceInfo.fileName()));
            continue;
        }
        const QString outputDirectory = outputDirectoryFor(sourceInfo, location);
        if (outputDirectory.isEmpty()) {
            continue;
        }

        if (isJpegFormat(sourceInfo.suffix().toLatin1())) {
            QImageReader reader(sourcePath);
            reader.setDecideFormatFromContent(true);
            if (isJpegFormat(reader.format()) && !reader.size().isEmpty()) {
                // Output of an earlier run is not one of the user's pictures.
                if (reader.text(convertedFromKey).isEmpty()) {
                    ++result.alreadyJpegCount;
                }
                continue;
            }
        }

        const QString outputPath = outputPathFor(sourceInfo, outputDirectory, reserved);
        if (outputPath.isEmpty()) {
            ++result.alreadyConvertedCount;
            continue;
        }
        result.items.append({sourceInfo.absoluteFilePath(), outputPath, sourceInfo.size(),
                             FileStamp::read(sourceInfo.absoluteFilePath())});
    }
    return result;
}

ConversionResult ImageConverter::convert(
    const QString &sourcePath,
    const QString &outputPath,
    const std::atomic_bool *cancelRequested)
{
    const ConversionResult cancelledResult {QStringLiteral("Отменено")};
    if (isCancelled(cancelRequested)) {
        return cancelledResult;
    }

    QImageReader reader(sourcePath);
    reader.setDecideFormatFromContent(true);
    reader.setAutoTransform(true);

    const QSize encodedSize = reader.size();
    if (encodedSize.isEmpty()) {
        return {readErrorText(reader.error())};
    }
    if (qint64(encodedSize.width()) * encodedSize.height() > maximumInputPixels) {
        return {QStringLiteral("Размер изображения превышает 250 Мпикс")};
    }
    if (encodedSize.width() > maximumJpegSide || encodedSize.height() > maximumJpegSide) {
        return {QStringLiteral("Для JPEG допустимо не более 65 500 пикселей по стороне")};
    }

    const bool animated = reader.supportsAnimation() && reader.imageCount() > 1;
    if (isCancelled(cancelRequested)) {
        return cancelledResult;
    }
    QImage source = reader.read();
    if (source.isNull()) {
        return {readErrorText(reader.error())};
    }
    if (isCancelled(cancelRequested)) {
        return cancelledResult;
    }

    // Work in the decoded buffer itself: a second full-size copy doubles peak memory.
    if (source.hasAlphaChannel()) {
        source.convertTo(QImage::Format_ARGB32_Premultiplied);
        // Never reinterpret a smaller pixel format if the conversion failed.
        if (source.format() != QImage::Format_ARGB32_Premultiplied
            || !flattenOntoWhite(source, cancelRequested)) {
            return isCancelled(cancelRequested) ? cancelledResult
                : ConversionResult {QStringLiteral("Не удалось подготовить прозрачные пиксели")};
        }
    } else if (source.format() != QImage::Format_RGB32
               && source.format() != QImage::Format_Grayscale8) {
        source.convertTo(QImage::Format_RGB32);
    }
    if (source.format() != QImage::Format_RGB32 && source.format() != QImage::Format_Grayscale8) {
        return {QStringLiteral("Недостаточно памяти для создания JPEG")};
    }

    if (isCancelled(cancelRequested)) {
        return cancelledResult;
    }
    if (!QDir().mkpath(QFileInfo(outputPath).absolutePath())) {
        return {QStringLiteral("Не удалось создать папку для результата")};
    }
    AtomicOutput output(cancelRequested);
    if (!output.begin(outputPath)) {
        return {output.errorString()};
    }

    QImageWriter writer(&output, "jpg");
    writer.setQuality(95);
    // Optimized coding keeps a second full copy of the image inside libjpeg; skip it for huge images.
    writer.setOptimizedWrite(static_cast<qint64>(source.width()) * source.height() <= maximumOptimizedPixels);
    writer.setText(convertedFromKey, QFileInfo(sourcePath).fileName());
    if (!writer.write(source)) {
        return isCancelled(cancelRequested) ? cancelledResult
            : ConversionResult {QStringLiteral("Не удалось записать JPEG. %1").arg(output.errorString())};
    }
    // Never replace a file that arrived between planning and saving.
    if (!output.commit(QFileInfo(sourcePath).lastModified())) {
        return {output.errorString()};
    }
    return {{}, animated ? QStringLiteral("анимация, сохранён только первый кадр") : QString()};
}
