#include "ImageConverter.h"
#include "RecycleBin.h"
#include "PngRows.h"
#include "PngSamples.h"
#include "WebpImage.h"

#include <QBuffer>
#include <QDir>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QImageWriter>
#include <QPainter>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

class TestImageConverter final : public QObject {
    Q_OBJECT

private slots:
    void alphaRowsPreserveRoundingAndPadding();
    void opaqueRowsPreserveRoundingAndPadding();
    void deepAndGrayPngRowsMatchQt();
    void packedWebpMatchesFullJpeg();
    void incrementalWebpPreservesTransparencyAndRejectsShortReads();
    void convertsPngToRealJpegWithoutResizing();
    void detectsContentInsteadOfTrustingExtension();
    void skipsExistingRealJpeg();
    void discoversSupportedImagesRecursively();
    void avoidsOverwritingExistingJpeg();
    void neverReplacesFilesCreatedAfterPlanning();
    void skipsSourcesConvertedOnEarlierRun();
    void cancelledConversionLeavesNoOutput();
    void cancelledScanStopsEarly();
    void convertsGrayscaleAndPaletteImages();
    void keepsSourceModificationTime();
    void writesIntoResultsFolder();
    void warnsWhenAnimationIsFlattened();
    void unusualInputMustNotBeRecycled();
    void animatedPngNeverLooksLikeAStill();
    void reportsReadErrorsInRussian();
    void rejectsImpossibleJpegBeforeDecoding();
    void detectsTruncatedCameraJpeg();
    void recyclingRequiresUnchangedSourceAndOutput();
    void changedSourceAndDamagedResultAreNotSkipped();
    void previousOutputWithPrematureEndMarkerIsNotTrusted();
    void resizedResultWithOriginalTagsDoesNotHideSource();
    void mislabeledJpegCannotPublishRecoveredPixels();
    void sourceMarkerMatchesIndependentDigest();
    void largePngPreservesPixelsAndFingerprint();
    void largePngMissingEndCannotPublish();
    void rejectsSourcesChangedAfterPlanning();
    void repeatedSelectionsAndGapsDoNotDuplicateOutput();
    void longConflictNamesRemainUsableAcrossRuns();
    void ignoresOnlyRootResultsAndRejectsEscapingPaths();
    void groupedOutputDoesNotFollowJunctions();
};

void TestImageConverter::opaqueRowsPreserveRoundingAndPadding()
{
    // A non-aligned source, all 16-bit values and both scalar tails.
    constexpr int count = 65536 + 7;
    QByteArray wide(count * 2 + 1, 0);
    QByteArray expected(count, 0);
    QByteArray rgb(count * 4 + 8, '!');
    auto *src = reinterpret_cast<uchar *>(wide.data() + 1);
    auto *pixels = reinterpret_cast<QRgb *>(rgb.data() + 4);
    for (int i = 0; i < count; ++i) {
        const auto value = quint16(i * 755);
        qToBigEndian<quint16>(value, src + i * 2);
        const int gray = (int(value) + 128) / 257;
        expected[i] = char(gray);
        pixels[i] = qRgb(gray, gray, gray);
    }
    QByteArray bytes(count + 2, '!');
    PngSamples::decodeSamples16(src, reinterpret_cast<uchar *>(bytes.data() + 1), count);
    QCOMPARE(bytes, '!' + expected + '!');
    QByteArray out(rgb.size(), '!');
    auto *line = reinterpret_cast<uchar *>(out.data() + 4);
    PngSamples::expandGray<true>(src, line, count);
    QCOMPARE(out, rgb);
    out.fill('!');
    out.replace(4, count, expected);
    line = reinterpret_cast<uchar *>(out.data() + 4);
    PngSamples::expandGray<false>(line, line, count);
    QCOMPARE(out, rgb);
}

void TestImageConverter::alphaRowsPreserveRoundingAndPadding()
{
    // One-pixel offset, unaligned rows and every possible 8-bit (value, alpha)
    // pair. Three additional pixels exercise the scalar tail.
    constexpr int width = 256 * 256 + 3;
    QByteArray bytes(4 * (width + 2), '!');
    QByteArray wide(8 * width, 0);
    QImage expected(width, 1, QImage::Format_ARGB32_Premultiplied);
    QImage full(width, 1, QImage::Format_RGBA64);
    auto *raw = reinterpret_cast<uchar *>(bytes.data() + 4);
    auto *rgba = reinterpret_cast<QRgba64 *>(full.bits());
    auto *pixels = reinterpret_cast<QRgb *>(expected.bits());
    for (int i = 0; i < width; ++i) {
        const int v = i & 255;
        const int a = (i >> 8) & 255;
        raw[4 * i] = uchar(v);
        raw[4 * i + 1] = uchar(255 - v);
        raw[4 * i + 2] = uchar(v ^ a);
        raw[4 * i + 3] = uchar(a);
        pixels[i] = qPremultiply(qRgba(v, 255 - v, v ^ a, a));
        rgba[i] = QRgba64::fromRgba64(quint16(i * 755), quint16(65535 - i),
                                      quint16(i * 13), quint16(i));
    }
    const auto preserved = [&] {
        return bytes.startsWith("!!!!") && bytes.endsWith("!!!!");
    };
    PngSamples::decodeRgba8(raw, width);
    QVERIFY(preserved());
    QCOMPARE(bytes.mid(4, width * 4),
             QByteArray::fromRawData(reinterpret_cast<const char *>(expected.constBits()), width * 4));

    qToBigEndian<quint16>(full.constBits(), width * 4, wide.data());
    PngSamples::decodeRgba16(reinterpret_cast<const uchar *>(wide.constData()), raw, width);
    QVERIFY(preserved());
    const auto reference = full.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QCOMPARE(bytes.mid(4, width * 4),
             QByteArray::fromRawData(reinterpret_cast<const char *>(reference.constBits()), width * 4));
}

