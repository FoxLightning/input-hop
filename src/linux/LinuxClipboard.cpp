#include "LinuxClipboard.h"

#include <fcntl.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>
#include <wayland-client.h>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <string_view>
#include <utility>

#include "FileList.h"
#include "FileMount.h"
#include "Transfer.h"
#include "ext-data-control-v1.h"

namespace fs = std::filesystem;

namespace
{
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

constexpr const char* TextType = "text/plain;charset=utf-8";
constexpr const char* FilesType = "text/uri-list";
// Klipper, the clipboard of KDE, then reads nothing else and keeps nothing of it.
constexpr const char* SecretType = "x-kde-passwordManagerHint";
// Klipper itself has filled an empty clipboard again.
constexpr const char* RefillType = "application/x-kde-onlyReplaceEmpty";
constexpr const char* SelectionType = "application/x-kde-syncselection";
// Otherwise our own promise would come back to us as a copy.
constexpr const char* OwnType = "application/x-inputhop";

// Another program makes its data now.
constexpr int ReadTimeoutMs = 2000;
// Qt gives up after a second without a byte. An empty line changes nothing in a list of files.
constexpr auto KeepAwake = 400ms, LookInterval = 50ms;
// Dolphin stands still while it waits for the list, also when nobody pastes.
constexpr auto ListPatience = 3s;
constexpr int WriteTimeoutMs = 10'000;
// How often a promise is made again because a program did not wait for it.
constexpr int MaxAgain = 3;
// A program may be asking the user something before it opens the files of an older promise.
constexpr auto KeepMounted = 60s;
// When the desktop has started again after a crash. Qt connects again too.
constexpr auto ReconnectInterval = 1s;

// -1 if this is no hexadecimal digit.
int FromHexDigit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

// Every byte that is no plain letter as %20.
std::string ToUri(const fs::path& path)
{
    std::string uri = "file://";
    for (const char c : path.string())
    {
        const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
                        || std::string_view("/-_.~").find(c) != std::string_view::npos;
        if (plain) uri += c;
        else
        {
            const auto byte = static_cast<uint8_t>(c);
            uri += {'%', "0123456789ABCDEF"[byte >> 4], "0123456789ABCDEF"[byte & 15]};
        }
    }
    return uri;
}

// Only what is on this computer. Empty lines and comments are allowed.
std::vector<fs::path> ToPaths(const std::string& uris)
{
    std::vector<fs::path> paths;
    for (size_t at = 0; at < uris.size();)
    {
        const size_t end = std::min(uris.find_first_of("\r\n", at), uris.size());
        const std::string_view line(&uris[at], end - at);
        at = end + 1;
        constexpr std::string_view Here = "file://";
        if (!line.starts_with(Here)) continue;
        // A name of a computer may stand between.
        const size_t slash = line.find('/', Here.size());
        if (slash == std::string_view::npos) continue;
        std::string path;
        for (size_t i = slash; i < line.size(); ++i)
        {
            const int high = line[i] == '%' && i + 2 < line.size() ? FromHexDigit(line[i + 1]) : -1;
            const int low = high >= 0 ? FromHexDigit(line[i + 2]) : -1;
            path += low >= 0 ? static_cast<char>(high << 4 | low) : line[i];
            if (low >= 0) i += 2;
        }
        paths.emplace_back(path);
    }
    return paths;
}
}

struct LinuxClipboard::Promise
{
    CopyInfo info;
    GetCopy get;
    std::mutex making;                // Held while the files are mounted, so that two programs do not do it at the same time.
    std::mutex mutex;                 // For the rest.
    std::shared_ptr<FileMount> mount; // The same for everybody who asks: programs remember the paths.
    int again = 0;
};

// Programs still ask when nobody here answers any more, and what would answer may be gone then.
struct LinuxClipboard::Gate
{
    std::mutex mutex;
    bool open = true;
};

// Where a program waits for the data. Closed means: that was all.
class LinuxClipboard::Pipe
{
public:
    explicit Pipe(int end) : m_end(end) { fcntl(end, F_SETFL, fcntl(end, F_GETFL) | O_NONBLOCK); }
    ~Pipe() { Close(); }
    Pipe(const Pipe&) = delete;
    Pipe& operator=(const Pipe&) = delete;

