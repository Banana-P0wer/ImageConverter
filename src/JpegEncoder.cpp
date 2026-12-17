#include "JpegEncoder.h"
#include "PngRows.h"

#include <QIODevice>

#include <csetjmp>
#include <cstdio>
#include <cstring>
#include <jpeglib.h>

#if !defined(JCS_EXTENSIONS)
#error Image Converter requires libjpeg-turbo with extended color spaces
#endif

void flattenRowOntoWhite(QRgb *pixels, int width)
{
    // Every premultiplied channel is at most alpha. Adding the missing
    // white in all four bytes cannot carry into neighbouring channels.
    for (int x = 0; x < width; ++x) {
        const QRgb pixel = pixels[x];
        pixels[x] = pixel + (255u - qAlpha(pixel)) * 0x01010101u;
    }
}

namespace {

// A PNG supplies one reusable decoded row. A still WebP already owns its
// pixels and can hand the compressor a pointer without copying each row.
struct Scanlines {
    QImage &image;
    PngRows *png = nullptr;

    QSize size() const { return png ? png->size() : image.size(); }
    QSize dotsPerMeter() const
    {
        return png ? png->dotsPerMeter() : QSize(image.dotsPerMeterX(), image.dotsPerMeterY());
    }

    uchar *next(int y)
    {
        if (!png) {
            return image.scanLine(y);
        }
        auto *line = image.bits();
        if (!png->read(line)) {
            return nullptr;
        }
        if (png->hasAlpha()) {
            flattenRowOntoWhite(reinterpret_cast<QRgb *>(line), image.width());
        }
        return line;
    }
};

// All state touched by libjpeg lives outside the function containing setjmp.
// No object with a destructor is crossed by the error handler's longjmp.
struct Encoder {
    jpeg_compress_struct jpeg {};
    jpeg_error_mgr errors {};
    jpeg_destination_mgr destination {};
    std::jmp_buf recovery;
    JOCTET buffer[64 * 1024];
    QIODevice &output;
    bool writeFailed = false;
    bool readFailed = false;

    explicit Encoder(QIODevice &device) : output(device) {}

    ~Encoder()
    {
        if (jpeg.mem) {
            jpeg_destroy_compress(&jpeg);
        }
    }

    static void fail(j_common_ptr common)
    {
        std::longjmp(static_cast<Encoder *>(common->client_data)->recovery, 1);
    }

    static void resetBuffer(j_compress_ptr compressor)
    {
        auto &self = *static_cast<Encoder *>(compressor->client_data);
        self.destination.next_output_byte = self.buffer;
        self.destination.free_in_buffer = sizeof self.buffer;
    }

    static void flushBuffer(j_compress_ptr compressor)
    {
        auto &self = *static_cast<Encoder *>(compressor->client_data);
        const qint64 count = sizeof self.buffer - self.destination.free_in_buffer;
        if (count && self.output.write(reinterpret_cast<const char *>(self.buffer), count) != count) {
            self.writeFailed = true;
            std::longjmp(self.recovery, 1);
        }
    }

    static boolean fullBuffer(j_compress_ptr compressor)
    {
        // Some libjpeg paths keep the current pointer in local variables
        // until after this callback. The buffer is always full here.
        compressor->dest->free_in_buffer = 0;
        flushBuffer(compressor);
        resetBuffer(compressor);
        return TRUE;
    }