void TestImageConverter::deepAndGrayPngRowsMatchQt()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QImage photo(1303, 781, QImage::Format_RGBA64);
    for (int y = 0; y < photo.height(); ++y) {
        auto *row = reinterpret_cast<QRgba64 *>(photo.scanLine(y));
        for (int x = 0; x < photo.width(); ++x) {
            row[x] = QRgba64::fromRgba64(quint16(x * 91 + y * 7), quint16(y * 103 + x * 4),
                                         quint16(x * 11 + y * 17), quint16(x * 61 + y * 21));
        }
    }
    for (const auto format : {QImage::Format_RGBA64, QImage::Format_RGBX64, QImage::Format_RGB888,
                              QImage::Format_Grayscale16, QImage::Format_Grayscale8}) {
        const auto path = directory.filePath(QString::number(format) + ".png");
        QVERIFY(photo.convertToFormat(format).save(path));
        QFile input(path);
        QVERIFY(input.open(QIODevice::ReadOnly));
        QVERIFY(PngRows::supported(input.peek(62)));
        PngRows rows;
        QVERIFY(rows.begin(input, photo.size()));
        QCOMPARE(rows.hasAlpha(), format == QImage::Format_RGBA64);
        const auto decoded = rows.rowFormat();
        QCOMPARE(decoded == QImage::Format_Grayscale8, format == QImage::Format_Grayscale8);
        QCOMPARE(decoded == QImage::Format_RGB888, format == QImage::Format_RGB888 || format == QImage::Format_RGBX64);
        const auto reference = QImage(path).convertToFormat(decoded);
        QCOMPARE(reference.size(), photo.size());
        QImage line(photo.width(), 1, decoded);
        const auto count = photo.width() * reference.depth() / 8;
        for (int y = 0; y < photo.height(); ++y) {
            QVERIFY(rows.read(line.bits()));
            QCOMPARE(QByteArray::fromRawData(reinterpret_cast<const char *>(line.constBits()), count),
                     QByteArray::fromRawData(reinterpret_cast<const char *>(reference.constScanLine(y)), count));
        }
        QVERIFY(!rows.read(line.bits()));
    }
}

void TestImageConverter::packedWebpMatchesFullJpeg()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QImage photo(723, 401, QImage::Format_RGB32);
    QRandomGenerator random(41);
    for (int y = 0; y < photo.height(); ++y) {
        auto *line = reinterpret_cast<QRgb *>(photo.scanLine(y));
        for (int x = 0; x < photo.width(); ++x) {
            line[x] = random.generate() | 0xff000000u;
        }
    }

    for (int quality : {85, 100}) {
        const auto name = QStringLiteral("📷 фото  %1.webp").arg(quality);
        const auto path = directory.filePath(name);
        const auto target = path + ".jpg";
        QVERIFY(photo.save(path, "WEBP", quality));
        QFile input(path);
        QVERIFY(input.open(QIODevice::ReadOnly));
        const auto webp = WebpImage::probe(input.peek(62));
        QVERIFY(!webp.alpha);
        const auto packed = webp.decode(input, photo.size(), nullptr, WebpImage::Output::Jpeg);
        QCOMPARE(packed.format(), QImage::Format_RGB888);
        QVERIFY(input.seek(0));
        const auto full = webp.decode(input, photo.size(), nullptr);
        QCOMPARE(packed.convertToFormat(QImage::Format_RGB32), full);
        QVERIFY(input.seek(0));
        const auto digest = QCryptographicHash::hash(
            name.toCaseFolded().toUtf8() + '\0' + input.readAll(), QCryptographicHash::Sha256);
        input.close();
        const auto result = ImageConverter::convert(path, target);
        QVERIFY2(result.ok(), qPrintable(result.error));
        QByteArray expected;
        QBuffer buffer(&expected);
        QVERIFY(buffer.open(QIODevice::WriteOnly));
        QImageWriter writer(&buffer, "jpg");
        writer.setQuality(95);
        writer.setOptimizedWrite(true);
        writer.setText("ConvertedFrom", name);
        writer.setText("ConvertedSHA256", QString::fromLatin1(digest.toHex()));
        QVERIFY(writer.write(full));
        QFile output(target);
        QVERIFY(output.open(QIODevice::ReadOnly));
        QCOMPARE(output.readAll(), expected);
    }
}

void TestImageConverter::incrementalWebpPreservesTransparencyAndRejectsShortReads()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QImage photo(723, 401, QImage::Format_ARGB32);
    QRandomGenerator random(41);
    for (int y = 0; y < photo.height(); ++y) {
        auto *line = reinterpret_cast<QRgb *>(photo.scanLine(y));
        for (int x = 0; x < photo.width(); ++x) {
            line[x] = random.generate();
        }
    }
    for (int quality : {85, 100}) {
        const auto path = directory.filePath(QString::number(quality) + ".webp");
        QVERIFY(photo.save(path, "WEBP", quality));
        QFile input(path);
        QVERIFY(input.open(QIODevice::ReadOnly));
        const auto webp = WebpImage::probe(input.peek(62));
        QCOMPARE(webp.size, photo.size());
        QVERIFY(webp.alpha);
        const auto decoded = webp.decode(input, photo.size(), nullptr);
        QCOMPARE(decoded, QImage(path).convertToFormat(QImage::Format_ARGB32));
        QVERIFY(input.seek(0));
        QCOMPARE(webp.decode(input, photo.size(), nullptr, WebpImage::Output::Jpeg), decoded);
        QVERIFY(input.seek(0));
        const auto reduced = webp.decode(input, {240, 133}, nullptr);
        QCOMPARE(reduced.size(), QSize(240, 133));
        QVERIFY(reduced.hasAlphaChannel());
        const std::atomic_bool cancelled {true};
        QVERIFY(input.seek(0));
        QVERIFY(webp.decode(input, photo.size(), &cancelled).isNull());
        QCOMPARE(input.pos(), qint64(0));
        input.close();
        QVERIFY(input.resize(input.size() / 2));
        QVERIFY(input.open(QIODevice::ReadOnly));
        QVERIFY(webp.decode(input, photo.size(), nullptr).isNull());
    }
}

