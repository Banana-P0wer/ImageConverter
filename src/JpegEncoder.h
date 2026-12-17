#pragma once

#include <QByteArray>
#include <QString>
#include <atomic>

class QIODevice;
class QImage;
class PngRows;

// The caller replaces the reserved 64 ASCII characters with the SHA-256
// fingerprint of the complete source before committing the temporary file.
[[nodiscard]] QString encodePngJpeg(
    QIODevice &output, PngRows &source, const QByteArray &nameComment,
    const QByteArray &digestPrefix, bool optimize, const std::atomic_bool *cancel,
    qint64 &digestOffset);

// An opaque still WebP has already been read and hashed in full.
[[nodiscard]] QString encodeWebpJpeg(
    QIODevice &output, QImage &image, const QByteArray &nameComment,
    const QByteArray &digestComment, bool optimize, const std::atomic_bool *cancel);
