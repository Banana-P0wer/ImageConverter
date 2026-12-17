#pragma once

#include <QSize>

#include <atomic>

class QIODevice;

// The normal JPEG error recovery can manufacture grey scanlines after a
// premature end marker. Do not treat those scanlines as a completed photo.
[[nodiscard]] bool completeJpeg(
    QIODevice &input, QSize expected, const std::atomic_bool *cancel);
