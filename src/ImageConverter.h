#pragma once

#include <QList>
#include <QString>
#include <QStringList>

#include <atomic>

struct ConversionPlanItem {
    QString sourcePath;
    QString outputPath;
};

struct ConversionPlan {
    QList<ConversionPlanItem> items;
    int alreadyJpegCount = 0;
    int alreadyConvertedCount = 0;
    QStringList errors;
};

struct ConversionResult {
    QString outputPath;
    QString error;
    QString warning;

    [[nodiscard]] bool ok() const { return error.isEmpty(); }
};

class ImageConverter {
public:
    [[nodiscard]] static bool isSupportedImage(const QString &filePath);
    [[nodiscard]] static bool isActualJpeg(const QString &filePath);
    [[nodiscard]] static QStringList discoverImages(const QString &inputPath);
    [[nodiscard]] static ConversionPlan plan(const QStringList &sourcePaths);
    [[nodiscard]] static ConversionResult convert(
        const QString &sourcePath,
        const QString &outputPath,
        const std::atomic_bool *cancelRequested = nullptr);
};