void TestImageConverter::convertsPngToRealJpegWithoutResizing()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());

    QImage source(12, 8, QImage::Format_ARGB32);
    source.fill(Qt::transparent);
    source.setPixelColor(6, 4, Qt::red);
    const QString sourcePath = temporary.filePath(QStringLiteral("product.png"));
    QVERIFY(source.save(sourcePath, "PNG"));

    const ConversionPlan plan = ImageConverter::plan({sourcePath});
    QCOMPARE(plan.items.size(), 1);
    const ConversionResult result = ImageConverter::convert(
        plan.items[0].sourcePath,
        plan.items[0].outputPath);
    QVERIFY2(result.ok(), qPrintable(result.error));
    QVERIFY(QFileInfo::exists(sourcePath));
    QCOMPARE(QImageReader::imageFormat(plan.items[0].outputPath).toLower(), QByteArray("jpeg"));

    const QImage converted(plan.items[0].outputPath);
    QCOMPARE(converted.size(), source.size());
    QVERIFY(converted.pixelColor(0, 0).red() > 245);
    QVERIFY(converted.pixelColor(0, 0).green() > 245);
    QVERIFY(converted.pixelColor(0, 0).blue() > 245);
}

void TestImageConverter::detectsContentInsteadOfTrustingExtension()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());

    QImage source(9, 7, QImage::Format_RGB32);
    source.fill(Qt::blue);
    const QString fakeJpeg = temporary.filePath(QStringLiteral("fake.jpg"));
    QVERIFY(source.save(fakeJpeg, "PNG"));
    QCOMPARE(QImageReader::imageFormat(fakeJpeg), QByteArray("png"));

    const ConversionPlan plan = ImageConverter::plan({fakeJpeg});
    QCOMPARE(plan.items.size(), 1);
    QVERIFY(plan.items[0].outputPath.endsWith(QStringLiteral("fake_converted.jpg")));
    const ConversionResult result = ImageConverter::convert(
        plan.items[0].sourcePath,
        plan.items[0].outputPath);
    QVERIFY2(result.ok(), qPrintable(result.error));
    QCOMPARE(QImageReader::imageFormat(plan.items[0].outputPath).toLower(), QByteArray("jpeg"));
}

void TestImageConverter::skipsExistingRealJpeg()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());

    QImage source(10, 10, QImage::Format_RGB32);
    source.fill(Qt::green);
    const QString jpegPath = temporary.filePath(QStringLiteral("ready.jpg"));
    QVERIFY(source.save(jpegPath, "JPG"));
    QCOMPARE(QImageReader::imageFormat(jpegPath), QByteArray("jpeg"));

    const ConversionPlan plan = ImageConverter::plan({jpegPath});
    QCOMPARE(plan.items.size(), 0);
    QCOMPARE(plan.alreadyJpegCount, 1);

    const QString jpegExtensionPath = temporary.filePath(QStringLiteral("photo.JPEG"));
    QVERIFY(source.save(jpegExtensionPath, "JPG"));
    const ConversionPlan jpegExtensionPlan = ImageConverter::plan({jpegExtensionPath});
    QCOMPARE(jpegExtensionPlan.items.size(), 0);
    QCOMPARE(jpegExtensionPlan.alreadyJpegCount, 1);
}

void TestImageConverter::discoversSupportedImagesRecursively()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    QDir root(temporary.path());
    QVERIFY(root.mkdir(QStringLiteral("nested")));

    QImage source(6, 4, QImage::Format_RGB32);
    source.fill(Qt::yellow);
    QVERIFY(source.save(root.filePath(QStringLiteral("top.WEBP")), "WEBP"));
    QVERIFY(source.save(root.filePath(QStringLiteral("nested/lower.JPEG")), "JPG"));
    QFile text(root.filePath(QStringLiteral("nested/note.txt")));
    QVERIFY(text.open(QIODevice::WriteOnly));
    text.write("not an image");
    text.close();

    const QStringList files = ImageConverter::discoverImages(temporary.path());
    QCOMPARE(files.size(), 2);
    QVERIFY(files[0].endsWith(QStringLiteral("lower.JPEG"))
        || files[1].endsWith(QStringLiteral("lower.JPEG")));
}

void TestImageConverter::avoidsOverwritingExistingJpeg()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());

    QImage source(10, 10, QImage::Format_RGB32);
    source.fill(Qt::magenta);
    const QString pngPath = temporary.filePath(QStringLiteral("item.png"));
    const QString jpegPath = temporary.filePath(QStringLiteral("item.jpg"));
    QVERIFY(source.save(pngPath, "PNG"));
    QVERIFY(source.save(jpegPath, "JPG"));

    const ConversionPlan plan = ImageConverter::plan({jpegPath, pngPath});
    QCOMPARE(plan.alreadyJpegCount, 1);
    QCOMPARE(plan.items.size(), 1);
    QVERIFY(plan.items[0].outputPath.endsWith(QStringLiteral("item_converted.jpg")));
}

void TestImageConverter::neverReplacesFilesCreatedAfterPlanning()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("source.png"));
    QImage source(12, 8, QImage::Format_RGB32);
    source.fill(Qt::cyan);
    QVERIFY(source.save(path));
    const auto plan = ImageConverter::plan({path});
    QCOMPARE(plan.items.size(), 1);
    QFile other(plan.items.first().outputPath);
    QVERIFY(other.open(QIODevice::NewOnly | QIODevice::WriteOnly));
    other.write("not our file");
    other.close();
    QVERIFY(!ImageConverter::convert(path, other.fileName()).ok());
    QVERIFY(other.open(QIODevice::ReadOnly));
    QCOMPARE(other.readAll(), QByteArray("not our file"));
    QVERIFY(!ImageConverter::convert(path, path).ok());
    QCOMPARE(QImageReader::imageFormat(path), QByteArray("png"));
}

void TestImageConverter::skipsSourcesConvertedOnEarlierRun()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());

    QImage source(10, 10, QImage::Format_RGB32);
    source.fill(Qt::cyan);
    const QString pngPath = temporary.filePath(QStringLiteral("снимок.png"));
    const QString webpPath = temporary.filePath(QStringLiteral("снимок.webp"));
    QVERIFY(source.save(pngPath, "PNG"));
    QVERIFY(source.save(webpPath, "WEBP"));

    const ConversionPlan first = ImageConverter::plan({pngPath, webpPath});
    QCOMPARE(first.items.size(), 2);
    for (const ConversionPlanItem &item : first.items) {
        const ConversionResult result = ImageConverter::convert(item.sourcePath, item.outputPath);
        QVERIFY2(result.ok(), qPrintable(result.error));
    }

    const QStringList secondRunFiles = ImageConverter::discoverImages(temporary.path());
    QCOMPARE(secondRunFiles.size(), 4);
    const ConversionPlan second = ImageConverter::plan(secondRunFiles);
    QCOMPARE(second.items.size(), 0);
    QCOMPARE(second.alreadyConvertedCount, 2);
    QCOMPARE(second.alreadyJpegCount, 0);
}