    bool write(Scanlines source, const QByteArray &nameComment,
               const QByteArray &digestComment, bool optimize, const std::atomic_bool *cancel,
               qint64 *digestOffset)
    {
        jpeg.err = jpeg_std_error(&errors);
        jpeg.client_data = this;
        errors.error_exit = &fail;
        if (setjmp(recovery)) {
            return false;
        }
        jpeg_create_compress(&jpeg);
        destination.init_destination = &resetBuffer;
        destination.empty_output_buffer = &fullBuffer;
        destination.term_destination = &flushBuffer;
        jpeg.dest = &destination;
        jpeg.image_width = source.size().width();
        jpeg.image_height = source.size().height();
        const auto format = source.image.format();
        jpeg.input_components = format == QImage::Format_Grayscale8 ? 1
            : format == QImage::Format_RGB888 ? 3 : 4;
        jpeg.in_color_space = format == QImage::Format_Grayscale8 ? JCS_GRAYSCALE
            : format == QImage::Format_RGB888 ? JCS_RGB : JCS_EXT_BGRX;
        jpeg_set_defaults(&jpeg);
        jpeg_set_quality(&jpeg, 95, TRUE);
        jpeg.optimize_coding = optimize;
        // JFIF allows integer dots per inch or per centimetre. Choose the
        // common unit that best preserves both original resolutions.
        const auto density = source.dotsPerMeter();
        const int dx = density.width() > 0 ? density.width() : 3780;
        const int dy = density.height() > 0 ? density.height() : 3780;
        const auto encode = [](int dpm, double unit) { return qBound(1, qRound(dpm * unit), 65535); };
        const auto error = [&](double unit) {
            return qAbs(dx - encode(dx, unit) / unit) + qAbs(dy - encode(dy, unit) / unit);
        };
        const bool centimetres = error(0.01) < error(0.0254);
        jpeg.density_unit = centimetres ? 2 : 1;
        jpeg.X_density = encode(dx, centimetres ? 0.01 : 0.0254);
        jpeg.Y_density = encode(dy, centimetres ? 0.01 : 0.0254);
        jpeg_start_compress(&jpeg, TRUE);

        jpeg_write_marker(&jpeg, JPEG_COM,
            reinterpret_cast<const JOCTET *>(nameComment.constData()), nameComment.size());
        jpeg_write_marker(&jpeg, JPEG_COM,
            reinterpret_cast<const JOCTET *>(digestComment.constData()), digestComment.size());
        // Both short markers precede the image data in the first 64 KiB.
        // Confirm their placement before returning a position for the digest.
        const auto used = sizeof buffer - destination.free_in_buffer;
        if (used < size_t(digestComment.size())
            || std::memcmp(buffer + used - digestComment.size(), digestComment.constData(), digestComment.size())) {
            return false;
        }
        if (digestOffset) {
            *digestOffset = qint64(used) - 64;
        }

        while (jpeg.next_scanline < jpeg.image_height) {
            if (cancel && cancel->load(std::memory_order_relaxed)) {
                return false;
            }
            JSAMPROW scanline = source.next(int(jpeg.next_scanline));
            if (!scanline) {
                readFailed = true;
                return false;
            }
            if (jpeg_write_scanlines(&jpeg, &scanline, 1) != 1) {
                return false;
            }
        }
        jpeg_finish_compress(&jpeg);
        return true;
    }
};

QString encode(QIODevice &output, Scanlines source, const QByteArray &nameComment,
               const QByteArray &digestComment, bool optimize, const std::atomic_bool *cancel,
               qint64 *digestOffset)
{
    Encoder encoder(output);
    if (!encoder.write(source, nameComment, digestComment, optimize, cancel, digestOffset)) {
        if (cancel && cancel->load()) {
            return QStringLiteral("Отменено");
        }
        if (encoder.readFailed) {
            return QStringLiteral("Не удалось прочитать PNG");
        }
        return encoder.writeFailed ? output.errorString() : QStringLiteral("Ошибка кодирования JPEG");
    }
    return {};
}

} // namespace

QString encodePngJpeg(
    QIODevice &output, PngRows &source, const QByteArray &nameComment,
    const QByteArray &digestPrefix, bool optimize, const std::atomic_bool *cancel,
    qint64 &digestOffset)
{
    QImage row(source.size().width(), 1, source.rowFormat());
    if (row.isNull()) {
        return QStringLiteral("Недостаточно памяти для создания JPEG");
    }
    return encode(output, {row, &source}, nameComment, digestPrefix + QByteArray(64, '0'),
                  optimize, cancel, &digestOffset);
}

QString encodeWebpJpeg(
    QIODevice &output, QImage &image, const QByteArray &nameComment,
    const QByteArray &digestComment, bool optimize, const std::atomic_bool *cancel)
{
    if (image.format() != QImage::Format_RGB888 && image.format() != QImage::Format_RGB32) {
        return QStringLiteral("Не удалось подготовить WebP для JPEG");
    }
    return encode(output, {image}, nameComment, digestComment, optimize, cancel, nullptr);
}
