#pragma once

#include <QImage>

struct png_struct_def;
struct png_info_def;
class QIODevice;

// A bounded reader for simple 8- and 16-bit non-interlaced PNGs. Other combinations
// (including rotation, colour profiles and animation) continue through Qt.
class PngRows final {
public:
    PngRows() = default;
    PngRows(const PngRows &) = delete;
    PngRows &operator=(const PngRows &) = delete;
    ~PngRows();

    // Called with the first 62 bytes, enough for IHDR, optional pHYs and IDAT.
    [[nodiscard]] static bool supported(const QByteArray &header);
    [[nodiscard]] bool begin(QIODevice &input, QSize expected);
    // Fills one row of gray bytes for grayscale8(), otherwise ARGB32_Premultiplied.
    [[nodiscard]] bool grayscale8() const { return gray8_; }
    [[nodiscard]] bool read(QRgb *row);
    [[nodiscard]] QSize size() const { return size_; }
    [[nodiscard]] QSize dotsPerMeter() const { return density_; }
    [[nodiscard]] bool hasAlpha() const { return alpha_; }

private:
    png_struct_def *png_ = nullptr;
    png_info_def *info_ = nullptr;
    QImage wideRow_;
    QSize size_;
    QSize density_;
    int next_ = 0;
    bool alpha_ = false;
    bool gray8_ = false;
};
