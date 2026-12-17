#pragma once

#include <QByteArray>
#include <QString>
#include <atomic>

class QIODevice;
class PngRows;

// The caller replaces the reserved 64 ASCII characters with the SHA-256
// fingerprint of the complete source before committing the temporary file.
[[nodiscard]] QString encodePngJpeg(
    QIODevice &output, PngRows &source, const QByteArray &nameComment,
    const QByteArray &digestPrefix, bool optimize, const std::atomic_bool *cancel,
    qint64 &digestOffset);