void TestImageConverter::cancelledConversionLeavesNoOutput()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());

    QImage source(10, 10, QImage::Format_RGB32);
    source.fill(Qt::red);
    const QString pngPath = temporary.filePath(QStringLiteral("cancel.png"));
    QVERIFY(source.save(pngPath, "PNG"));
    const QString outputPath = temporary.filePath(QStringLiteral("cancel.jpg"));

    const std::atomic_bool cancelRequested {true};
    const ConversionResult result = ImageConverter::convert(pngPath, outputPath, &cancelRequested);
    QVERIFY(!result.ok());
    QVERIFY(!QFileInfo::exists(outputPath));
}

void TestImageConverter::animatedPngNeverLooksLikeAStill()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    // Two 4x4 frames, red then blue. Qt 5 only exposes the default frame.
    const auto png = QByteArray::fromBase64(
        "iVBORw0KGgoAAAANSUhEUgAAAAQAAAAECAIAAAAmkwkpAAAACGFjVEwAAAACAAAAAPONk3AAAAAaZmNUTAAAAAAAAAAE"
        "AAAABAAAAAAAAAAAAAEABQAAXC5E3AAAABBJREFUeJxj+M/AAEcMxHEArpMP8dBfI54AAAAaZmNUTAAAAAEAAAAEAAAA"
        "BAAAAAAAAAAAAAEABQAAx12uCAAAABRmZEFUAAAAAnicY2Bg+I+EiOIAAI6zD/HRsaGzAAAAAElFTkSuQmCC");
    QFile input(directory.filePath(QStringLiteral("animated.png")));
    QVERIFY(input.open(QIODevice::WriteOnly));
    QCOMPARE(input.write(png), qint64(png.size()));
    input.close();
    const auto result = ImageConverter::convert(input.fileName(), directory.filePath("frame.jpg"));
    QVERIFY2(result.ok(), qPrintable(result.error));
    QVERIFY(result.warning.contains(QStringLiteral("анимация")));
}

void TestImageConverter::unusualInputMustNotBeRecycled()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QImage photo(20, 10, QImage::Format_RGB32);
    photo.fill(Qt::cyan);
    const auto source = directory.filePath("renamed.png");
    QVERIFY(photo.save(source, "BMP"));
    const auto result = ImageConverter::convert(source, directory.filePath("renamed.jpg"));
    QVERIFY2(result.ok(), qPrintable(result.error));
    QVERIFY(!result.warning.isEmpty());
    QVERIFY(QFileInfo::exists(source));
}

void TestImageConverter::warnsWhenAnimationIsFlattened()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());

    // Two 4x4 frames made with img2webp; Qt cannot write animated WebP itself.
    const QByteArray animatedWebp = QByteArray::fromBase64(
        "UklGRoQAAABXRUJQVlA4WAoAAAACAAAAAwAAAwAAQU5JTQYAAAD/////AABBTk1GKAAAAAAAAAAAAAMAAAMAAGQAAAJW"
        "UDhMDwAAAC8DwAAABxD9j/4HIqL/AQBBTk1GKAAAAAAAAAAAAAMAAAMAAGQAAABWUDhMDwAAAC8DwAAABxDR//4HIqL/AQA=");
    const QString animatedPath = temporary.filePath(QStringLiteral("anim.webp"));
    QFile file(animatedPath);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(animatedWebp);
    file.close();

    const ConversionResult animated = ImageConverter::convert(
        animatedPath, temporary.filePath(QStringLiteral("anim.jpg")));
    QVERIFY2(animated.ok(), qPrintable(animated.error));
    QVERIFY(!animated.warning.isEmpty());

    // Even one decodable frame can be stored in an animation container.
    // Do not infer the original is disposable from the frame count alone.
    auto oneFrame = animatedWebp.left(animatedWebp.lastIndexOf("ANMF"));
    oneFrame[4] = char(oneFrame.size() - 8);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write(oneFrame), qint64(oneFrame.size()));
    file.close();
    const auto one = ImageConverter::convert(animatedPath, temporary.filePath("one.jpg"));
    QVERIFY(!one.ok() || !one.warning.isEmpty());

    QImage still(4, 4, QImage::Format_RGB32);
    still.fill(Qt::red);
    const QString stillPath = temporary.filePath(QStringLiteral("still.webp"));
    QVERIFY(still.save(stillPath, "WEBP"));
    const ConversionResult single = ImageConverter::convert(
        stillPath, temporary.filePath(QStringLiteral("still.jpg")));
    QVERIFY2(single.ok(), qPrintable(single.error));
    QVERIFY(single.warning.isEmpty());
}

void TestImageConverter::reportsReadErrorsInRussian()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());

    const QString brokenPath = temporary.filePath(QStringLiteral("broken.png"));
    QFile broken(brokenPath);
    QVERIFY(broken.open(QIODevice::WriteOnly));
    broken.write("not an image");
    broken.close();

    const ConversionResult result = ImageConverter::convert(
        brokenPath, temporary.filePath(QStringLiteral("broken.jpg")));
    QCOMPARE(result.error, QStringLiteral("Файл повреждён или не является изображением"));
}

void TestImageConverter::cancelledScanStopsEarly()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());

    QImage source(4, 4, QImage::Format_RGB32);
    source.fill(Qt::gray);
    const QString pngPath = temporary.filePath(QStringLiteral("scan.png"));
    QVERIFY(source.save(pngPath, "PNG"));

    const std::atomic_bool cancelRequested {true};
    QVERIFY(ImageConverter::discoverImages(temporary.path(), &cancelRequested).isEmpty());
    QVERIFY(ImageConverter::plan({pngPath}, {}, &cancelRequested).items.isEmpty());
    QCOMPARE(ImageConverter::plan({pngPath}).items.size(), 1);
}