    void Close()
    {
        if (m_end >= 0) close(std::exchange(m_end, -1));
    }
    // Nobody waits any more.
    bool HasGone()
    {
        pollfd p{.fd = m_end, .events = 0, .revents = 0};
        if (m_end >= 0 && poll(&p, 1, 0) > 0 && (p.revents & (POLLERR | POLLHUP))) Close();
        return m_end < 0;
    }
    // False if it has gone before the end.
    bool Write(std::string_view data)
    {
        while (!data.empty() && m_end >= 0)
        {
            const ssize_t n = write(m_end, data.data(), data.size());
            pollfd p{.fd = m_end, .events = POLLOUT, .revents = 0};
            if (n > 0) data.remove_prefix(static_cast<size_t>(n));
            else if (n == 0 || (errno != EINTR && (errno != EAGAIN || poll(&p, 1, WriteTimeoutMs) <= 0))) Close();
        }
        return m_end >= 0;
    }

private:
    int m_end;
};

bool LinuxClipboard::Content::Has(const char* type) const { return std::ranges::find(types, type) != types.end(); }

// What the desktop tells. Everything comes on the thread of Loop, or in Connect.
struct LinuxClipboard::Events
{
    static LinuxClipboard& Self(void* self) { return *static_cast<LinuxClipboard*>(self); }

    static void Global(void* self, wl_registry* registry, uint32_t name, const char* interface, uint32_t /*version*/)
    {
        LinuxClipboard& c = Self(self);
        if (!c.m_seat && !std::strcmp(interface, wl_seat_interface.name))
            c.m_seat = static_cast<wl_seat*>(wl_registry_bind(registry, name, &wl_seat_interface, 1));
        if (!c.m_manager && !std::strcmp(interface, ext_data_control_manager_v1_interface.name))
            c.m_manager = static_cast<ext_data_control_manager_v1*>(
                wl_registry_bind(registry, name, &ext_data_control_manager_v1_interface, 1));
    }
    static void GlobalGone(void* /*self*/, wl_registry* /*registry*/, uint32_t /*name*/) {}

    // First something is announced, then its types, and then it may become the content of the clipboard.
    static void Announce(void* self, ext_data_control_device_v1* /*device*/, ext_data_control_offer_v1* offer)
    {
        Self(self).m_offers.push_back({offer, {}});
        static constexpr ext_data_control_offer_v1_listener Types{.offer = Type};
        ext_data_control_offer_v1_add_listener(offer, &Types, self);
    }
    static void Type(void* self, ext_data_control_offer_v1* offer, const char* type)
    {
        for (Content& content : Self(self).m_offers)
            if (content.offer == offer) content.types.emplace_back(type);
    }
    static Content Take(LinuxClipboard& c, ext_data_control_offer_v1* offer)
    {
        Content content;
        std::erase_if(c.m_offers,
                      [&](Content& known)
                      {
                          if (!offer || known.offer != offer) return false;
                          content = std::move(known);
                          return true;
                      });
        return content;
    }
    static void Select(void* self, ext_data_control_device_v1* /*device*/, ext_data_control_offer_v1* offer)
    {
        LinuxClipboard& c = Self(self);
        c.TakeSelection(Take(c, offer));
        if (offer) ext_data_control_offer_v1_destroy(offer);
    }
    // What is marked with the mouse is no copy.
    static void SelectPrimary(void* self, ext_data_control_device_v1* /*device*/, ext_data_control_offer_v1* offer)
    {
        Take(Self(self), offer);
        if (offer) ext_data_control_offer_v1_destroy(offer);
    }
    static void Finished(void* /*self*/, ext_data_control_device_v1* /*device*/) {}

