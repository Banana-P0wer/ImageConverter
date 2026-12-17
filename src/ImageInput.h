#pragma once

#include <QFile>
#include <atomic>

// Open exactly the selected path. In particular, never let a decoder retry a
// missing file by adding an extension to its name.
class ImageInput final : public QFile {
public:
    enum class Status { Ready, Missing, Unreadable, Incomplete, Cancelled };

    explicit ImageInput(const QString &path, const std::atomic_bool *cancel = nullptr)
        : QFile(path), cancel_(cancel) {}

    [[nodiscard]] Status prepare();
    [[nodiscard]] bool isJpeg() const { return jpeg_; }
    [[nodiscard]] bool isPng() const { return png_; }
    [[nodiscard]] bool animatedPng() const { return animatedPng_; }
    [[nodiscard]] bool cancelled() const { return cancel_ && cancel_->load(std::memory_order_relaxed); }

protected:
    qint64 readData(char *data, qint64 size) override;

private:
    bool jpegHasEndMarker();
    bool hasAnimationControl();

    const std::atomic_bool *cancel_;
    bool jpeg_ = false;
    bool png_ = false;
    bool animatedPng_ = false;
};
