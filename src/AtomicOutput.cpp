#include "AtomicOutput.h"

#include <QDir>
#include <QFileInfo>
#include <QUuid>

#include <windows.h>
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <memory>

namespace {

QString nativePath(const QString &absolute)
{
    const QString path = QDir::toNativeSeparators(absolute);
    if (path.startsWith(QStringLiteral("\\\\?\\"))) {
        return path;
    }
    if (path.startsWith(QStringLiteral("\\\\"))) {
        return QStringLiteral("\\\\?\\UNC\\") + path.mid(2);
    }
    return QStringLiteral("\\\\?\\") + path;
}

bool markForDeletion(HANDLE file, bool pending)
{
    FILE_DISPOSITION_INFO info {};
    info.DeleteFile = pending;
    return SetFileInformationByHandle(file, FileDispositionInfo, &info, sizeof info);
}

} // namespace

AtomicOutput::AtomicOutput(const std::atomic_bool *cancel) : cancel_(cancel)
{
}

AtomicOutput::~AtomicOutput()
{
    if (handle_) {
        CloseHandle(handle_);
    }
}

bool AtomicOutput::systemError(unsigned long code)
{
    failed_ = true;
    if (code == ERROR_ALREADY_EXISTS || code == ERROR_FILE_EXISTS) {
        setErrorString(QStringLiteral("Файл уже существует. Перезапись отменена."));
    } else if (code == ERROR_DISK_FULL || code == ERROR_HANDLE_DISK_FULL) {
        setErrorString(QStringLiteral("Недостаточно места на диске."));
    } else {
        wchar_t message[512] {};
        FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
                       code, 0, message, 512, nullptr);
        setErrorString(QStringLiteral("Ошибка записи (%1). %2").arg(code)
            .arg(QString::fromWCharArray(message).trimmed()));
    }
    return false;
}

bool AtomicOutput::cancelled()
{
    if (cancel_ && cancel_->load(std::memory_order_relaxed)) {
        failed_ = true;
        setErrorString(QStringLiteral("Отменено"));
        return true;
    }
    return false;
}

bool AtomicOutput::begin(const QString &destination)
{
    if (handle_ || failed_ || cancelled() || destination.isEmpty()) {
        return false;
    }
    const QFileInfo target(destination);
    destination_ = nativePath(target.absoluteFilePath());
    const QString temporary = nativePath(target.absoluteDir().filePath(
        QStringLiteral(".image-") + QUuid::createUuid().toString(QUuid::Id128) + QStringLiteral(".tmp")));
    const auto *name = reinterpret_cast<LPCWSTR>(temporary.utf16());
    HANDLE file = CreateFileW(name, GENERIC_WRITE | DELETE, 0, nullptr, CREATE_NEW,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return systemError(GetLastError());
    }
    // FILE_FLAG_DELETE_ON_CLOSE cannot be revoked. FileDispositionInfo can.
    if (!markForDeletion(file, true)) {
        const DWORD error = GetLastError();
        CloseHandle(file);
        DeleteFileW(name);
        return systemError(error);
    }
    handle_ = file;
    return QIODevice::open(WriteOnly | Unbuffered);
}

qint64 AtomicOutput::writeData(const char *data, qint64 size)
{
    if (!handle_ || failed_ || cancelled()) {
        return -1;
    }
    qint64 written = 0;
    while (written < size) {
        const auto chunk = static_cast<DWORD>(std::min<qint64>(size - written, 1024 * 1024));
        DWORD done = 0;
        if (!WriteFile(handle_, data + written, chunk, &done, nullptr)) {
            systemError(GetLastError());
            return -1;
        }
        if (done == 0) {
            systemError(ERROR_DISK_FULL);
            return -1;
        }
        written += done;
    }
    return written;
}

bool AtomicOutput::commit(const QDateTime &modified)
{
    if (!handle_ || failed_ || cancelled()) {
        return false;
    }
    if (!FlushFileBuffers(handle_)) {
        return systemError(GetLastError());
    }
    if (modified.isValid()) {
        ULARGE_INTEGER time {};
        time.QuadPart = (modified.toMSecsSinceEpoch() + 11644473600000LL) * 10000ULL;
        const FILETIME stamp {time.LowPart, time.HighPart};
        // A filesystem can have coarser timestamps or not support changing them.
        SetFileTime(handle_, nullptr, nullptr, &stamp);
    }

    const DWORD bytes = static_cast<DWORD>(destination_.size() * sizeof(wchar_t));
    const DWORD length = sizeof(FILE_RENAME_INFO) + bytes;
    auto storage = std::make_unique<std::byte[]>(length);
    auto *info = reinterpret_cast<FILE_RENAME_INFO *>(storage.get());
    info->ReplaceIfExists = FALSE;
    info->RootDirectory = nullptr;
    info->FileNameLength = bytes;
    std::memcpy(info->FileName, destination_.utf16(), bytes + sizeof(wchar_t));

    // Keep the delete disposition until the last possible moment. A single
    // kernel rename checks for collisions and publishes the completed file.
    if (cancelled()) {
        return false;
    }
    if (!markForDeletion(handle_, false)) {
        return systemError(GetLastError());
    }
    if (!SetFileInformationByHandle(handle_, FileRenameInfo, info, length)) {
        const DWORD error = GetLastError();
        markForDeletion(handle_, true);
        return systemError(error);
    }
    CloseHandle(handle_);
    handle_ = nullptr;
    QIODevice::close();
    return true;
}
