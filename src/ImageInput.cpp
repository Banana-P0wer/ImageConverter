#include "ImageInput.h"

#include <QtEndian>

qint64 ImageInput::readData(char *data, qint64 size)
{
    // Allow cancellation between the decoder's reads, even within a large file.
    if (cancelled()) {
        return -1;
    }
    return QFile::readData(data, size);
}

ImageInput::Status ImageInput::prepare()
{
    if (cancelled()) {
        return Status::Cancelled;
    }
    if (!open(QIODevice::ReadOnly)) {
        return exists() ? Status::Unreadable : Status::Missing;
    }
    const QByteArray header = peek(12);
    jpeg_ = header.startsWith("\xff\xd8");
    // Qt's JPEG plugin can fill missing scanlines with grey and return success.
    if (jpeg_ && !jpegHasEndMarker()) {
        return cancelled() ? Status::Cancelled : Status::Incomplete;
    }
    if (header.size() == 12 && header.startsWith("RIFF") && header.endsWith("WEBP")
        && 8 + qint64(qFromLittleEndian<quint32>(header.constData() + 4)) > size()) {
        return Status::Incomplete;
    }
    png_ = header.startsWith("\x89PNG\r\n\x1a\n");
    if (png_) {
        animatedPng_ = hasAnimationControl();
    }
    if (cancelled()) {
        return Status::Cancelled;
    }
    return pos() == 0 || seek(0) ? Status::Ready : Status::Unreadable;
}

bool ImageInput::hasAnimationControl()
{
    // The PNG decoder in Qt 5 also reads APNG but presents it as a still.
    // The animation control chunk, if present, must precede the first IDAT.
    qint64 offset = 8;
    const qint64 length = size();
    while (!cancelled() && offset <= length - 12 && seek(offset)) {
        const auto chunk = read(8);
        if (chunk.size() != 8 || chunk.endsWith("IDAT") || chunk.endsWith("IEND")) {
            return false;
        }
        if (chunk.endsWith("acTL")) {
            return true;
        }
        offset += 12 + qint64(qFromBigEndian<quint32>(chunk.constData()));
    }
    return false;
}

bool ImageInput::jpegHasEndMarker()
{
    const QByteArray end("\xff\xd9", 2);
    if (size() < 4 || !seek(size() - 2)) {
        return false;
    }
    if (read(2) == end) {
        return true;
    }

    // Some cameras append data after the photo (e.g. a motion clip). Search
    // from the first image scan, skipping EXIF thumbnails with their own EOI.
    if (!seek(2)) {
        return false;
    }
    while (!cancelled()) {
        char marker = 0;
        if (!getChar(&marker) || marker != '\xff') {
            return false;
        }
        do {
            if (!getChar(&marker)) {
                return false;
            }
        } while (marker == '\xff');
        const auto bytes = read(2);
        if (bytes.size() != 2) {
            return false;
        }
        const int length = qFromBigEndian<quint16>(bytes.constData());
        if (length < 2 || !seek(pos() + length - 2)) {
            return false;
        }
        if (marker == '\xda') { // SOS
            break;
        }
    }
    bool previousFF = false;
    while (!cancelled() && !atEnd()) {
        const auto block = read(64 * 1024);
        if (block.isEmpty()) {
            return false;
        }
        if ((previousFF && block.at(0) == '\xd9') || block.contains(end)) {
            return true;
        }
        previousFF = block.endsWith('\xff');
    }
    return false;
}
