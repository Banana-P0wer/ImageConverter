#pragma once

#include <QImage>

#include <atomic>
#include <memory>

class QIODevice;

// The normal JPEG error recovery can manufacture grey scanlines after a
// premature end marker. Do not treat those scanlines as a completed photo.
class JpegRows final {
public:
    enum class Status { Ready, Unsupported, Invalid };

    JpegRows(QIODevice &input, const std::atomic_bool *cancel);
    ~JpegRows();
    [[nodiscard]] Status begin(QSize expected, int denominator = 1);
    [[nodiscard]] bool read(QRgb *row);
    [[nodiscard]] QSize size() const { return size_; }
    [[nodiscard]] bool hasAlpha() const { return false; }

private:
    struct Decoder;
    std::unique_ptr<Decoder> decoder_;
    QSize size_;
};

[[nodiscard]] bool completeJpeg(
    QIODevice &input, QSize expected, const std::atomic_bool *cancel);