void TestImageConverter::convertsGrayscaleAndPaletteImages()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());

    QImage gray(6, 6, QImage::Format_Grayscale8);
    gray.fill(128);
    const QImage palette = QImage(6, 6, QImage::Format_RGB32).convertToFormat(QImage::Format_Indexed8);
    const QString grayPath = temporary.filePath(QStringLiteral("gray.png"));
    const QString palettePath = temporary.filePath(QStringLiteral("palette.png"));
    QVERIFY(gray.save(grayPath, "PNG"));
    QVERIFY(palette.save(palettePath, "PNG"));

    const ConversionPlan plan = ImageConverter::plan({grayPath, palettePath});
    QCOMPARE(plan.items.size(), 2);
    for (const ConversionPlanItem &item : plan.items) {
        const ConversionResult result = ImageConverter::convert(item.sourcePath, item.outputPath);
        QVERIFY2(result.ok(), qPrintable(result.error));
        const QImage converted(item.outputPath);
        QCOMPARE(converted.size(), QSize(6, 6));
    }
    QVERIFY(QImage(plan.items[0].outputPath).isGrayscale());
    QVERIFY(qAbs(qGray(QImage(plan.items[0].outputPath).pixel(3, 3)) - 128) <= 2);
}

void TestImageConverter::keepsSourceModificationTime()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());

    const QString sourcePath = temporary.filePath(QStringLiteral("old.png"));
    QVERIFY(QImage(4, 4, QImage::Format_RGB32).save(sourcePath, "PNG"));
    const QDateTime sourceTime(QDate(2019, 6, 1), QTime(12, 30, 0));
    QFile source(sourcePath);
    QVERIFY(source.open(QIODevice::ReadWrite));
    QVERIFY(source.setFileTime(sourceTime, QFileDevice::FileModificationTime));
    source.close();

    const ConversionPlan plan = ImageConverter::plan({sourcePath});
    QCOMPARE(plan.items.size(), 1);
    const ConversionResult result = ImageConverter::convert(sourcePath, plan.items[0].outputPath);
    QVERIFY2(result.ok(), qPrintable(result.error));
    QCOMPARE(QFileInfo(plan.items[0].outputPath).lastModified(), sourceTime);
}

void TestImageConverter::writesIntoResultsFolder()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    QDir root(temporary.path());
    QVERIFY(root.mkdir(QStringLiteral("sub")));
    QImage source(4, 4, QImage::Format_RGB32);
    source.fill(Qt::darkGreen);
    QVERIFY(source.save(root.filePath(QStringLiteral("a.png")), "PNG"));
    QVERIFY(source.save(root.filePath(QStringLiteral("sub/a.png")), "PNG"));

    const OutputLocation folderMode {QStringLiteral("JPG"), temporary.path()};
    const ConversionPlan first = ImageConverter::plan(
        ImageConverter::discoverImages(temporary.path()), folderMode);
    QCOMPARE(first.items.size(), 2);
    QCOMPARE(first.items[0].outputPath, root.filePath(QStringLiteral("JPG/a.jpg")));
    QCOMPARE(first.items[1].outputPath, root.filePath(QStringLiteral("JPG/sub/a.jpg")));
    for (const ConversionPlanItem &item : first.items) {
        const ConversionResult result = ImageConverter::convert(item.sourcePath, item.outputPath);
        QVERIFY2(result.ok(), qPrintable(result.error));
    }

    const ConversionPlan second = ImageConverter::plan(
        ImageConverter::discoverImages(temporary.path()), folderMode);
    QCOMPARE(second.items.size(), 0);
    QCOMPARE(second.alreadyConvertedCount, 2);
    QCOMPARE(second.alreadyJpegCount, 0);

    const OutputLocation imageMode {QStringLiteral("JPG"), {}};
    const ConversionPlan single = ImageConverter::plan({root.filePath(QStringLiteral("sub/a.png"))}, imageMode);
    QCOMPARE(single.alreadyConvertedCount, 0);
    QCOMPARE(single.items.size(), 1);
    QCOMPARE(single.items[0].outputPath, root.filePath(QStringLiteral("sub/JPG/a.jpg")));
}

void TestImageConverter::detectsTruncatedCameraJpeg()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QImage photo(128, 128, QImage::Format_RGB32);
    photo.fill(Qt::green);
    const QString path = directory.filePath(QStringLiteral("camera.jpg"));
    QVERIFY(photo.save(path));
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadWrite));
    // APP2 simulates a thumbnail containing its own end marker.
    QByteArray bytes = file.readAll();
    bytes.insert(2, QByteArray::fromHex("ffe20006ffd8ffd9"));
    bytes.append("appended movie");
    QVERIFY(file.resize(0));
    QVERIFY(file.seek(0));
    QCOMPARE(file.write(bytes), qint64(bytes.size()));
    file.close();
    QCOMPARE(ImageConverter::plan({path}).alreadyJpegCount, 1);
    QVERIFY(file.resize(bytes.lastIndexOf(QByteArray::fromHex("ffd9")) - 4));
    const auto plan = ImageConverter::plan({path});
    QCOMPARE(plan.alreadyJpegCount, 0);
    QCOMPARE(plan.errorCount, 1);
    const QString output = directory.filePath(QStringLiteral("out.jpg"));
    QVERIFY(!ImageConverter::convert(path, output).ok());
    QVERIFY(!QFileInfo::exists(output));
}

void TestImageConverter::rejectsImpossibleJpegBeforeDecoding()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString output = directory.filePath(QStringLiteral("result.jpg"));
    QFile file(directory.filePath(QStringLiteral("huge.png")));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(QByteArray::fromBase64(
        "iVBORw0KGgoAAAANSUhEUgAATiAAAE4gCAIAAABsEtFuAAAADElEQVR4nGNgYGAAAAAEAAH2FzhVAAAAAElFTkSuQmCC"));
    file.close();
    const auto huge = ImageConverter::convert(file.fileName(), output);
    QVERIFY2(huge.error.contains(QStringLiteral("250 Мпикс")), qPrintable(huge.error));
    QImage strip(65'501, 2, QImage::Format_RGB32);
    strip.fill(Qt::white);
    QVERIFY(strip.save(file.fileName()));
    const auto wide = ImageConverter::convert(file.fileName(), output);
    QVERIFY(wide.error.contains(QStringLiteral("65 500")));
    QVERIFY(!QFileInfo::exists(output));
}

