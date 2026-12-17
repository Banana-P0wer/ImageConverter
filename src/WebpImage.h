#pragma once

#include <QImage>

#include <atomic>

class QIODevice;

// Only plain still images use this path. Metadata and animation stay with
// the Qt plugin, including its EXIF transformations and frame handling.
struct WebpImage {
    enum class Output { Display, Jpeg };

    QSize size;
    bool alpha = false;

    [[nodiscard]] static WebpImage probe(const QByteArray &header);
    [[nodiscard]] QImage decode(QIODevice &input, QSize target, const std::atomic_bool *cancel,
                                Output output = Output::Display) const;
};
