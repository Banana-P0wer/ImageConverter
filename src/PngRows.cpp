#include "PngRows.h"

#include <QIODevice>
#include <QtEndian>
#include <png.h>

namespace {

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
        || header.at(24) != 8 || header.at(28) != PNG_INTERLACE_NONE
        || (header.at(25) != PNG_COLOR_TYPE_RGB && header.at(25) != PNG_COLOR_TYPE_RGBA)) {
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
    if (png_get_image_width(png_, info_) != png_uint_32(expected.width())
        || png_get_image_height(png_, info_) != png_uint_32(expected.height())
        || png_get_bit_depth(png_, info_) != 8
        || png_get_interlace_type(png_, info_) != PNG_INTERLACE_NONE
        || (type != PNG_COLOR_TYPE_RGB && type != PNG_COLOR_TYPE_RGBA)
        || png_get_valid(png_, info_, PNG_INFO_tRNS)) {
        return false;
    }
    png_uint_32 x = 0, y = 0;
    int unit = 0;
    if (png_get_pHYs(png_, info_, &x, &y, &unit) && unit == PNG_RESOLUTION_METER) {
        density_ = {int(x), int(y)};
    }
    alpha_ = type == PNG_COLOR_TYPE_RGBA;
    png_set_bgr(png_);
    if (!alpha_) {
        png_set_filler(png_, 255, PNG_FILLER_AFTER);
    }
    png_read_update_info(png_, info_);
    if (png_get_rowbytes(png_, info_) != sizeof(QRgb) * expected.width()) {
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
    png_read_row(png_, reinterpret_cast<png_bytep>(row), nullptr);
    if (++next_ == size_.height()) {
        // Consume and validate the final IDAT and IEND before publishing.
        png_read_end(png_, nullptr);
    }
    if (alpha_) {
        for (int x = 0; x < size_.width(); ++x) {
            row[x] = qPremultiply(row[x]);
        }
    }
    return true;
}
