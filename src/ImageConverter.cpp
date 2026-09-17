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

QString uniqueOutputPath(const QString &sourcePath, QSet<QString> &reserved)
{
    const QFileInfo sourceInfo(sourcePath);
    const QDir directory = sourceInfo.dir();
    const QString baseName = sourceInfo.completeBaseName();

    auto isAvailable = [&reserved](const QString &candidate) {
        return !reserved.contains(QFileInfo(candidate).absoluteFilePath().toCaseFolded())
            && !QFileInfo::exists(candidate);
    };

    QString candidate = directory.filePath(baseName + QStringLiteral(".jpg"));
    if (!isAvailable(candidate)) {
        candidate = directory.filePath(baseName + QStringLiteral("_converted.jpg"));
    }
    int suffix = 2;
    while (!isAvailable(candidate)) {
        candidate = directory.filePath(
            QStringLiteral("%1_converted_%2.jpg").arg(baseName).arg(suffix++));
    }

    candidate = QFileInfo(candidate).absoluteFilePath();
    reserved.insert(candidate.toCaseFolded());
    return candidate;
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

        if (sourceInfo.suffix().compare(QStringLiteral("jpg"), Qt::CaseInsensitive) == 0
            && isActualJpeg(sourcePath)) {
            ++result.alreadyJpegCount;
            continue;
        }

        result.items.append({
            sourceInfo.absoluteFilePath(),
            uniqueOutputPath(sourceInfo.absoluteFilePath(), reserved)
        });
    }
    return result;
}

ConversionResult ImageConverter::convert(
    const QString &sourcePath,
    const QString &outputPath)
{
    QImageReader reader(sourcePath);
    reader.setDecideFormatFromContent(true);
    reader.setAutoTransform(true);

    const QSize encodedSize = reader.size();
    if (encodedSize.isValid()
        && static_cast<qint64>(encodedSize.width()) * encodedSize.height()
            > maximumInputPixels) {
        return {{}, QStringLiteral("Изображение слишком большое для безопасной обработки")};
    }

    const QImage source = reader.read();
    if (source.isNull()) {
        return {{}, reader.errorString()};
    }
    if (static_cast<qint64>(source.width()) * source.height() > maximumInputPixels) {
        return {{}, QStringLiteral("Изображение слишком большое для безопасной обработки")};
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
    if (!writer.write(flattened)) {
        const QString error = writer.errorString();
        output.cancelWriting();
        return {{}, error};
    }
    if (!output.commit()) {
        return {{}, output.errorString()};
    }
    return {QFileInfo(outputPath).absoluteFilePath(), {}};
}
