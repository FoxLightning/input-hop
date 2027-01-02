#include "WindowsPromise.h"

#include <shlobj.h>
#include <shldisp.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "Transfer.h"

namespace
{
static_assert(sizeof(FILEDESCRIPTORW) == 592 && sizeof(FILEGROUPDESCRIPTORW) == 4 + 592);

CLIPFORMAT Registered(const wchar_t* name) { return static_cast<CLIPFORMAT>(RegisterClipboardFormatW(name)); }

struct Formats
{
    CLIPFORMAT own = static_cast<CLIPFORMAT>(OwnClipboardFormat());
    CLIPFORMAT noMonitors = Registered(L"ExcludeClipboardContentFromMonitorProcessing");
    CLIPFORMAT noHistory = Registered(L"CanIncludeInClipboardHistory");
    CLIPFORMAT noCloud = Registered(L"CanUploadToCloudClipboard");
    CLIPFORMAT list = Registered(CFSTR_FILEDESCRIPTORW);
    CLIPFORMAT contents = Registered(CFSTR_FILECONTENTS);
    CLIPFORMAT effect = Registered(CFSTR_PREFERREDDROPEFFECT);
};
const Formats& Known()
{
    static const Formats formats;
    return formats;
}

// Counts the references. Interfaces: the first one is also IUnknown.
template <class First, class... Others>
class ComObject : public First, public Others...
{
public:
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_count; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG left = --m_count;
        if (left == 0) delete this;
        return left;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override
    {
        if (!out) return E_POINTER;
        *out = nullptr;
        // It counts the reference itself.
        if (id == __uuidof(IMarshal)) return m_marshaler ? m_marshaler->QueryInterface(id, out) : E_NOINTERFACE;
        if (id == __uuidof(IUnknown) || id == __uuidof(First) || id == __uuidof(IAgileObject)) *out = static_cast<First*>(this);
        else ((id == __uuidof(Others) ? void(*out = static_cast<Others*>(this)) : void()), ...);
        if (!*out) *out = Base(id);
        if (!*out) return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }

protected:
    // Every thread may call it directly. Not through a proxy of another apartment: COM refuses that while Windows asks for the
    // text for a program like Notepad, and nothing would be inserted there.
    ComObject() { CoCreateFreeThreadedMarshaler(static_cast<First*>(this), &m_marshaler); }
    virtual ~ComObject()
    {
        if (m_marshaler) m_marshaler->Release();
    }
    ComObject(const ComObject&) = delete;
    ComObject& operator=(const ComObject&) = delete;
    virtual void* Base(REFIID) { return nullptr; } // An interface that one of these is derived from.

private:
    std::atomic<ULONG> m_count{1};
    IUnknown* m_marshaler = nullptr;
};

HRESULT ToMedium(const void* data, size_t size, STGMEDIUM& medium)
{
    const HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, size);
    if (!memory) return E_OUTOFMEMORY;
    std::memcpy(GlobalLock(memory), data, size);
    GlobalUnlock(memory);
    medium.tymed = TYMED_HGLOBAL;
    medium.hGlobal = memory;
    medium.pUnkForRelease = nullptr; // The caller frees it.
    return S_OK;
}

// Explorer shows the text that Windows has for the number, and nothing for a cancelled transfer.
HRESULT ToResult(CopyProblem problem)
{
    switch (problem)
    {
    case CopyProblem::Cancelled: return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    case CopyProblem::NoSpace: return HRESULT_FROM_WIN32(ERROR_DISK_FULL);
    case CopyProblem::Changed: return HRESULT_FROM_WIN32(ERROR_FILE_INVALID);
    case CopyProblem::None: // Only this file cannot be read on the other computer.
    case CopyProblem::LeftOut: return HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED);
    default: return HRESULT_FROM_WIN32(ERROR_CONNECTION_ABORTED);
    }
}

// In the clipboard every line ends with \r\n.
std::wstring ToWindowsText(const std::string& text)
{
    std::string lines;
    for (const char c : text)
    {
        if (c == '\n') lines += '\r';
        lines += c;
    }
    std::wstring wide(lines.size(), L'\0');
    const auto size = static_cast<int>(lines.size());
    wide.resize(static_cast<size_t>(MultiByteToWideChar(CP_UTF8, 0, lines.data(), size, wide.data(), size)));
    return wide;
}