void TestImageConverter::recyclingRequiresUnchangedSourceAndOutput()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QImage source(12, 8, QImage::Format_RGB32);
    source.fill(Qt::cyan);
    const auto path = directory.filePath(QStringLiteral("source.png"));
    QVERIFY(source.save(path));
    const auto plan = ImageConverter::plan({path});
    QCOMPARE(plan.items.size(), 1);
    const auto &item = plan.items.first();
    const auto result = ImageConverter::convert(path, item.outputPath);
    QVERIFY(result.ok());
    QVERIFY(result.published.matches(item.outputPath));
    const RecycleRequest request {item, result.published};
    QVERIFY(request.unchanged());
    const std::atomic_bool cancelled {true};
    QVERIFY(!request.recycle(cancelled));
    QVERIFY(QFileInfo::exists(path));
    QVERIFY(QFile::rename(path, directory.filePath(QStringLiteral("original.png"))));
    QVERIFY(source.save(path));
    QVERIFY(!request.unchanged());
    const std::atomic_bool running {false};
    QVERIFY(!request.recycle(running));
    QVERIFY(QFileInfo::exists(path));
    RecycleRequest current = request;
    current.item.version = FileStamp::read(path);
    QVERIFY(current.unchanged());
    QVERIFY(QFile::rename(item.outputPath, directory.filePath(QStringLiteral("moved.jpg"))));
    QVERIFY(!current.unchanged());
    QVERIFY(!current.recycle(running));
    QVERIFY(QFileInfo::exists(path));
}

void TestImageConverter::sourceMarkerMatchesIndependentDigest()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QImage photo(529, 479, QImage::Format_RGB32);
    QRandomGenerator random(781);
    for (int y = 0; y < photo.height(); ++y) {
        auto *line = reinterpret_cast<QRgb *>(photo.scanLine(y));
        for (int x = 0; x < photo.width(); ++x) {
            line[x] = 0xff000000u | random.generate();
        }
    }
    for (const auto &ext : {QStringLiteral("png"), QStringLiteral("webp"), QStringLiteral("jpg")}) {
        const QString name = QStringLiteral("ФОТО 50%.") + ext;
        const QString source = directory.filePath(name);
        const QString result = directory.filePath(ext + QStringLiteral("-copy.jpg"));
        QVERIFY(photo.save(source));
        QFile input(source);
        if (ext == QStringLiteral("png")) {
            QVERIFY(input.open(QIODevice::Append));
            QCOMPARE(input.write(QByteArray(65000, 't')), qint64(65000));
            input.close();
        }
        QVERIFY(input.open(QIODevice::ReadOnly));
        const QByteArray expected = QCryptographicHash::hash(
            name.toCaseFolded().toUtf8() + '\0' + input.readAll(), QCryptographicHash::Sha256);
        input.close();
        const auto conversion = ImageConverter::convert(source, result);
        QVERIFY2(conversion.ok(), qPrintable(conversion.error));
        QImageReader reader(result);
        QCOMPARE(reader.size(), photo.size());
        QCOMPARE(reader.text(QStringLiteral("ConvertedSHA256")), QString::fromLatin1(expected.toHex()));
    }
}

void TestImageConverter::largePngPreservesPixelsAndFingerprint()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    for (auto format : {QImage::Format_RGB32, QImage::Format_ARGB32}) {
        QImage photo(1501, 773, format);
        const int density = photo.hasAlphaChannel() ? 11811 : 3000;
        photo.setDotsPerMeterX(density);
        photo.setDotsPerMeterY(density);
        QRandomGenerator random(41);
        for (int y = 0; y < photo.height(); ++y) {
            auto *pixels = reinterpret_cast<QRgb *>(photo.scanLine(y));
            for (int x = 0; x < photo.width(); ++x) {
                pixels[x] = random.generate() | (photo.hasAlphaChannel() ? 0u : 0xff000000u);
            }
        }
        const auto name = QStringLiteral("📷 фото  %1_") + QString::number(format) + ".png";
        const auto path = directory.filePath(name);
        QVERIFY(photo.save(path));
        QFile input(path);
        QVERIFY(input.open(QIODevice::Append));
        QCOMPARE(input.write(QByteArray(65000, 't')), qint64(65000));
        input.close();
        QVERIFY(input.open(QIODevice::ReadOnly));
        QVERIFY(PngRows::supported(input.peek(62)));
        const auto digest = QCryptographicHash::hash(
            name.toCaseFolded().toUtf8() + '\0' + input.readAll(), QCryptographicHash::Sha256);
        input.close();
        const auto plan = ImageConverter::plan({path});
        QCOMPARE(plan.items.size(), 1);
        const auto output = plan.items.first().outputPath;
        const auto result = ImageConverter::convert(path, output);
        QVERIFY2(result.ok(), qPrintable(result.error));
        QVERIFY(result.published.matches(output));
        QImageReader reader(output);
        QCOMPARE(reader.size(), photo.size());
        QCOMPARE(reader.text("ConvertedFrom"), name.simplified());
        QCOMPARE(reader.text("ConvertedSHA256"), QString::fromLatin1(digest.toHex()));
        QCOMPARE(ImageConverter::plan({path}).alreadyConvertedCount, 1);
        QImage white(photo.size(), QImage::Format_RGB32);
        white.fill(Qt::white);
        white.setDotsPerMeterX(photo.dotsPerMeterX());
        white.setDotsPerMeterY(photo.dotsPerMeterY());
        QPainter painter(&white);
        painter.drawImage(0, 0, photo);
        painter.end();
        const auto reference = directory.filePath(QString::number(format) + "-reference.jpg");
        QImageWriter writer(reference, "jpg");
        writer.setQuality(95);
        writer.setOptimizedWrite(true);
        QVERIFY(writer.write(white));
        const QImage actual(output), expected(reference);
        QCOMPARE(actual, expected);
        QCOMPARE(actual.dotsPerMeterX(), expected.dotsPerMeterX());
        QCOMPARE(actual.dotsPerMeterY(), expected.dotsPerMeterY());
    }
}

