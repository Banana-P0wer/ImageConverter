#include "RecycleBin.h"

#include <QDir>
#include <QStorageInfo>

#include <windows.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <wrl/client.h>

namespace {

using Microsoft::WRL::ComPtr;

class Apartment {
public:
    const HRESULT status = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ~Apartment() { if (SUCCEEDED(status)) CoUninitialize(); }
};

// Windows can turn a normal "delete with undo" into an irreversible delete
// for an oversized file, disabled bin, or unsupported volume. Veto that path.
class RecycleOnly final : public IFileOperationProgressSink {
public:
    RecycleOnly(const RecycleRequest &request, const std::atomic_bool &cancel)
        : request_(request), cancel_(cancel) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **object) override
    {
        if (!object) {
            return E_POINTER;
        }
        *object = nullptr;
        if (id != IID_IUnknown && id != IID_IFileOperationProgressSink) {
            return E_NOINTERFACE;
        }
        *object = static_cast<IFileOperationProgressSink *>(this);
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG count = --refs_;
        if (!count) {
            delete this;
        }
        return count;
    }

    HRESULT STDMETHODCALLTYPE PreDeleteItem(DWORD flags, IShellItem *) override
    {
        if (!(flags & TSF_DELETE_RECYCLE_IF_POSSIBLE) || cancel_.load() || !request_.unchanged()) {
            return E_ABORT;
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE PostDeleteItem(DWORD, IShellItem *, HRESULT status, IShellItem *binItem) override
    {
        recycled = SUCCEEDED(status) && binItem != nullptr;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE StartOperations() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE FinishOperations(HRESULT) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE UpdateProgress(UINT, UINT) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE ResetTimer() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PauseTimer() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE ResumeTimer() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PreRenameItem(DWORD, IShellItem *, LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PostRenameItem(DWORD, IShellItem *, LPCWSTR, HRESULT, IShellItem *) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PreMoveItem(DWORD, IShellItem *, IShellItem *, LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PostMoveItem(DWORD, IShellItem *, IShellItem *, LPCWSTR, HRESULT, IShellItem *) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PreCopyItem(DWORD, IShellItem *, IShellItem *, LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PostCopyItem(DWORD, IShellItem *, IShellItem *, LPCWSTR, HRESULT, IShellItem *) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PreNewItem(DWORD, IShellItem *, LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PostNewItem(DWORD, IShellItem *, LPCWSTR, LPCWSTR, DWORD, HRESULT, IShellItem *) override { return S_OK; }

    bool recycled = false;

private:
    std::atomic<ULONG> refs_ {1};
    const RecycleRequest request_;
    const std::atomic_bool &cancel_;
};

} // namespace

bool RecycleRequest::unchanged() const
{
    return item.version.matches(item.sourcePath) && output.matches(item.outputPath)
        && output.size > 0 && (item.version.volume != output.volume || item.version.index != output.index);
}

bool RecycleRequest::recycle(const std::atomic_bool &cancel) const
{
    if (cancel.load() || !unchanged()) {
        return false;
    }
    const QStorageInfo drive(item.sourcePath);
    const QString root = QDir::toNativeSeparators(drive.rootPath());
    const auto *volume = reinterpret_cast<LPCWSTR>(root.utf16());
    if (!drive.isValid() || root.isEmpty() || GetDriveTypeW(volume) != DRIVE_FIXED) {
        return false;
    }
    Apartment apartment;
    SHQUERYRBINFO info {};
    info.cbSize = sizeof info;
    if (FAILED(apartment.status) || FAILED(SHQueryRecycleBinW(volume, &info))) {
        return false;
    }

    ComPtr<IFileOperation> operation;
    ComPtr<IShellItem> source;
    const QString path = QDir::toNativeSeparators(item.sourcePath);
    if (FAILED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(operation.GetAddressOf())))
        || FAILED(SHCreateItemFromParsingName(reinterpret_cast<LPCWSTR>(path.utf16()), nullptr,
                                             IID_PPV_ARGS(source.GetAddressOf())))) {
        return false;
    }

    ComPtr<RecycleOnly> guard;
    guard.Attach(new RecycleOnly(*this, cancel));
    const DWORD flags = FOFX_RECYCLEONDELETE | FOFX_ADDUNDORECORD | FOFX_EARLYFAILURE
        | FOF_NOERRORUI | FOF_SILENT | FOF_NOCONFIRMATION | FOF_WANTNUKEWARNING;
    if (FAILED(operation->SetOperationFlags(flags))
        || FAILED(operation->DeleteItem(source.Get(), guard.Get())) || cancel.load()) {
        return false;
    }
    const HRESULT result = operation->PerformOperations();
    BOOL aborted = TRUE;
    const HRESULT checked = operation->GetAnyOperationsAborted(&aborted);
    return SUCCEEDED(result) && SUCCEEDED(checked) && !aborted && guard->recycled;
}