    // Somebody wants what was promised.
    struct Source
    {
        LinuxClipboard& clipboard;
        PromisePtr promise;
    };
    static void Send(void* data, ext_data_control_source_v1* /*source*/, const char* type, int32_t pipe)
    {
        const auto& source = *static_cast<Source*>(data);
        source.clipboard.Answer(source.promise, type, pipe);
    }
    // Somebody else has the clipboard now.
    static void Cancelled(void* data, ext_data_control_source_v1* source)
    {
        LinuxClipboard& c = static_cast<Source*>(data)->clipboard;
        if (c.m_source == source) c.m_source = nullptr;
        Destroy(source);
    }
    static void Destroy(ext_data_control_source_v1* source)
    {
        delete static_cast<Source*>(ext_data_control_source_v1_get_user_data(source));
        ext_data_control_source_v1_destroy(source);
    }
};

LinuxClipboard::LinuxClipboard(fs::path folder, fs::path mounts)
    : m_folder(std::move(folder)), m_mounts(std::move(mounts)), m_gate(std::make_shared<Gate>())
{
    FileMount::CleanUp(m_mounts);
    m_wake = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    m_works = Connect();
    if (m_works) m_thread = std::thread([this] { Loop(); });
}

LinuxClipboard::~LinuxClipboard()
{
    m_stop = true;
    Wake();
    if (m_thread.joinable()) m_thread.join();
    for (Worker& worker : m_workers) worker.thread.join();
    Disconnect();
    std::vector<std::function<void()>> tasks;
    {
        // The threads of the mounts are still there.
        const std::scoped_lock lock(m_mutex);
        m_promise.reset();
        tasks.swap(m_tasks);
    }
    tasks.clear();
    for (const Mounted& m : m_mounted) m.mount->End();
    m_mounted.clear();
    close(m_wake);
}

void LinuxClipboard::Disconnect()
{
    for (const Content& content : m_offers) ext_data_control_offer_v1_destroy(content.offer);
    m_offers.clear();
    if (m_source) Events::Destroy(std::exchange(m_source, nullptr));
    if (m_device) ext_data_control_device_v1_destroy(std::exchange(m_device, nullptr));
    if (m_manager) ext_data_control_manager_v1_destroy(std::exchange(m_manager, nullptr));
    if (m_seat) wl_seat_destroy(std::exchange(m_seat, nullptr));
    if (m_registry) wl_registry_destroy(std::exchange(m_registry, nullptr));
    if (m_display) wl_display_disconnect(std::exchange(m_display, nullptr));
}

bool LinuxClipboard::Connect()
{
    // What is there already is no copy.
    m_connecting = true;
    m_display = wl_display_connect(nullptr);
    if (!m_display) return false;
    static constexpr wl_registry_listener Globals{.global = Events::Global, .global_remove = Events::GlobalGone};
    m_registry = wl_display_get_registry(m_display);
    wl_registry_add_listener(m_registry, &Globals, this);
    if (wl_display_roundtrip(m_display) < 0 || !m_manager || !m_seat) return false;
    static constexpr ext_data_control_device_v1_listener Device{.data_offer = Events::Announce,
                                                                .selection = Events::Select,
                                                                .finished = Events::Finished,
                                                                .primary_selection = Events::SelectPrimary};
    m_device = ext_data_control_manager_v1_get_data_device(m_manager, m_seat);
    ext_data_control_device_v1_add_listener(m_device, &Device, this);
    const bool connected = wl_display_roundtrip(m_display) >= 0;
    m_connecting = false;
    return connected;
}

void LinuxClipboard::Wake() const
{
    const uint64_t one = 1;
    [[maybe_unused]] const ssize_t written = write(m_wake, &one, sizeof(one));
}

void LinuxClipboard::Do(std::function<void()> task)
{
    {
        const std::scoped_lock lock(m_mutex);
        m_tasks.push_back(std::move(task));
    }
    Wake();
}

// Waits for the desktop or for Wake. False if the desktop has gone.
bool LinuxClipboard::TakeEvents()
{
    while (wl_display_prepare_read(m_display) != 0)
        if (wl_display_dispatch_pending(m_display) < 0) return false;
    wl_display_flush(m_display);
    pollfd both[] = {{.fd = wl_display_get_fd(m_display), .events = POLLIN, .revents = 0},
                     {.fd = m_wake, .events = POLLIN, .revents = 0}};
    poll(both, std::size(both), m_mounted.empty() && m_workers.empty() ? -1 : 1000);
    if (both[0].revents) wl_display_read_events(m_display);
    else wl_display_cancel_read(m_display);
    return wl_display_dispatch_pending(m_display) >= 0;
}

