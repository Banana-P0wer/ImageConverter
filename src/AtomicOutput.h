#pragma once

#include <QDateTime>
#include <QIODevice>

#include <atomic>

struct FileStamp;

// A Windows file staged in the destination directory. While the encoder writes,
// Windows owns cleanup even if the process is killed without running destructors.
class AtomicOutput final : public QIODevice {
public:
    explicit AtomicOutput(const std::atomic_bool *cancel = nullptr);
    ~AtomicOutput() override;

    [[nodiscard]] bool begin(const QString &destination);
    [[nodiscard]] bool fillHeader(qint64 offset, const QByteArray &bytes);
    [[nodiscard]] bool commit(const QDateTime &modified = {}, FileStamp *published = nullptr);
    bool isSequential() const override { return true; }

protected:
    qint64 readData(char *, qint64) override { return -1; }
    qint64 writeData(const char *data, qint64 size) override;

private:
    bool cancelled();
    bool systemError(unsigned long code);
    void *handle_ = nullptr;
    QString destination_;
    const std::atomic_bool *cancel_;
    bool failed_ = false;
};