void TestImageConverter::largePngMissingEndCannotPublish()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QImage photo(1501, 773, QImage::Format_RGB32);
    photo.fill(Qt::red);
    const auto source = directory.filePath("truncated.png");
    QVERIFY(photo.save(source));
    QVERIFY(QFile::resize(source, QFileInfo(source).size() - 12));
    const auto result = ImageConverter::convert(source, directory.filePath("truncated.jpg"));
    QVERIFY(!result.ok());
    QVERIFY(!result.published.valid);
    QCOMPARE(QDir(directory.path()).entryList(QDir::Files | QDir::Hidden), QStringList {"truncated.png"});
}

void TestImageConverter::rejectsSourcesChangedAfterPlanning()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("version.png");
    QImage photo(20, 10, QImage::Format_RGB32);
    photo.fill(Qt::cyan);
    QVERIFY(photo.save(path));
    const auto plan = ImageConverter::plan({path});
    QCOMPARE(plan.items.size(), 1);
    const auto &item = plan.items.first();
    QVERIFY(QFile::rename(path, directory.filePath("previous.png")));
    QVERIFY(photo.save(path));
    const auto result = ImageConverter::convert(path, item.outputPath, nullptr, item.version);
    QVERIFY(!result.ok());
    QVERIFY(result.error.contains(QStringLiteral("изменился")));
    QVERIFY(!QFileInfo::exists(item.outputPath));
}

void TestImageConverter::changedSourceAndDamagedResultAreNotSkipped()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QImage source(12, 9, QImage::Format_RGB32);
    source.fill(Qt::red);
    const auto path = directory.filePath(QStringLiteral("фото  %1.png"));
    QVERIFY(source.save(path));
    const auto stamp = QFileInfo(path).lastModified();
    auto plan = ImageConverter::plan({path});
    QCOMPARE(plan.items.size(), 1);
    const auto originalOutput = plan.items.first().outputPath;
    QVERIFY(ImageConverter::convert(path, originalOutput).ok());
    QCOMPARE(ImageConverter::plan({path}).alreadyConvertedCount, 1);

    source.fill(Qt::blue);
    QVERIFY(source.save(path));
    QFile changed(path);
    QVERIFY(changed.open(QIODevice::ReadWrite));
    QVERIFY(changed.setFileTime(stamp, QFileDevice::FileModificationTime));
    changed.close();
    plan = ImageConverter::plan({path});
    QCOMPARE(plan.items.size(), 1);
    const QString next = plan.items.first().outputPath;
    QVERIFY(next.endsWith(QStringLiteral("фото  %1_converted.jpg")));
    QVERIFY(ImageConverter::convert(path, next).ok());
    QVERIFY(QImage(originalOutput).pixelColor(5, 5).red() > 200);
    QVERIFY(QImage(next).pixelColor(5, 5).blue() > 200);
    QCOMPARE(ImageConverter::plan({path}).alreadyConvertedCount, 1);

    QFile damaged(next);
    QVERIFY(damaged.resize(damaged.size() - 3));
    plan = ImageConverter::plan({path});
    QCOMPARE(plan.items.size(), 1);
    QVERIFY(plan.items.first().outputPath.endsWith(QStringLiteral("фото  %1_converted_2.jpg")));
}

void TestImageConverter::previousOutputWithPrematureEndMarkerIsNotTrusted()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QImage photo(1024, 512, QImage::Format_RGB32);
    QRandomGenerator random(41);
    for (int y = 0; y < photo.height(); ++y) {
        auto *line = reinterpret_cast<QRgb *>(photo.scanLine(y));
        for (int x = 0; x < photo.width(); ++x) {
            line[x] = random.generate() | 0xff000000u;
        }
    }
    const auto path = directory.filePath("photo.png");
    const auto output = directory.filePath("photo.jpg");
    QVERIFY(photo.save(path));
    QVERIFY(ImageConverter::convert(path, output).ok());
    QCOMPARE(ImageConverter::plan({path}).alreadyConvertedCount, 1);
    QFile damaged(output);
    QVERIFY(damaged.open(QIODevice::ReadWrite));
    QVERIFY(damaged.resize(damaged.size() / 2));
    QVERIFY(damaged.seek(damaged.size()));
    QCOMPARE(damaged.write(QByteArray::fromHex("ffd9")), qint64(2));
    damaged.close();
    const auto plan = ImageConverter::plan({path});
    QCOMPARE(plan.alreadyConvertedCount, 0);
    QCOMPARE(plan.items.size(), 1);
    QVERIFY(plan.items.first().outputPath.endsWith("photo_converted.jpg"));
}

void TestImageConverter::resizedResultWithOriginalTagsDoesNotHideSource()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QImage photo(102, 71, QImage::Format_RGB32);
    photo.fill(Qt::green);
    const auto path = directory.filePath("photo.png");
    const auto output = directory.filePath("photo.jpg");
    QVERIFY(photo.save(path));
    QVERIFY(ImageConverter::convert(path, output).ok());
    QCOMPARE(ImageConverter::plan({path}).alreadyConvertedCount, 1);
    const auto hash = QImageReader(output).text("ConvertedSHA256");
    QCOMPARE(hash.size(), 64);
    for (const bool legacy : {false, true}) {
        {
            QImageWriter editor(output, "jpg");
            editor.setText("ConvertedFrom", "photo.png");
            if (!legacy) {
                editor.setText("ConvertedSHA256", hash);
            }
            QVERIFY(editor.write(photo.scaled(51, 35)));
        }
        QCOMPARE(QImageReader(output).text("ConvertedFrom"), QString("photo.png"));
        const auto plan = ImageConverter::plan({path});
        QCOMPARE(plan.alreadyConvertedCount, 0);
        QCOMPARE(plan.items.size(), 1);
        QVERIFY(plan.items.first().outputPath.endsWith("photo_converted.jpg"));
    }
    QCOMPARE(QImageReader(output).size(), QSize(51, 35));
}