void LinuxClipboard::Loop()
{
    while (!m_stop)
    {
        if (m_works && !TakeEvents())
        {
            m_works = false;
            Disconnect();
        }
        if (!m_works)
        {
            pollfd wake{.fd = m_wake, .events = POLLIN, .revents = 0};
            poll(&wake, 1, static_cast<int>(std::chrono::milliseconds(ReconnectInterval).count()));
            m_works = !m_stop && Connect();
            if (!m_works) Disconnect();
            // The new clipboard is empty.
            PromisePtr promise;
            {
                const std::scoped_lock lock(m_mutex);
                promise = m_promise;
            }
            if (m_works && promise) Put(promise);
        }

        uint64_t count = 0;
        [[maybe_unused]] const ssize_t got = read(m_wake, &count, sizeof(count));
        std::vector<std::function<void()>> tasks;
        {
            const std::scoped_lock lock(m_mutex);
            if (m_works) tasks.swap(m_tasks);
        }
        for (const auto& task : tasks) task();

        TidyUp();
    }
}

void LinuxClipboard::TidyUp()
{
    std::erase_if(m_workers,
                  [](Worker& worker)
                  {
                      if (!*worker.ended) return false;
                      worker.thread.join();
                      return true;
                  });
    std::erase_if(m_mounted,
                  [](Mounted& m)
                  {
                      const auto now = Clock::now();
                      if (m.mount.use_count() > 1) m.promised = now;
                      return now - m.promised > KeepMounted && !m.mount->InUse();
                  });
}

// What somebody has copied on this computer.

void LinuxClipboard::Watch(std::function<void(const CopyInfo&)> onCopy)
{
    {
        const std::scoped_lock lock(m_mutex);
        m_gate = std::make_shared<Gate>();
    }
    const std::scoped_lock lock(m_copyMutex);
    m_onCopy = std::move(onCopy);
}

void LinuxClipboard::Unwatch()
{
    std::shared_ptr<Gate> gate;
    {
        const std::scoped_lock lock(m_mutex);
        gate = m_gate;
    }
    {
        const std::scoped_lock lock(gate->mutex);
        gate->open = false;
    }
    const std::scoped_lock lock(m_copyMutex);
    m_onCopy = {};
}

void LinuxClipboard::TakeSelection(Content content)
{
    if (m_connecting) return;
    if (content.offer && content.Has(OwnType))
    {
        const std::scoped_lock lock(m_mutex);
        // That password has gone, and when our promise goes too, this is not because of a password manager.
        m_secret = false;
        return;
    }
    if (content.offer && (content.Has(RefillType) || content.Has(SelectionType))) return;
    if (content.offer) ++m_copies;
    {
        const std::scoped_lock lock(m_mutex);
        m_promise.reset();
    }
    CopyInfo info;
    std::string text;
    std::vector<fs::path> files;
    if (!content.offer)
    {
        // The program has ended, and what it had is still here. But a password manager takes a password away after a while.
        const std::scoped_lock lock(m_mutex);
        if (!m_secret) return;
    }
    else
    {
        // Files first: some programs offer their names as text too.
        if (content.Has(FilesType)) files = ToPaths(Read(content, FilesType));
        const char* const plain = content.Has(TextType) ? TextType : content.Has("text/plain") ? "text/plain" : nullptr;
        if (!files.empty()) info = {CopyKind::Files, static_cast<uint16_t>(std::min<size_t>(files.size(), UINT16_MAX))};
        else if (plain)
        {
            text = Read(content, plain);
            std::erase(text, '\r');
            info = {CopyKind::Text, 1};
        }
        else info.count = content.types.empty() ? 0 : 1;
    }
    {
        const std::scoped_lock lock(m_mutex);
        m_own = info;
        m_text = std::move(text);
        m_files = std::move(files);
        m_secret = content.offer && content.Has(SecretType);
    }
    const std::scoped_lock lock(m_copyMutex);
    if (m_onCopy) m_onCopy(info);
}

