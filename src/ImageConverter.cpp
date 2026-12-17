#include "ImageConverter.h"
#include "AtomicOutput.h"
#include "ImageInput.h"
#include "OutputName.h"
#include "JpegEncoder.h"
#include "JpegRows.h"
#include "PngRows.h"
#include "WebpImage.h"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QImageReader>
#include <QImageWriter>
#include <QRegularExpression>
#include <QSet>

#include <windows.h>
#include <bcrypt.h>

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
const QString digestKey = QStringLiteral("ConvertedSHA256");

bool isCancelled(const std::atomic_bool *cancelRequested)
{
    return cancelRequested && cancelRequested->load();
}

QString inputErrorText(ImageInput::Status status)
{
    switch (status) {
    case ImageInput::Status::Missing: return QStringLiteral("Файл не найден");
    case ImageInput::Status::Unreadable: return QStringLiteral("Не удалось прочитать файл");
    case ImageInput::Status::Incomplete: return QStringLiteral("Файл записан не полностью");
    case ImageInput::Status::Cancelled: return QStringLiteral("Отменено");
    case ImageInput::Status::Ready: return {};
    }
    return QStringLiteral("Не удалось прочитать файл");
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

// PNG is decoded in order. Feed its bytes into SHA-256 on the way to
// libpng, including bytes buffered by QIODevice::peek. Other codecs may seek;
// for them finish() reads the original file from offset zero on the same handle.
class HashedInput final : public QIODevice {
public:
    HashedInput(QFile &file, const std::atomic_bool *cancel)
        : file_(file), cancel_(cancel), length_(file.size())
    {
        QByteArray name = QFileInfo(file).fileName().toCaseFolded().toUtf8();
        name.append('\0');
        good_ = BCryptOpenAlgorithmProvider(&algorithm_, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0
            && BCryptCreateHash(algorithm_, &hash_, nullptr, 0, nullptr, 0, 0) >= 0
            && BCryptHashData(hash_, reinterpret_cast<PUCHAR>(name.data()), name.size(), 0) >= 0;
        QIODevice::open(ReadOnly);
    }

    ~HashedInput() override
    {
        if (hash_) BCryptDestroyHash(hash_);
        if (algorithm_) BCryptCloseAlgorithmProvider(algorithm_, 0);
    }

    bool isSequential() const override { return true; }
    qint64 bytesAvailable() const override { return QIODevice::bytesAvailable() + file_.bytesAvailable(); }

    QString finish()
    {
        if (!good_ || isCancelled(cancel_) || (file_.pos() != consumed_ && !file_.seek(consumed_))) {
            return {};
        }
        // Some images have data after the last scanline. It belongs to the
        // fingerprint too, even if the decoder has stopped reading.
        if (consumed_ < length_) {
            QByteArray buffer(128 * 1024, Qt::Uninitialized);
            while (consumed_ < length_) {
                if (readData(buffer.data(), buffer.size()) <= 0) {
                    return {};
                }
            }
        }
        QByteArray hash(32, Qt::Uninitialized);
        if (!good_ || consumed_ != length_
            || BCryptFinishHash(hash_, reinterpret_cast<PUCHAR>(hash.data()), hash.size(), 0) < 0) {
            return {};
        }
        return QString::fromLatin1(hash.toHex());
    }

protected:
    qint64 readData(char *data, qint64 size) override
    {
        if (isCancelled(cancel_)) {
            return -1;
        }
        const auto count = file_.read(data, size);
        if (count > 0) {
            consumed_ += count;
            good_ = good_ && BCryptHashData(hash_, reinterpret_cast<PUCHAR>(data), count, 0) >= 0;
        }
        return count;
    }

    qint64 writeData(const char *, qint64) override { return -1; }

private:
    QFile &file_;
    const std::atomic_bool *cancel_;
    qint64 length_;
    qint64 consumed_ = 0;
    BCRYPT_ALG_HANDLE algorithm_ = nullptr;
    BCRYPT_HASH_HANDLE hash_ = nullptr;
    bool good_ = false;
};

bool isPreviousOutput(const QString &path, const QFileInfo &source, QString &digest,
                      const std::atomic_bool *cancel)
{
    // Do not mistake a truncated JPEG containing only the marker for a result.
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() < 4 || !file.seek(file.size() - 2)
        || file.read(2) != QByteArray("\xff\xd9", 2) || !file.seek(0)) {
        return false;
    }
    QImageReader reader(&file);
    reader.setDecideFormatFromContent(true);
    if (!isJpegFormat(reader.format())) {
        return false;
    }
    const auto size = reader.size();
    if (size.isEmpty() || qint64(size.width()) * size.height() > maximumInputPixels) {
        return false;
    }
    // Older versions saved only a filename. Do not ignore a newer source.
    const QString previous = reader.text(digestKey);
    if (previous.isEmpty()
        && (reader.text(convertedFromKey).compare(source.fileName(), Qt::CaseInsensitive) != 0
            || source.lastModified() > QFileInfo(file).lastModified())) {
        return false;
    }
    if (!previous.isEmpty() && !digest.isEmpty() && previous != digest) {
        return false;
    }
    QFile input(source.absoluteFilePath());
    if (isCancelled(cancel) || !input.open(QIODevice::ReadOnly)) {
        return false;
    }
    // Image editors can preserve our tags when reducing an image to a
    // thumbnail. Only a native-size JPEG can stand in for a conversion.
    auto expected = WebpImage::probe(input.peek(62)).size;
    if (expected.isEmpty()) {
        QImageReader original(&input);
        original.setDecideFormatFromContent(true);
        expected = original.size();
        if (original.transformation() & QImageIOHandler::TransformationRotate90) {
            expected.transpose();
        }
    }
    if (expected != size || isCancelled(cancel)) {
        return false;
    }
    if (!previous.isEmpty() && digest.isEmpty()) {
        digest = HashedInput(input, cancel).finish();
    }
    return (previous.isEmpty() || previous == digest) && completeJpeg(file, size, cancel);
}

// Composites premultiplied pixels over white in place and relabels the buffer as opaque RGB32.
bool flattenOntoWhite(QImage &image, const std::atomic_bool *cancelRequested)
{
    for (int y = 0; y < image.height(); ++y) {
        if (isCancelled(cancelRequested)) {
            return false;
        }
        flattenRowOntoWhite(reinterpret_cast<QRgb *>(image.scanLine(y)), image.width());
    }
    return image.reinterpretAsFormat(QImage::Format_RGB32);
}

QString prepareForJpeg(QImage &source, const std::atomic_bool *cancelRequested)
{
    if (isCancelled(cancelRequested)) {
        return QStringLiteral("Отменено");
    }

    // Work in the decoded buffer itself: a second full-size copy doubles peak memory.
    if (source.hasAlphaChannel()) {
        source.convertTo(QImage::Format_ARGB32_Premultiplied);
        // Never reinterpret a smaller pixel format if the conversion failed.
        if (source.format() != QImage::Format_ARGB32_Premultiplied
            || !flattenOntoWhite(source, cancelRequested)) {
            return isCancelled(cancelRequested) ? QStringLiteral("Отменено")
                : QStringLiteral("Не удалось подготовить прозрачные пиксели");
        }
    } else if (source.format() != QImage::Format_RGB32
               && source.format() != QImage::Format_Grayscale8) {
        source.convertTo(QImage::Format_RGB32);
    }
    if (source.format() != QImage::Format_RGB32 && source.format() != QImage::Format_Grayscale8) {
        return QStringLiteral("Недостаточно памяти для создания JPEG");
    }

    if (isCancelled(cancelRequested)) {
        return QStringLiteral("Отменено");
    }
    return {};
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
    if (relative == QStringLiteral("..") || relative.startsWith(QStringLiteral("../"))
        || QDir::isAbsolutePath(relative)
        || relative.compare(results, Qt::CaseInsensitive) == 0
        || relative.startsWith(results + QLatin1Char('/'), Qt::CaseInsensitive)) {
        return {};
    }
    return QDir::cleanPath(root.filePath(results + QLatin1Char('/') + relative));
}

// Relative paths alone cannot tell whether JPG or one of its subdirectories
// redirects to another disk. Walk from the common ancestor toward the output,
// never creating or scanning below a junction or a directory symlink.
bool usableDirectory(const QFileInfo &source, const QString &directory, bool create = false)
{
    const auto parent = source.absolutePath();
    if (parent == directory) {
        return true;
    }
    const auto relative = QDir(parent).relativeFilePath(directory);
    if (QDir::isAbsolutePath(relative)) {
        return false;
    }
    QString path = parent;
    for (const auto &part : relative.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
        path = QDir::cleanPath(path + QLatin1Char('/') + part);
        if (part == QStringLiteral("..") || part == QStringLiteral(".")) {
            continue;
        }
        QFileInfo info(path);
        if (create && !info.exists() && !info.isSymLink() && !info.isJunction()) {
            // Another instance may be creating the same folder concurrently.
            QDir().mkdir(path);
            info.refresh();
        }
        if (info.isSymLink() || info.isJunction() || ((create || info.exists()) && !info.isDir())) {
            return false;
        }
    }
    return true;
}

// A deleted lower-numbered output must not hide an existing _converted_3.jpg.
// Index only conflict names once per directory, without decoding other photos.
using ConflictIndex = QHash<QString, QMultiHash<QString, QString>>;

// An unprocessed source is already reserved. Track duplicates in the same
// table instead of retaining a second copy of every case-folded full path.
enum class NameUse { PendingSource, Reserved };
using ReservedNames = QHash<QString, NameUse>;

QString outputPathFor(const QFileInfo &sourceInfo, const QString &outputDirectory,
                      ReservedNames &reserved, ConflictIndex &index, const std::atomic_bool *cancel)
{
    const QDir directory(outputDirectory);
    const QString base = sourceInfo.completeBaseName();
    const QString first = directory.absoluteFilePath(base + QStringLiteral(".jpg"));
    QString digest;
    const bool firstExists = QFileInfo::exists(first);
    if (firstExists && isPreviousOutput(first, sourceInfo, digest, cancel)) {
        return {};
    }
    const QString key = outputDirectory.toCaseFolded();
    if (!index.contains(key)) {
        auto &names = index[key];
        static const QRegularExpression suffix(QStringLiteral(R"(_converted(?:_\d+)?\.jpg$)"),
                                               QRegularExpression::CaseInsensitiveOption);
        QDirIterator entries(outputDirectory, {QStringLiteral("*_converted*.jpg")},
                             QDir::Files | QDir::NoSymLinks);
        while (!isCancelled(cancel) && entries.hasNext()) {
            const QString path = entries.next();
            const QString name = entries.fileName();
            const auto match = suffix.match(name);
            if (match.hasMatch()) {
                names.insert(name.left(match.capturedStart()).toCaseFolded(), path);
            }
        }
    }
    // Use one stable abbreviated stem for all oversized collision suffixes.
    // Even if an earlier number has been deleted, its successors are found.
    const auto compact = outputStem(base, int(sizeof("_converted_2147483647.jpg") - 1));
    auto conflicts = index[key].values(base.toCaseFolded());
    if (compact != base) {
        conflicts.append(index[key].values(compact.toCaseFolded()));
    }
    for (const QString &path : conflicts) {
        if (isCancelled(cancel) || isPreviousOutput(path, sourceInfo, digest, cancel)) {
            return {};
        }
    }
    for (int attempt = 0; !isCancelled(cancel); ++attempt) {
        QString candidate = first;
        if (attempt > 0) {
            const auto suffix = attempt == 1 ? QStringLiteral("_converted.jpg")
                                              : QStringLiteral("_converted_%1.jpg").arg(attempt);
            candidate = directory.absoluteFilePath(
                (base.size() + suffix.size() <= 255 ? base : compact) + suffix);
        }
        const QString folded = candidate.toCaseFolded();
        // Planning is advisory. AtomicOutput still rejects late collisions.
        if (!reserved.contains(folded) && !(attempt ? QFileInfo::exists(candidate) : firstExists)) {
            reserved.insert(folded, NameUse::Reserved);
            return candidate;
        }
    }
    return {};
}

bool supportedSuffix(const QString &suffix)
{
    static const QSet<QString> extensions = {
        QStringLiteral("jpg"),
        QStringLiteral("jpeg"),
        QStringLiteral("png"),
        QStringLiteral("webp")
    };
    return extensions.contains(suffix.toLower());
}

} // namespace

