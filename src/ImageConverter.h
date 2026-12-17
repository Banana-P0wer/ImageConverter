#pragma once

#include "FileStamp.h"

#include <QList>
#include <QString>
#include <QStringList>

#include <atomic>

struct ConversionPlanItem {
    QString sourcePath;
    QString outputPath;
    qint64 sourceSize = 0;
    FileStamp version {};
};

struct ConversionPlan {
    QList<ConversionPlanItem> items;
    int alreadyJpegCount = 0;
    int alreadyConvertedCount = 0;
    QStringList errors;
    int errorCount = 0;

    void addError(const QString &error)
    {
        ++errorCount;
        if (errors.size() < 10) {
            errors.append(error);
        }
    }
};

// Where planned JPEGs go: next to each source by default, or into a results folder.
struct OutputLocation {
    // Folder created under the root, e.g. "JPG"; empty keeps JPEGs next to their sources.
    QString resultsFolderName;
    // Folder whose subfolder structure is repeated inside the results folder;
    // empty uses each source's own folder as the root.
    QString sourceRoot;
};

struct ConversionResult {
    QString error;
    QString warning {};
    FileStamp published {};

    [[nodiscard]] bool ok() const { return error.isEmpty(); }
};

class ImageConverter {
public:
    [[nodiscard]] static bool isSupportedImage(const QString &filePath);
    // A set cancelRequested flag makes these return early with partial results.
    [[nodiscard]] static QStringList discoverImages(
        const QString &inputPath,
        const std::atomic_bool *cancelRequested = nullptr,
        const QString &excludedRootFolder = {});
    [[nodiscard]] static ConversionPlan plan(
        const QStringList &sourcePaths,
        const OutputLocation &location = {},
        const std::atomic_bool *cancelRequested = nullptr);
    [[nodiscard]] static ConversionResult convert(
        const QString &sourcePath,
        const QString &outputPath,
        const std::atomic_bool *cancelRequested = nullptr,
        const FileStamp &expectedSource = {});
};