std::string LinuxClipboard::Read(const Content& content, const char* type) const
{
    int ends[2];
    if (pipe2(ends, O_CLOEXEC) != 0) return {};
    ext_data_control_offer_v1_receive(content.offer, type, ends[1]);
    wl_display_flush(m_display);
    close(ends[1]);
    std::string all;
    char part[16 * 1024];
    pollfd p{.fd = ends[0], .events = POLLIN, .revents = 0};
    // One byte more than can be sent shows that it is too large.
    while (all.size() <= MaxTextSize && poll(&p, 1, ReadTimeoutMs) > 0)
    {
        const ssize_t n = read(ends[0], part, sizeof(part));
        if (n <= 0) break;
        all.append(part, static_cast<size_t>(n));
    }
    close(ends[0]);
    return all;
}

std::optional<std::string> LinuxClipboard::ReadText()
{
    const std::scoped_lock lock(m_mutex);
    return m_own.kind == CopyKind::Text ? std::optional(m_text) : std::nullopt;
}

std::vector<fs::path> LinuxClipboard::ReadFiles()
{
    const std::scoped_lock lock(m_mutex);
    return m_files;
}

// What another computer has copied.

void LinuxClipboard::Offer(const CopyInfo& info, GetCopy get)
{
    // This desktop does not let InputHop use the clipboard: nobody would ever take it.
    if (!m_thread.joinable()) return;
    std::shared_ptr<Gate> gate;
    {
        const std::scoped_lock lock(m_mutex);
        gate = m_gate;
    }
    const auto promise = std::make_shared<Promise>();
    promise->info = info;
    promise->get = [info, gate, get = std::move(get)](bool everything)
    {
        {
            const std::scoped_lock lock(gate->mutex);
            if (gate->open) return get(everything);
        }
        const auto none = std::make_shared<Fetch>(0, info, fs::path(), nullptr, [] {}, false);
        none->Fail(CopyProblem::Gone);
        return none;
    };
    Do([this, promise] { Put(promise); });
}

void LinuxClipboard::Withdraw()
{
    Do(
        [this]
        {
            {
                const std::scoped_lock lock(m_mutex);
                if (!std::exchange(m_promise, nullptr)) return;
            }
            // Not an empty clipboard: that would also take away what somebody has copied in this moment.
            if (m_source) Events::Destroy(std::exchange(m_source, nullptr));
        });
}

void LinuxClipboard::Put(const PromisePtr& promise)
{
    // Somebody may have copied something just now, and we have not heard about it yet.
    const uint32_t copies = m_copies;
    if (wl_display_roundtrip(m_display) < 0 || m_copies != copies) return;
    static constexpr ext_data_control_source_v1_listener Listener{.send = Events::Send, .cancelled = Events::Cancelled};
    ext_data_control_source_v1* const source = ext_data_control_manager_v1_create_data_source(m_manager);
    ext_data_control_source_v1_add_listener(source, &Listener, new Events::Source{*this, promise});
    if (promise->info.kind == CopyKind::Text)
        for (const char* type : {TextType, "text/plain", "UTF8_STRING"}) ext_data_control_source_v1_offer(source, type);
    else ext_data_control_source_v1_offer(source, FilesType);
    for (const char* type : {SecretType, OwnType}) ext_data_control_source_v1_offer(source, type);
    ext_data_control_device_v1_set_selection(m_device, source);
    // The one before gets its Cancelled.
    m_source = source;
    const std::scoped_lock lock(m_mutex);
    m_promise = promise;
}

// A program has given up, and Qt remembers that as an empty clipboard until there is a new one.
void LinuxClipboard::PutAgain(const PromisePtr& promise)
{
    Do(
        [this, promise]
        {
            {
                const std::scoped_lock lock(m_mutex, promise->mutex);
                if (m_promise != promise || ++promise->again > MaxAgain) return;
            }
            Put(promise);
        });
}

