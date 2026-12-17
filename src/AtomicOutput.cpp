#include "AtomicOutput.h"
#include "FileStamp.h"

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

FileStamp fileStamp(HANDLE handle)
{
    BY_HANDLE_FILE_INFORMATION info {};
    const BOOL success = GetFileInformationByHandle(handle, &info);
    FILE_BASIC_INFO basic {};
    const bool hasBasicInfo = GetFileInformationByHandleEx(handle, FileBasicInfo, &basic, sizeof basic);
    if (!success || (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) {
        return {};
    }
    const auto number = [](DWORD high, DWORD low) { return (quint64(high) << 32) | low; };
    return {
        info.dwVolumeSerialNumber,
        number(info.nFileIndexHigh, info.nFileIndexLow),
        number(info.ftCreationTime.dwHighDateTime, info.ftCreationTime.dwLowDateTime),
        number(info.ftLastWriteTime.dwHighDateTime, info.ftLastWriteTime.dwLowDateTime),
        number(info.nFileSizeHigh, info.nFileSizeLow),
        hasBasicInfo ? static_cast<quint64>(basic.ChangeTime.QuadPart) : 0,
        true
    };
}

} // namespace

FileStamp FileStamp::read(const QString &path)
{
    const QString native = nativePath(QFileInfo(path).absoluteFilePath());
    HANDLE handle = CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return {};
    }
    const auto result = fileStamp(handle);
    CloseHandle(handle);
    return result;
}

bool FileStamp::matches(const QString &path) const
{
    return valid && *this == read(path);
}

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

// A streaming encoder can finish the source fingerprint only after reading
// the last scanline. Fill its reserved bytes while the file is private.
bool AtomicOutput::fillHeader(qint64 offset, const QByteArray &bytes)
{
    if (!handle_ || failed_ || cancelled()) {
        return false;
    }
    LARGE_INTEGER end {}, position {};
    if (!SetFilePointerEx(handle_, position, &end, FILE_CURRENT)) {
        return systemError(GetLastError());
    }
    if (offset < 0 || offset > end.QuadPart - bytes.size()) {
        return systemError(ERROR_INVALID_PARAMETER);
    }
    position.QuadPart = offset;
    if (!SetFilePointerEx(handle_, position, nullptr, FILE_BEGIN)) {
        return systemError(GetLastError());
    }
    if (writeData(bytes.constData(), bytes.size()) != bytes.size()) {
        return false;
    }
    if (!SetFilePointerEx(handle_, end, nullptr, FILE_BEGIN)) {
        return systemError(GetLastError());
    }
    return true;
}

bool AtomicOutput::commit(const QDateTime &modified, FileStamp *published)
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
    if (published) {
        // Still exclusive. Reading the path after close could identify a
        // different file which another program put there in the meantime.
        *published = fileStamp(handle_);
    }
    CloseHandle(handle_);
    handle_ = nullptr;
    QIODevice::close();
    return true;
}
