#pragma once

#include <QCryptographicHash>
#include <QString>

// The extended Windows path prefix does not lift the limit on one filename.
// Keep the recognisable suffix and distinguish names sharing a long prefix.
inline QString outputStem(const QString &base, int suffixLength)
{
    const int room = 255 - suffixLength;
    if (base.size() <= room) {
        return base;
    }
    const auto tag = QCryptographicHash::hash(
        base.toCaseFolded().toUtf8(), QCryptographicHash::Sha256).toHex().left(16);
    int end = room - 1 - int(tag.size());
    if (end > 0 && base.at(end - 1).isHighSurrogate()) {
        --end;
    }
    return base.left(end) + QLatin1Char('_') + QString::fromLatin1(tag);
}
