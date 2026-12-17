#include "PngRows.h"

#include <QIODevice>
#include <QtEndian>
#include <cstring>
#include <png.h>

namespace {

bool supportedLayout(int depth, int type)
{
    return (depth == 8 || depth == 16)
        && (type == PNG_COLOR_TYPE_RGB || type == PNG_COLOR_TYPE_RGBA || type == PNG_COLOR_TYPE_GRAY);
}

void readBytes(png_structp png, png_bytep buffer, png_size_t bytes)
{
    auto *input = static_cast<QIODevice *>(png_get_io_ptr(png));
    if (input->read(reinterpret_cast<char *>(buffer), bytes) != qint64(bytes)) {
        png_error(png, "Incomplete PNG");
    }
}

void failed(png_structp png, png_const_charp)
{
    png_longjmp(png, 1);
}

} // namespace

bool PngRows::supported(const QByteArray &header)
{
    if (header.size() < 41 || !header.startsWith("\x89PNG\r\n\x1a\n")
        || header.mid(8, 8) != QByteArray("\0\0\0\rIHDR", 8)
        || header.at(28) != PNG_INTERLACE_NONE || !supportedLayout(header.at(24), header.at(25))) {
        return false;
    }
    const auto width = qFromBigEndian<qint32>(header.constData() + 16);
    const auto height = qFromBigEndian<qint32>(header.constData() + 20);
    if (qint64(width) * height < 1'000'000) {
        return false;
    }
    return header.mid(37, 4) == "IDAT"
        || (header.mid(33, 8) == QByteArray("\0\0\0\tpHYs", 8) && header.mid(58, 4) == "IDAT");
}

PngRows::~PngRows()
{
    if (png_) {
        png_destroy_read_struct(&png_, &info_, nullptr);
    }
}

bool PngRows::begin(QIODevice &input, QSize expected)
{
    if (png_ || expected.isEmpty() || (!input.isSequential() && !input.seek(0))) {
        return false;
    }
    png_ = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, failed, nullptr);
    if (!png_) {
        return false;
    }
    // No C++ objects with destructors between setjmp and libpng calls.
    if (setjmp(png_jmpbuf(png_))) {
        return false;
    }
    info_ = png_create_info_struct(png_);
    if (!info_) {
        return false;
    }
    png_set_read_fn(png_, &input, readBytes);
    png_set_user_limits(png_, expected.width(), expected.height());
    png_read_info(png_, info_);
    const int type = png_get_color_type(png_, info_);
    const int depth = png_get_bit_depth(png_, info_);
    if (png_get_image_width(png_, info_) != png_uint_32(expected.width())
        || png_get_image_height(png_, info_) != png_uint_32(expected.height())
        || !supportedLayout(depth, type)
        || png_get_interlace_type(png_, info_) != PNG_INTERLACE_NONE
        || png_get_valid(png_, info_, PNG_INFO_tRNS)) {
        return false;
    }
    png_uint_32 x = 0, y = 0;
    int unit = 0;
    if (png_get_pHYs(png_, info_, &x, &y, &unit) && unit == PNG_RESOLUTION_METER) {
        density_ = {int(x), int(y)};
    }
    alpha_ = type == PNG_COLOR_TYPE_RGBA;
    const bool gray = type == PNG_COLOR_TYPE_GRAY;
    int bytesPerPixel = sizeof(QRgb);
    if (depth == 16) {
        // Preserve the low bits and let Qt use the same conversion and alpha
        // rounding as for a fully decoded image. Windows is little endian.
        const auto format = gray ? QImage::Format_Grayscale16
            : alpha_ ? QImage::Format_RGBA64 : QImage::Format_RGBX64;
        wideRow_ = QImage(expected.width(), 1, format);
        if (wideRow_.isNull()) {
            return false;
        }
        bytesPerPixel = wideRow_.depth() / 8;
        png_set_swap(png_);
        if (!gray && !alpha_) {
            png_set_filler(png_, 65535, PNG_FILLER_AFTER);
        }
    } else if (gray) {
        gray8_ = true;
        bytesPerPixel = 1;
    } else {
        png_set_bgr(png_);
        if (!alpha_) {
            png_set_filler(png_, 255, PNG_FILLER_AFTER);
        }
    }
    png_read_update_info(png_, info_);
    if (png_get_rowbytes(png_, info_) != png_size_t(bytesPerPixel) * expected.width()) {
        return false;
    }
    size_ = expected;
    return true;
}

bool PngRows::read(QRgb *row)
{
    if (!row || next_ >= size_.height()) {
        return false;
    }
    if (setjmp(png_jmpbuf(png_))) {
        return false;
    }
    png_read_row(png_, wideRow_.isNull() ? reinterpret_cast<png_bytep>(row) : wideRow_.bits(), nullptr);
    if (++next_ == size_.height()) {
        // Consume and validate the final IDAT and IEND before publishing.
        png_read_end(png_, nullptr);
    }
    if (!wideRow_.isNull()) {
        const auto converted = wideRow_.convertToFormat(
            alpha_ ? QImage::Format_ARGB32_Premultiplied : QImage::Format_RGB32);
        if (converted.isNull()) {
            return false;
        }
        std::memcpy(row, converted.constBits(), sizeof(QRgb) * size_.width());
    } else if (alpha_) {
        for (int x = 0; x < size_.width(); ++x) {
            row[x] = qPremultiply(row[x]);
        }
    }
    return true;
}