std::wstring ToWindowsPath(const FileEntry& entry) { return FromUtf8(entry.path).wstring(); }

FILETIME ToFileTime(int64_t seconds)
{
    const auto ticks = static_cast<uint64_t>((seconds + 11'644'473'600) * 10'000'000);
    return {static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32)};
}

class FormatList final : public ComObject<IEnumFORMATETC>
{
public:
    explicit FormatList(std::vector<FORMATETC> formats, size_t next = 0) : m_formats(std::move(formats)), m_next(next) {}

    HRESULT STDMETHODCALLTYPE Next(ULONG count, FORMATETC* out, ULONG* fetched) override
    {
        if (!out || (count != 1 && !fetched)) return E_INVALIDARG;
        ULONG done = 0;
        for (size_t at; done < count && (at = m_next++) < m_formats.size();) out[done++] = m_formats[at];
        if (fetched) *fetched = done;
        return done == count ? S_OK : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE Skip(ULONG count) override { return (m_next += count) <= m_formats.size() ? S_OK : S_FALSE; }
    HRESULT STDMETHODCALLTYPE Reset() override
    {
        m_next = 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Clone(IEnumFORMATETC** out) override
    {
        if (!out) return E_POINTER;
        *out = new FormatList(m_formats, m_next);
        return S_OK;
    }

private:
    const std::vector<FORMATETC> m_formats; // ptd is always null, so there is nothing else to copy.
    std::atomic<size_t> m_next;
};

// Whether programs are reading files. Not every one of them says when its paste begins and ends.
class Use
{
public:
    void Begin() { ++m_streams; }
    // Somebody has asked for a file, and may have got only an error.
    void Touch() { m_last = GetTickCount64(); }
    void End()
    {
        Touch();
        --m_streams;
    }
    // Whoever has read something has said that this was all.
    void Forget()
    {
        if (!m_streams) m_last = 0;
    }
    // Also between two files: the program may ask its user something.
    [[nodiscard]] bool IsGoingOn() const { return m_streams > 0 || (m_last && GetTickCount64() - m_last < BetweenFilesMs); }

private:
    static constexpr ULONGLONG BetweenFilesMs = 60'000;
    std::atomic<int> m_streams{0};
    std::atomic<ULONGLONG> m_last{0};
};

// One file, read from the private folder while it still arrives.
class FileStream final : public ComObject<IStream>
{
public:
    FileStream(std::shared_ptr<Fetch> fetch, size_t entry, std::shared_ptr<Use> use)
        : m_fetch(std::move(fetch)), m_entry(entry), m_about(m_fetch->Entries()[entry]), m_use(std::move(use)), m_hold(m_fetch)
    {
        m_use->Begin();
        if (m_fetch->IsDirect(entry)) m_reader = std::make_unique<Fetch::Reader>(m_fetch, entry);
    }

    // See Fetch::Reader. Or the file was deleted just before this stream could hold it.
    [[nodiscard]] bool IsLate() const { return m_reader ? m_reader->IsLate() : m_fetch->IsDropped(); }

    // Less than asked for means the end of the file, so this waits for all of it. Explorer asks for 256 KB at a time.
    HRESULT STDMETHODCALLTYPE Read(void* to, ULONG size, ULONG* done) override
    {
        if (done) *done = 0;
        if (!to) return STG_E_INVALIDPOINTER;
        const std::scoped_lock lock(m_mutex);
        const auto wanted = static_cast<DWORD>(std::min<uint64_t>(size, m_about.size - m_at));
        if (wanted == 0) return size == 0 ? S_OK : S_FALSE;
        if (m_reader)
        {
            // There is no room for it on the disk.
            if (!m_reader->Read(m_at, to, wanted)) return ToResult(m_fetch->Problem());
            m_at += wanted;
            if (done) *done = wanted;
            return wanted == size ? S_OK : S_FALSE;
        }
        if (!m_fetch->WaitFor(m_entry, m_at + wanted)) return ToResult(m_fetch->Problem());
        if (m_file == INVALID_HANDLE_VALUE)
            m_file = CreateFileW(m_fetch->PathOf(m_entry).c_str(), GENERIC_READ,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (m_file == INVALID_HANDLE_VALUE) return HRESULT_FROM_WIN32(GetLastError());
        OVERLAPPED place{};
        place.Offset = static_cast<DWORD>(m_at);
        place.OffsetHigh = static_cast<DWORD>(m_at >> 32);
        DWORD got = 0;
        if (!ReadFile(m_file, to, wanted, &got, &place)) return HRESULT_FROM_WIN32(GetLastError());
        if (got != wanted) return STG_E_READFAULT;
        m_at += got;
        if (done) *done = got;
        return got == size ? S_OK : S_FALSE;
    }

    HRESULT STDMETHODCALLTYPE Seek(LARGE_INTEGER by, DWORD from, ULARGE_INTEGER* now) override
    {
        const std::scoped_lock lock(m_mutex);
        const uint64_t start = from == STREAM_SEEK_SET ? 0 : from == STREAM_SEEK_CUR ? m_at : m_about.size;
        const uint64_t to = start + static_cast<uint64_t>(by.QuadPart); // Below 0 becomes a very large number.
        if (from > STREAM_SEEK_END || to > m_about.size) return STG_E_INVALIDFUNCTION;
        m_at = to;
        if (now) now->QuadPart = to;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE CopyTo(IStream* to, ULARGE_INTEGER size, ULARGE_INTEGER* read, ULARGE_INTEGER* written) override
    {
        if (!to) return STG_E_INVALIDPOINTER;
        std::vector<char> block(size_t{256} * 1024);
        uint64_t done = 0;
        HRESULT hr = S_OK;
        while (hr == S_OK && done < size.QuadPart)
        {
            ULONG got = 0, put = 0;
            hr = Read(block.data(), static_cast<ULONG>(std::min<uint64_t>(block.size(), size.QuadPart - done)), &got);
            if (FAILED(hr) || got == 0) break;
            if (const HRESULT wrote = to->Write(block.data(), got, &put); FAILED(wrote)) hr = wrote;
            else if (put != got) hr = STG_E_MEDIUMFULL;
            done += put;
        }
        if (read) read->QuadPart = done;
        if (written) written->QuadPart = done;
        return FAILED(hr) ? hr : S_OK;
    }

    HRESULT STDMETHODCALLTYPE Stat(STATSTG* out, DWORD flags) override
    {
        if (!out) return STG_E_INVALIDPOINTER;
        *out = {};
        out->type = STGTY_STREAM;
        out->cbSize.QuadPart = m_about.size;
        out->mtime = ToFileTime(m_about.changed);
        out->grfMode = STGM_READ;
        if (flags & STATFLAG_NONAME) return S_OK;
        const std::wstring name = FromUtf8(m_about.path).filename().wstring();
        const size_t size = (name.size() + 1) * sizeof(wchar_t);
        out->pwcsName = static_cast<wchar_t*>(CoTaskMemAlloc(size));
        if (!out->pwcsName) return E_OUTOFMEMORY;
        std::memcpy(out->pwcsName, name.c_str(), size);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Write(const void*, ULONG, ULONG*) override { return STG_E_ACCESSDENIED; }
    HRESULT STDMETHODCALLTYPE SetSize(ULARGE_INTEGER) override { return STG_E_ACCESSDENIED; }
    HRESULT STDMETHODCALLTYPE Commit(DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE Revert() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE LockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return STG_E_INVALIDFUNCTION; }
    HRESULT STDMETHODCALLTYPE UnlockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return STG_E_INVALIDFUNCTION; }
    HRESULT STDMETHODCALLTYPE Clone(IStream**) override { return E_NOTIMPL; }

private:
    ~FileStream() override
    {
        if (m_file != INVALID_HANDLE_VALUE) CloseHandle(m_file);
        m_use->End();
    }
    void* Base(REFIID id) override { return id == __uuidof(ISequentialStream) ? static_cast<ISequentialStream*>(this) : nullptr; }

    const std::shared_ptr<Fetch> m_fetch;
    const size_t m_entry;
    const FileEntry m_about;
    const std::shared_ptr<Use> m_use;
    const Fetch::Hold m_hold;
    std::unique_ptr<Fetch::Reader> m_reader; // Null if it comes to the disk.
    std::mutex m_mutex; // The calls come one after another, but on different threads.
    uint64_t m_at = 0;
    HANDLE m_file = INVALID_HANDLE_VALUE;
};

class Promise final : public ComObject<IDataObject, IDataObjectAsyncCapability>
{
public:
    Promise(const CopyInfo& info, SystemClipboard::GetCopy get, std::function<void(IDataObject*)> onOutdated)
        : m_isText(info.kind == CopyKind::Text), m_get(std::move(get)), m_onOutdated(std::move(onOutdated))
    {
        const Formats& f = Known();
        const auto add = [&](CLIPFORMAT format, DWORD medium = TYMED_HGLOBAL)
        { m_formats.push_back({format, nullptr, DVASPECT_CONTENT, -1, medium}); };
        for (const CLIPFORMAT mark : {f.own, f.noMonitors, f.noHistory, f.noCloud}) add(mark);
        if (m_isText)
        {
            add(CF_UNICODETEXT);
            return;
        }
        add(f.list);
        add(f.contents, TYMED_ISTREAM); // No CF_HDROP: Explorer would take it first and wait for all files.
        add(f.effect);
    }

    HRESULT STDMETHODCALLTYPE GetData(FORMATETC* wanted, STGMEDIUM* medium) override
    {
        if (!medium) return E_POINTER;
        *medium = {};
        if (const HRESULT hr = QueryGetData(wanted); hr != S_OK) return hr;
        const Formats& f = Known();
        if (wanted->cfFormat == CF_UNICODETEXT)
        {
            const std::shared_ptr<Fetch> fetch = m_get(true);
            if (!fetch->WaitForAll(fetch->PatienceLeft()))
            {
                if (fetch->SetLate()) return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
                if (fetch->Failed()) return ToResult(fetch->Problem());
            }
            const std::wstring text = ToWindowsText(fetch->Text());
            return ToMedium(text.c_str(), (text.size() + 1) * sizeof(wchar_t), *medium);
        }
        if (wanted->cfFormat == f.list) return GetList(*medium);
        if (wanted->cfFormat == f.contents) return GetFile(wanted->lindex, *medium);
        const DWORD value = wanted->cfFormat == f.effect ? DROPEFFECT_COPY : 0; // 0 is also right for the three marks.
        return ToMedium(&value, sizeof value, *medium);
    }

    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC* wanted) override
    {
        if (!wanted) return E_POINTER;
        const auto found = std::ranges::find(m_formats, wanted->cfFormat, &FORMATETC::cfFormat);
        if (found == m_formats.end()) return DV_E_FORMATETC;
        if (wanted->dwAspect != DVASPECT_CONTENT) return DV_E_DVASPECT;
        return wanted->tymed & found->tymed ? S_OK : DV_E_TYMED;
    }

    HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD direction, IEnumFORMATETC** out) override
    {
        if (!out) return E_POINTER;
        *out = direction == DATADIR_GET ? new FormatList(m_formats) : nullptr; // SHCreateStdEnumFmtEtc does the same.
        return *out ? S_OK : E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC*, FORMATETC* out) override
    {
        if (out) out->ptd = nullptr;
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC*, STGMEDIUM*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetData(FORMATETC*, STGMEDIUM*, BOOL) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA**) override { return OLE_E_ADVISENOTSUPPORTED; }

    // With this Explorer copies on a thread of its own.
    HRESULT STDMETHODCALLTYPE SetAsyncMode(BOOL) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE GetAsyncMode(BOOL* async) override
    {
        if (!async) return E_POINTER;
        *async = !m_isText;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE StartOperation(IBindCtx*) override
    {
        const std::scoped_lock lock(m_mutex);
        // An earlier paste or somebody who only looked had this list, and the files may be others now.
        if (!m_pastes++ && !m_use->IsGoingOn()) m_isOldList = true;
        HoldList();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE InOperation(BOOL* running) override
    {
        if (!running) return E_POINTER;
        *running = m_pastes > 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE EndOperation(HRESULT result, IBindCtx*, DWORD) override
    {
        std::shared_ptr<Fetch> fetch;
        {
            const std::scoped_lock lock(m_mutex);
            // Another paste of the same copy may still wait for the files.
            if (--m_pastes > 0) return S_OK;
            m_use->Forget();
            HoldList();
            fetch = m_listed;
        }
        if (!fetch) return S_OK;
        // The user may have left out some of the files.
        if (SUCCEEDED(result)) fetch->LeaveRest();
        else fetch->Cancel();
        return S_OK;
    }

private:
    HRESULT GetList(STGMEDIUM& medium)
    {
        // Also comes without a paste: Explorer looks at the names when somebody opens a menu. So no content yet.
        std::shared_ptr<Fetch> fetch;
        {
            const std::scoped_lock lock(m_mutex);
            if (m_pastes > 0 && !m_isOldList) fetch = m_listed;
        }
        if (!fetch || fetch->Failed()) fetch = m_get(false);
        if (!fetch->WaitForList()) return ToResult(fetch->Problem());
        const std::vector<FileEntry>& entries = fetch->Entries();
        {
            const std::scoped_lock lock(m_mutex);
            // While somebody pastes, the numbers of the files must not change under it: it would get another file under this name.
            // Only now: meanwhile somebody else may have got a list.
            const bool isInUse = m_listed && !m_isOldList && (m_pastes > 0 || m_use->IsGoingOn());
            if (isInUse && !AreSame(*m_listed, *fetch)) return Outdated();
            SetList(fetch);
        }
        std::vector<BYTE> data(sizeof(UINT) + entries.size() * sizeof(FILEDESCRIPTORW));
        const auto count = static_cast<UINT>(entries.size());
        std::memcpy(data.data(), &count, sizeof count);
        BYTE* to = data.data() + sizeof count;
        for (const FileEntry& entry : entries)
        {
            FILEDESCRIPTORW about{};
            about.dwFlags = static_cast<DWORD>(FD_UNICODE) | FD_ATTRIBUTES | FD_WRITESTIME | FD_PROGRESSUI;
            about.dwFileAttributes = entry.folder ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
            about.ftLastWriteTime = ToFileTime(entry.changed);
            if (!entry.folder)
            {
                about.dwFlags |= FD_FILESIZE;
                about.nFileSizeHigh = static_cast<DWORD>(entry.size >> 32);
                about.nFileSizeLow = static_cast<DWORD>(entry.size);
            }
            // OwnNameRules has left out everything that is longer.
            const std::wstring path = ToWindowsPath(entry);
            if (path.size() >= std::size(about.cFileName)) return E_UNEXPECTED;
            std::ranges::copy(path, about.cFileName);
            std::memcpy(to, &about, sizeof about); // The structures are not aligned.
            to += sizeof about;
        }
        return ToMedium(data.data(), data.size(), medium);
    }

    HRESULT GetFile(LONG index, STGMEDIUM& medium)
    {
        // Programs that read every format ask for -1. That must not start a transfer.
        if (index < 0) return DV_E_LINDEX;
        // The number belongs to the last list.
        std::shared_ptr<Fetch> fetch;
        {
            const std::scoped_lock lock(m_mutex);
            fetch = m_listed;
            // From now on it must not change, also if the program had it before it said that its paste begins. Who says that also
            // says when it ends.
            m_isOldList = false;
            if (!m_pastes) m_use->Touch();
        }
        if (!fetch) return DV_E_LINDEX;
        const auto entry = static_cast<size_t>(index);
        if (entry >= fetch->Entries().size() || fetch->Entries()[entry].folder) return DV_E_LINDEX;
        // Somebody tries again after an error, or there was no room for the files and they have to come once more.
        const bool isHere = !fetch->IsDirect(entry) && fetch->Look(entry, fetch->Entries()[entry].size) == Arrival::Yes;
        const bool isOver = fetch->Failed() ? fetch->Problem() != CopyProblem::Cancelled : fetch->IsDirect(entry);
        if (fetch->Ended() && isOver && !isHere)
            if (const HRESULT hr = GetAgain(fetch, index); hr != S_OK) return hr;
        auto* stream = new FileStream(fetch, entry, m_use); // Waits only in Read.
        // Another paste of the same files has just ended, and with small files the next one may do the same.
        for (int i = 0; i < MaxLate && stream->IsLate() && !fetch->Failed(); ++i)
        {
            stream->Release();
            if (const HRESULT hr = GetAgain(fetch, index); hr != S_OK) return hr;
            stream = new FileStream(fetch, entry, m_use);
        }
        medium.tymed = TYMED_ISTREAM;
        medium.pstm = stream;
        return S_OK;
    }

    HRESULT GetAgain(std::shared_ptr<Fetch>& fetch, LONG index)
    {
        {
            // If the other computer has gone, every attempt takes some seconds. After "Skip" all others come one after another.
            // But if the same file comes again, and not at once, somebody has pressed "Try again".
            const std::scoped_lock lock(m_mutex);
            const ULONGLONG now = GetTickCount64();
            if (m_failure && now - m_failure->at < SameFailureMs)
            {
                if (index != m_failure->index)
                {
                    m_failure->index = index;
                    m_failure->answered = now;
                }
                if (now - m_failure->answered < SecondAttemptMs) return ToResult(m_failure->problem);
            }
        }
        const std::shared_ptr<Fetch> again = m_get(false);
        const bool isThere = again->WaitForList();
        const std::scoped_lock lock(m_mutex);
        if (!isThere)
        {
            const ULONGLONG now = GetTickCount64();
            m_failure = {.index = index, .problem = again->Problem(), .at = now, .answered = now};
            return ToResult(m_failure->problem);
        }
        m_failure.reset();
        if (!AreSame(*fetch, *again)) return Outdated();
        SetList(again);
        fetch = again;
        return S_OK;
    }

    HRESULT Outdated()
    {
        if (m_onOutdated) m_onOutdated(this);
        return ToResult(CopyProblem::Changed);
    }

    // Every file has still the same number.
    static bool AreSame(const Fetch& one, const Fetch& other)
    {
        return std::ranges::equal(one.Entries(), other.Entries(), IsUnchanged);
    }

    // These two need m_mutex.
    void SetList(const std::shared_ptr<Fetch>& fetch)
    {
        m_listed = fetch;
        m_isOldList = false;
        HoldList();
    }
    void HoldList() { m_hold = m_pastes > 0 && m_listed ? std::make_unique<Fetch::Hold>(m_listed) : nullptr; }

    const bool m_isText;
    const SystemClipboard::GetCopy m_get;
    const std::function<void(IDataObject*)> m_onOutdated;
    std::mutex m_mutex;
    std::shared_ptr<Fetch> m_listed; // The list that Explorer has got last.
    bool m_isOldList = false; // From before this paste.
    std::unique_ptr<Fetch::Hold> m_hold; // Of that one, while somebody pastes.
    struct Failure
    {
        LONG index = 0; // Of the file that was asked for last.
        CopyProblem problem{};
        ULONGLONG at = 0, answered = 0; // The attempt, and the answer for this file.
    };
    static constexpr int MaxLate = 10;
    static constexpr ULONGLONG SameFailureMs = 30'000, SecondAttemptMs = 500;
    std::optional<Failure> m_failure; // Of the last attempt to get the files once more.
    const std::shared_ptr<Use> m_use = std::make_shared<Use>();
    std::vector<FORMATETC> m_formats; // Changes only in the constructor.
    std::atomic<int> m_pastes{0};
};
}

UINT OwnClipboardFormat()
{
    static const UINT format = RegisterClipboardFormatW(L"InputHop.Copy");
    return format;
}

IDataObject* MakePromise(const CopyInfo& info, SystemClipboard::GetCopy get, std::function<void(IDataObject*)> onOutdated)
{
    return new Promise(info, std::move(get), std::move(onOutdated));
}