bool ImageConverter::isSupportedImage(const QString &filePath)
{
    return supportedSuffix(QFileInfo(filePath).suffix());
}

QStringList ImageConverter::discoverImages(
    const QString &inputPath,
    const std::atomic_bool *cancelRequested,
    const QString &excludedRootFolder)
{
    if (isCancelled(cancelRequested)) {
        return {};
    }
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
    const QString root = input.absoluteFilePath();
    QStringList pending {root};
    while (!pending.isEmpty() && !isCancelled(cancelRequested)) {
        const QString directory = pending.takeLast();
        QDirIterator entries(directory, QDir::Files | QDir::Dirs | QDir::Readable
                                      | QDir::NoSymLinks | QDir::NoDotAndDotDot);
        while (!isCancelled(cancelRequested) && entries.hasNext()) {
            const QString path = entries.next();
            const auto info = entries.fileInfo();
            if (info.isDir()) {
                if (!info.isJunction()
                    && !(directory == root && info.fileName().compare(excludedRootFolder, Qt::CaseInsensitive) == 0)) {
                    pending.append(path);
                }
            } else if (supportedSuffix(info.suffix())) {
                result.append(path);
            }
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
    if (!location.resultsFolderName.isEmpty()
        && (location.resultsFolderName.endsWith(QLatin1Char('.'))
            || location.resultsFolderName.endsWith(QLatin1Char(' '))
            || location.resultsFolderName.contains(QLatin1Char('/'))
            || location.resultsFolderName.contains(QLatin1Char('\\'))
            || location.resultsFolderName.contains(QLatin1Char(':')))) {
        result.addError(QStringLiteral("Недопустимое имя подпапки для результатов"));
        return result;
    }
    ReservedNames reserved;
    ConflictIndex index;
    for (const QString &sourcePath : sourcePaths) {
        if (isCancelled(cancelRequested)) {
            return {};
        }
        reserved.insert(QFileInfo(sourcePath).absoluteFilePath().toCaseFolded(), NameUse::PendingSource);
    }

    for (const QString &sourcePath : sourcePaths) {
        if (isCancelled(cancelRequested)) {
            break;
        }
        const QFileInfo sourceInfo(sourcePath);
        const auto absolute = sourceInfo.absoluteFilePath();
        auto entry = reserved.find(absolute.toCaseFolded());
        if (entry == reserved.end() || entry.value() != NameUse::PendingSource) {
            continue;
        }
        entry.value() = NameUse::Reserved;
        if (!sourceInfo.isFile() || !sourceInfo.isReadable()) {
            result.addError(
                QStringLiteral("%1 — файл недоступен").arg(sourceInfo.fileName()));
            continue;
        }
        const auto suffix = sourceInfo.suffix();
        if (!supportedSuffix(suffix)) {
            result.addError(
                QStringLiteral("%1 — формат не поддерживается").arg(sourceInfo.fileName()));
            continue;
        }
        const QString outputDirectory = outputDirectoryFor(sourceInfo, location);
        if (outputDirectory.isEmpty()) {
            continue;
        }
        if (isJpegFormat(suffix.toLatin1())) {
            ImageInput file(sourcePath, cancelRequested);
            const auto status = file.prepare();
            if (status == ImageInput::Status::Cancelled) {
                break;
            }
            if (status != ImageInput::Status::Ready) {
                result.addError(QStringLiteral("%1 — %2").arg(sourceInfo.fileName(), inputErrorText(status)));
                continue;
            }
            QImageReader reader(&file);
            reader.setDecideFormatFromContent(true);
            if (file.isJpeg() && isJpegFormat(reader.format()) && !reader.size().isEmpty()) {
                // Output of an earlier run is not one of the user's pictures.
                if (reader.text(convertedFromKey).isEmpty()) {
                    ++result.alreadyJpegCount;
                }
                continue;
            }
        }

        if (!usableDirectory(sourceInfo, outputDirectory)) {
            result.addError(QStringLiteral("%1 — путь результата занят файлом или содержит ссылку")
                            .arg(sourceInfo.fileName()));
            continue;
        }
        const QString outputPath = outputPathFor(sourceInfo, outputDirectory, reserved, index, cancelRequested);
        if (isCancelled(cancelRequested)) {
            break;
        }
        if (outputPath.isEmpty()) {
            ++result.alreadyConvertedCount;
            continue;
        }
        result.items.append({absolute, outputPath, sourceInfo.size(), FileStamp::read(absolute)});
    }
    return result;
}

ConversionResult ImageConverter::convert(
    const QString &sourcePath,
    const QString &outputPath,
    const std::atomic_bool *cancelRequested,
    const FileStamp &expectedSource)
{
    const ConversionResult cancelledResult {QStringLiteral("Отменено")};
    if (isCancelled(cancelRequested)) {
        return cancelledResult;
    }

    const QFileInfo input(sourcePath);
    const FileStamp version = FileStamp::read(sourcePath);
    if (expectedSource.valid && expectedSource != version) {
        return {QStringLiteral("Исходник изменился после поиска")};
    }
    ImageInput file(sourcePath, cancelRequested);
    const auto status = file.prepare();
    if (status != ImageInput::Status::Ready) {
        return {inputErrorText(status)};
    }
    HashedInput data(file, cancelRequested);
    const auto header = file.peek(62);
    const bool stream = file.isPng() && PngRows::supported(header);
    const auto webp = WebpImage::probe(header);
    // For large PNGs the header probe must not consume any fingerprint bytes.
    // The row decoder feeds the hash from byte zero after the size check.
    QImageReader reader(file.isPng() && !stream ? static_cast<QIODevice *>(&data) : &file);
    reader.setDecideFormatFromContent(true);
    reader.setAutoTransform(true);

    const QSize encodedSize = webp.size.isEmpty() ? reader.size() : webp.size;
    if (encodedSize.isEmpty()) {
        return {readErrorText(reader.error())};
    }
    if (qint64(encodedSize.width()) * encodedSize.height() > maximumInputPixels) {
        return {QStringLiteral("Размер изображения превышает 250 Мпикс")};
    }
    if (encodedSize.width() > maximumJpegSide || encodedSize.height() > maximumJpegSide) {
        return {QStringLiteral("Для JPEG допустимо не более 65 500 пикселей по стороне")};
    }

    // The animation feature bit is meaningful even when the plugin only
    // exposes one readable frame. Keep the original in that case too.
    const bool webpHeader = header.startsWith("RIFF") && header.mid(8, 4) == "WEBP";
    const bool animatedWebp = webpHeader && header.size() > 20
        && header.mid(12, 4) == "VP8X" && (header.at(20) & 0x02);
    const bool animated = file.animatedPng() || animatedWebp
        || (webp.size.isEmpty() && reader.supportsAnimation() && reader.imageCount() > 1);
    if (file.isJpeg()) {
        // A JPEG with a misleading extension can reach the converter. Never
        // recycle it on the basis of an image recovered with missing rows.
        const auto position = file.pos();
        if (!completeJpeg(file, encodedSize, cancelRequested) || !file.seek(position)) {
            return isCancelled(cancelRequested) ? cancelledResult
                : ConversionResult {QStringLiteral("JPEG повреждён или записан не полностью")};
        }
    }
    if (isCancelled(cancelRequested)) {
        return cancelledResult;
    }
    PngRows rows;
    QImage source;
    if (stream) {
        if (!file.seek(0) || !rows.begin(data, encodedSize)) {
            return isCancelled(cancelRequested) ? cancelledResult
                : ConversionResult {QStringLiteral("Не удалось прочитать PNG")};
        }
    } else {
        source = webp.size.isEmpty() ? reader.read()
            : webp.decode(data, encodedSize, cancelRequested, WebpImage::Output::Jpeg);
        if (source.isNull()) {
            return isCancelled(cancelRequested) ? cancelledResult
                : ConversionResult {webp.size.isEmpty() ? readErrorText(reader.error())
                                                        : QStringLiteral("Не удалось прочитать WebP")};
        }
        if (webp.size.isEmpty() || source.format() != QImage::Format_RGB888) {
            const auto error = prepareForJpeg(source, cancelRequested);
            if (!error.isEmpty()) {
                return {error};
            }
        }
    }
    const auto directory = QFileInfo(outputPath).absolutePath();
    if (!usableDirectory(input, directory, true)) {
        return {QStringLiteral("Не удалось создать папку для результата. Проверьте путь и ссылки.")};
    }
    AtomicOutput output(cancelRequested);
    if (!output.begin(outputPath)) {
        return {output.errorString()};
    }

    const bool optimize = qint64(encodedSize.width()) * encodedSize.height() <= maximumOptimizedPixels;
    const auto nameComment = [&] {
        return (convertedFromKey + QStringLiteral(": ") + input.fileName().simplified()).toUtf8();
    };
    qint64 digestOffset = -1;
    if (stream) {
        const auto error = encodePngJpeg(output, rows, nameComment(),
            digestKey.toLatin1() + ": ", optimize, cancelRequested, digestOffset);
        if (!error.isEmpty()) {
            return {error};
        }
    }
    const QString digest = data.finish();
    if (digest.size() != 64) {
        return isCancelled(cancelRequested) ? cancelledResult
            : ConversionResult {QStringLiteral("Не удалось проверить исходный файл")};
    }
    if (stream) {
        if (!output.fillHeader(digestOffset, digest.toLatin1())) {
            return {output.errorString()};
        }
    } else if (!webp.size.isEmpty()) {
        const auto error = encodeWebpJpeg(output, source, nameComment(),
            digestKey.toLatin1() + ": " + digest.toLatin1(), optimize, cancelRequested);
        if (!error.isEmpty()) {
            return {error};
        }
    } else {
        QImageWriter writer(&output, "jpg");
        writer.setQuality(95);
        writer.setOptimizedWrite(optimize);
        writer.setText(convertedFromKey, input.fileName());
        writer.setText(digestKey, digest);
        if (!writer.write(source)) {
            return isCancelled(cancelRequested) ? cancelledResult
                : ConversionResult {QStringLiteral("Не удалось записать JPEG. %1").arg(output.errorString())};
        }
    }
    if (version.valid && !version.matches(sourcePath)) {
        return {QStringLiteral("Исходник изменился во время обработки")};
    }
    if (!usableDirectory(input, directory)) {
        return {QStringLiteral("Папка результата изменилась во время обработки")};
    }
    // Never replace a file that arrived between planning and saving.
    FileStamp published;
    if (!output.commit(input.lastModified(), &published)) {
        return {output.errorString()};
    }
    QString warning;
    if (animated) {
        warning = QStringLiteral("анимация, сохранён только первый кадр");
    } else if (!file.isPng() && !file.isJpeg() && !webpHeader) {
        // Qt can also decode e.g. a BMP named .png. Preserve that input
        // even when automatic recycling was requested for the usual formats.
        warning = QStringLiteral("внутренний формат файла отличается от PNG, JPEG и WebP");
    }
    return {{}, warning, published};
}