// The files have changed on the other computer since a program has asked for their names, and programs remember the answer until
// there is a new clipboard.
void LinuxClipboard::PutAnew(const PromisePtr& promise)
{
    Do(
        [this, promise]
        {
            {
                const std::scoped_lock lock(m_mutex, promise->mutex);
                if (m_promise != promise) return;
                promise->mount.reset();
            }
            Put(promise);
        });
}

void LinuxClipboard::Answer(const PromisePtr& promise, const std::string& type, int pipe)
{
    Worker worker{.thread = {}, .ended = std::make_shared<std::atomic<bool>>(false)};
    worker.thread = std::thread(
        [this, promise, type, end = pipe, ended = worker.ended]
        {
            // A reader that has gone must not end the whole program.
            sigset_t signals;
            sigemptyset(&signals);
            sigaddset(&signals, SIGPIPE);
            pthread_sigmask(SIG_BLOCK, &signals, nullptr);
            {
                Pipe pipe(end);
                // Plasma stands still until it has this one.
                if (type == SecretType) pipe.Write("secret");
                else if (type == FilesType) AnswerFiles(promise, pipe);
                else if (type != OwnType) AnswerText(promise, pipe);
            }
            *ended = true;
            Wake();
        });
    m_workers.push_back(std::move(worker));
}

void LinuxClipboard::AnswerText(const PromisePtr& promise, Pipe& pipe)
{
    const std::shared_ptr<Fetch> fetch = promise->get(true);
    const auto until = Clock::now() + fetch->PatienceLeft();
    for (uint64_t seen = 0; !fetch->Ended(); seen = fetch->WaitForChange(seen, LookInterval))
        if (!pipe.HasGone() && Clock::now() > until && fetch->SetLate()) pipe.Close();
    // After a failure too: another attempt may work.
    if (fetch->Failed() || pipe.HasGone() || !pipe.Write(fetch->Text())) PutAgain(promise);
}

// Not a paste yet: Dolphin asks as soon as its window comes to the front. So only the names come, and the content when somebody
// reads the files.
void LinuxClipboard::AnswerFiles(const PromisePtr& promise, Pipe& pipe)
{
    std::shared_ptr<FileMount> mount;
    {
        const std::scoped_lock lock(promise->mutex);
        mount = promise->mount;
    }
    if (!mount)
    {
        const std::shared_ptr<Fetch> fetch = promise->get(false);
        const auto start = Clock::now();
        auto wrote = start;
        for (uint64_t seen = 0; !fetch->Listed() && !fetch->Ended(); seen = fetch->WaitForChange(seen, LookInterval))
        {
            const auto now = Clock::now();
            if (now - start > ListPatience) pipe.Close();
            if (now - wrote < KeepAwake) continue;
            wrote = now;
            pipe.Write("\r\n");
        }
        // Dolphin asks again when its window comes to the front the next time.
        if (!fetch->Listed()) return;
        mount = Mount(promise, fetch);
    }
    // This system does not let InputHop mount anything.
    if (!mount) return;
    std::string list;
    for (const fs::path& path : mount->Tops()) list += ToUri(path) + "\r\n";
    if (!pipe.Write(list)) PutAgain(promise);
}

std::shared_ptr<FileMount> LinuxClipboard::Mount(const PromisePtr& promise, const std::shared_ptr<Fetch>& fetch)
{
    const std::scoped_lock one(promise->making);
    {
        const std::scoped_lock lock(promise->mutex);
        // Somebody else has asked at the same time.
        if (promise->mount) return promise->mount;
    }
    fs::path place;
    {
        const std::scoped_lock lock(m_mutex);
        place = m_mounts / std::to_string(++m_mountNumber);
    }
    const auto onOutdated = [this, weak = std::weak_ptr(promise)]
    {
        if (const PromisePtr known = weak.lock()) PutAnew(known);
    };
    std::shared_ptr<FileMount> mount = FileMount::Make(place, fetch, promise->get, onOutdated);
    m_canMount = mount != nullptr;
    if (!mount) return nullptr;
    Do([this, mount] { m_mounted.push_back({mount, Clock::now()}); });
    const std::scoped_lock lock(promise->mutex);
    promise->mount = mount;
    return mount;
}
