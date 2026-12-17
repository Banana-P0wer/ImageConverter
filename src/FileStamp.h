#pragma once

#include <QString>

// Check the source and output again before sending anything to the Recycle Bin.
struct FileStamp {
    quint64 volume = 0;
    quint64 index = 0;
    quint64 created = 0;
    quint64 modified = 0;
    quint64 size = 0;
    bool valid = false;

    [[nodiscard]] static FileStamp read(const QString &path);
    [[nodiscard]] bool matches(const QString &path) const;
    bool operator==(const FileStamp &) const = default;
};