void TestImageConverter::mislabeledJpegCannotPublishRecoveredPixels()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QImage photo(1024, 512, QImage::Format_RGB32);
    QRandomGenerator random(41);
    for (int y = 0; y < photo.height(); ++y) {
        auto *line = reinterpret_cast<QRgb *>(photo.scanLine(y));
        for (int x = 0; x < photo.width(); ++x) {
            line[x] = random.generate() | 0xff000000u;
        }
    }
    const auto source = directory.filePath("renamed.png");
    const auto result = directory.filePath("converted.jpg");
    QVERIFY(photo.save(source, "jpg", 95));
    QVERIFY(ImageConverter::convert(source, result).ok());
    QCOMPARE(QImage(result).size(), photo.size());
    QFile input(source);
    QVERIFY(input.open(QIODevice::ReadWrite));
    QVERIFY(input.resize(input.size() / 2));
    QVERIFY(input.seek(input.size()));
    QCOMPARE(input.write(QByteArray::fromHex("ffd9")), qint64(2));
    input.close();
    const auto damaged = directory.filePath("damaged.jpg");
    const auto conversion = ImageConverter::convert(source, damaged);
    QVERIFY(!conversion.ok());
    QVERIFY(!conversion.published.valid);
    QVERIFY(!QFileInfo::exists(damaged));
}

void TestImageConverter::repeatedSelectionsAndGapsDoNotDuplicateOutput()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QImage source(16, 16, QImage::Format_RGB32);
    source.fill(Qt::cyan);
    const auto path = directory.filePath("photo.png");
    const auto first = directory.filePath("photo.jpg");
    QVERIFY(source.save(path));
    QVERIFY(source.save(first));
    const auto plan = ImageConverter::plan({path, path, path});
    QCOMPARE(plan.items.size(), 1);
    QVERIFY(ImageConverter::convert(path, plan.items.first().outputPath).ok());
    QVERIFY(QFile::rename(first, directory.filePath("moved.jpg")));
    const auto second = ImageConverter::plan({path});
    QCOMPARE(second.alreadyConvertedCount, 1);
    QVERIFY(second.items.isEmpty());
}

void TestImageConverter::longConflictNamesRemainUsableAcrossRuns()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QImage photo(20, 10, QImage::Format_RGB32);
    photo.fill(Qt::cyan);
    const auto base = QStringLiteral("📷").repeated(124) + QStringLiteral("ф");
    const auto path = directory.filePath(base + ".png");
    const auto existing = directory.filePath(base + ".jpg");
    QVERIFY(photo.save(path));
    QVERIFY(photo.save(existing));
    const auto plan = ImageConverter::plan({path});
    QCOMPARE(plan.items.size(), 1);
    const QString output = plan.items.first().outputPath;
    QVERIFY(output.endsWith("_converted.jpg"));
    QVERIFY(QFileInfo(output).fileName().size() <= 255);
    QCOMPARE(QString::fromUtf8(output.toUtf8()), output);
    const auto result = ImageConverter::convert(path, output);
    QVERIFY2(result.ok(), qPrintable(result.error));
    QVERIFY(result.published.matches(output));
    QCOMPARE(ImageConverter::plan({path}).alreadyConvertedCount, 1);
    QVERIFY(QFile::rename(existing, directory.filePath("moved.jpg")));
    QCOMPARE(ImageConverter::plan({path}).alreadyConvertedCount, 1);
}

void TestImageConverter::ignoresOnlyRootResultsAndRejectsEscapingPaths()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QDir root(directory.path());
    QVERIFY(root.mkpath("album/jpg/nested"));
    QVERIFY(root.mkpath("album/sub/JPG"));
    QImage photo(20, 10, QImage::Format_RGB32);
    photo.fill(Qt::cyan);
    QVERIFY(photo.save(root.filePath("album/jpg/nested/result.jpg")));
    const auto kept = root.filePath("album/sub/JPG/actual.png");
    const auto outside = root.filePath("outside.png");
    QVERIFY(photo.save(kept));
    QVERIFY(photo.save(outside));
    const auto album = root.filePath("album");
    QCOMPARE(ImageConverter::discoverImages(album, nullptr, "JPG"), QStringList {kept});
    QCOMPARE(ImageConverter::discoverImages(album).size(), 2);
    QVERIFY(ImageConverter::plan({outside}, {"JPG", album}).items.isEmpty());
    QVERIFY(ImageConverter::plan({kept}, {"../elsewhere", album}).items.isEmpty());
    QVERIFY(ImageConverter::plan({kept}, {".. ", album}).items.isEmpty());
    QVERIFY(ImageConverter::plan({kept}, {"JPG.", album}).items.isEmpty());
}

void TestImageConverter::groupedOutputDoesNotFollowJunctions()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QDir root(directory.path());
    QVERIFY(root.mkpath("album/sub"));
    QVERIFY(root.mkpath("album/JPG"));
    QVERIFY(root.mkdir("other"));
    const auto source = root.filePath("album/sub/photo.png");
    QImage photo(20, 10, QImage::Format_RGB32);
    photo.fill(Qt::cyan);
    QVERIFY(photo.save(source));
    const OutputLocation location {"JPG", root.filePath("album")};
    const auto before = ImageConverter::plan({source}, location);
    QCOMPARE(before.items.size(), 1);
    QProcess fixture;
    fixture.setWorkingDirectory(directory.path());
    fixture.start(QStringLiteral("powershell.exe"), {
        "-NoProfile", "-NonInteractive", "-Command",
        "New-Item -ItemType Junction -Path 'album/JPG/sub' -Target (Resolve-Path 'other').Path -ErrorAction Stop"
    });
    QVERIFY(fixture.waitForFinished(15000));
    QVERIFY2(fixture.exitCode() == 0, fixture.readAllStandardError().constData());
    QVERIFY(QFileInfo(root.filePath("album/JPG/sub")).isJunction());
    const auto after = ImageConverter::plan({source}, location);
    const auto &item = before.items.first();
    const auto result = ImageConverter::convert(source, item.outputPath, nullptr, item.version);
    QVERIFY(!result.ok());
    QCOMPARE(after.items.size(), 0);
    QCOMPARE(after.errorCount, 1);
    QVERIFY(!QFileInfo::exists(root.filePath("other/photo.jpg")));
    QVERIFY(QFileInfo::exists(source));
}

QTEST_GUILESS_MAIN(TestImageConverter)
#include "TestImageConverter.moc"
