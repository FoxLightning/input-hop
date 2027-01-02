#include "MacClipboard.h"

#include <mach-o/dyld.h>
#include <algorithm>
#include <atomic>
#include <string>

#include "MacGuard.h"
#include "Transfer.h"

namespace fs = std::filesystem;

namespace
{
using Clock = std::chrono::steady_clock;

// macOS does not tell about a copy, so everybody looks at the number of changes. That costs nothing.
constexpr NSTimeInterval LookEvery = 0.3;
constexpr NSTimeInterval WaitStep = 0.05;
constexpr int64_t ReadStep = 100 * NSEC_PER_MSEC;
// The number moves a moment before the content is there. Whoever empties the pasteboard leaves it so.
constexpr int LooksAtNothing = 2;
// Finder may still copy files out of our folder, to a slow disk for a long time. It does not tell when it is done.
constexpr uint64_t SlowDisk = 5 << 20; // In a second.
std::chrono::seconds TimeToCopy(uint64_t size) { return std::chrono::seconds(size / SlowDisk); }
// Finder 26 was tried. With a later one, first look in docs/ADR/008_Clipboard.md what to try.
constexpr NSInteger FinderThatWaits = 26;
// Until the guard is there, and until Finder has taken all the paths. Both take only a moment.
constexpr std::chrono::seconds GuardPatience{5}, PathsPatience{5};
// A program that reads every change of the pasteboard would otherwise begin a new attempt after every failure, without end.
constexpr std::chrono::milliseconds PauseBeforeAgain[] = {std::chrono::seconds(0), std::chrono::seconds(2),
                                                          std::chrono::seconds(10), std::chrono::seconds(60)};

// Programs that keep a history, Spotlight too, leave out what has this mark. Otherwise they would read every promise at once.
NSString* const TransientMark = @"org.nspasteboard.TransientType";
// What another device has copied. Without it Finder fetches the files as soon as somebody opens its menu, and stands still
// meanwhile. With it, it only counts them until somebody pastes. Apple does not describe it: seen in Finder 26.0.
NSString* const RemoteMark = @"com.apple.is-remote-clipboard";
// Left behind by an InputHop that has crashed: nobody can keep that promise.
NSString* const OwnMark = @"io.github.foxlightning.inputhop.offer";

void OnMain(dispatch_block_t work)
{
    if (NSThread.isMainThread) work();
    else dispatch_async(dispatch_get_main_queue(), work);
}

NSString* FromUtf8Text(const std::string& text)
{
    return [[NSString alloc] initWithBytes:text.data() length:text.size() encoding:NSUTF8StringEncoding];
}

NSData* ToTextData(const Fetch& fetch) { return [NSData dataWithBytes:fetch.Text().data() length:fetch.Text().size()]; }

NSData* ToUrlData(const fs::path& path) { return [NSURL fileURLWithPath:FromUtf8Text(path.string())].dataRepresentation; }
}

// One promise, from Offer until the next one. Longer if it is late, see Shared::late.
struct Promised
{
    CopyInfo info;
    SystemClipboard::GetCopy get; // Empty after PutBack: the other computer may have something else by now.
    std::shared_ptr<Fetch> fetch; // Since the first item was wanted.
    Clock::time_point since;
    std::optional<Clock::time_point> arrived; // It was late, and is here now.
    fs::path first;                           // Then one of its files.
    std::unique_ptr<Fetch::Hold> hold;        // The user still has to paste them, and after PutBack they cannot come again.
    std::vector<__weak NSPasteboardItem*> items;
    bool late = false;  // A program did not wait any longer.
    bool spent = false; // It got nothing, and macOS does not ask for that item again.
    size_t again = 0;   // How often it was written again after a failure.
};

@interface PromisedItem : NSObject <NSPasteboardItemDataProvider>
@end

// Only on the main thread, except for watching.
struct MacClipboard::Shared : std::enable_shared_from_this<Shared>
{
    NSPasteboard* pasteboard = nil;
    MacPatience patience;
    std::atomic<bool> watching{false};
    std::atomic<int> order{0}; // Of Offer and Withdraw: they come from different threads, and only the last one counts.

    std::function<void(const CopyInfo&)> onCopy;
    std::function<void()> onReady;
    std::optional<Late> told; // What onReady has told last.
    NSTimer* timer = nil;
    NSInteger seen = 0; // The number of the change that is known already.
    int copies = 0;     // That Look has found.
    int looksAtNothing = 0;
    bool isEmpty = false; // Since that change. A slow program may still fill it.

    std::shared_ptr<Promised> promise; // What is in the pasteboard from here, or null.
    int waiting = 0;                   // Programs that wait for an item. One may come while another one waits.
    std::function<void()> afterwards;  // Would take the pasteboard away from them, so it comes when they have gone.
    // Files that a program has got, and when it could do so for the last time.
    struct Kept
    {
        std::shared_ptr<Fetch> fetch;
        Clock::time_point since;
        Clock::duration copying{}; // So long Finder may need for them.
    };
    std::vector<Kept> kept;
    // What came too late for the program that has pasted it. Until somebody pastes it again or does not want it any more, whatever
    // is in the pasteboard meanwhile.
    std::vector<std::shared_ptr<Promised>> late;
    // Finder has the paths already, and waits for the files.
    struct Guarded
    {
        std::unique_ptr<MacGuard> guard;
        std::shared_ptr<Promised> one;
        Clock::time_point since;
        bool isPromisedAgain = false;
    };
    std::vector<Guarded> guarded;
    MacFinder finder;

    void Look()
    {
        LetGo();
        const NSInteger now = pasteboard.changeCount;
        if (now == seen && !isEmpty) return LookForFiles();
        const CopyInfo info = Info();
        const bool nothing = info == CopyInfo{};
        if (nothing && (now == seen || ++looksAtNothing <= LooksAtNothing)) return;
        looksAtNothing = 0;
        isEmpty = nothing;
        seen = now;
        promise.reset();
        if (!nothing) ++copies;
        if (onCopy) onCopy(info);
    }

    // Finder can also move files, and macOS gives their old paths to everybody who pastes after that.
    void LookForFiles()
    {
        if (!promise || !promise->fetch || promise->info.kind == CopyKind::Text || waiting || promise->spent) return;
        if (!promise->fetch->Ended() || promise->fetch->Failed()) return;
        const std::vector<fs::path> files = promise->fetch->Tops();
        std::error_code error;
        // InputHop itself may have deleted them too.
        if (!promise->fetch->IsDropped() && (files.empty() || fs::exists(files.front(), error))) return;
        if (promise->get) WritePromise(CopyInfo(promise->info), GetCopy(promise->get));
        // After PutBack they cannot come again. Look tells everybody that there is nothing any more.
        else [pasteboard clearContents];
    }

    void Keep(const std::shared_ptr<Fetch>& fetch)
    {
        const auto known = std::ranges::find(kept, fetch, &Kept::fetch);
        if (known != kept.end()) known->since = Clock::now();
        else kept.push_back({fetch, Clock::now(), TimeToCopy(TotalSize(fetch->Entries()))});
    }

    // Deleting thousands of files takes a while, and the main thread has other things to do.
    void LetGo()
    {
        std::vector<std::shared_ptr<Fetch>> old;
        const auto now = Clock::now();
        const auto least = kept.size() > 1 ? patience.keepOld : patience.keep;
        // As long as they are in the pasteboard, Finder may begin with them at any time.
        for (Kept& k : kept)
            if (promise && promise->fetch == k.fetch) k.since = now;
        std::erase_if(kept,
                      [&](const Kept& k)
                      {
                          if (now - k.since < least + k.copying) return false;
                          old.push_back(k.fetch);
                          return true;
                      });
        if (old.empty()) return;
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
          (void)old;
        });
    }

    // Only the types, not the content: that is read when somebody pastes.
    [[nodiscard]] CopyInfo Info() const
    {
        NSInteger files = 0;
        for (NSPasteboardItem* item in pasteboard.pasteboardItems)
            if ([item.types containsObject:NSPasteboardTypeFileURL]) ++files;
        if (files) return {CopyKind::Files, static_cast<uint16_t>(std::min<NSInteger>(files, UINT16_MAX))};
        if ([pasteboard.types containsObject:NSPasteboardTypeString]) return {CopyKind::Text, 1};
        return {CopyKind::None, static_cast<uint16_t>(pasteboard.types.count ? 1 : 0)};
    }

    // Now, or when nobody waits any more.
    void WhenFree(std::function<void()> work)
    {
        if (waiting)
        {
            afterwards = std::move(work);
            return;
        }
        afterwards = {};
        work();
    }

    void Write(NSArray<NSPasteboardItem*>* items)
    {
        NSData* const empty = NSData.data;
        for (NSString* mark in @[ TransientMark, RemoteMark, OwnMark ]) [items.firstObject setData:empty forType:mark];
        // Otherwise an iPhone nearby would get the promise too, and read it at once.
        // Not the number after it: somebody may copy something in this very moment.
        seen = [pasteboard prepareForNewContentsWithOptions:NSPasteboardContentsCurrentHostOnly];
        isEmpty = false;
        [pasteboard writeObjects:items];
    }

    void WritePromise(const CopyInfo& info, GetCopy get);
    void WriteItems(size_t count);
    void WriteContent();
    // Somebody pastes. Gives all items at once what has come, or none of them if it did not work or takes too long.
    void Fulfil(const std::shared_ptr<Promised>& wanted);
    [[nodiscard]] bool TakesTooLong(const Promised& wanted) const;
    void GoOnWhile(const std::function<bool()>& waits);
    // Whether Finder may have the paths now, although not everything is there.
    bool Guard(const std::shared_ptr<Promised>& wanted);
    void LookAfterGuarded();
    void AfterPaste();

    [[nodiscard]] bool IsOurs() const { return promise && pasteboard.changeCount == seen; }

    // Looks after one of late, again and again, until it is not there any more.
    void Follow(const std::shared_ptr<Promised>& one);
    void LookAfter(const std::shared_ptr<Promised>& one);
    // Somebody has got it, or can still paste it without help.
    void Unfollow(const std::shared_ptr<Fetch>& fetch);
    // Nobody wants it any more.
    void Drop(const std::shared_ptr<Promised>& one);
    [[nodiscard]] bool Follows(const std::shared_ptr<Promised>& one) const { return std::ranges::find(late, one) != late.end(); }
    [[nodiscard]] bool IsInPasteboard(const std::shared_ptr<Promised>& one) const { return promise == one && IsOurs(); }
    [[nodiscard]] std::shared_ptr<Promised> Shown() const;
    void TellReady();
    void PutBack(const std::shared_ptr<Promised>& one);
};

// One promised text, or one of the promised files. macOS keeps it as long as the promise is in the pasteboard.
@implementation PromisedItem {
@public
    std::weak_ptr<MacClipboard::Shared> _shared;
    std::shared_ptr<Promised> _promise;
}

// Somebody pastes. macOS remembers the answer, so this comes only once for every item.
- (void)pasteboard:(NSPasteboard*)pasteboard item:(NSPasteboardItem*)item provideDataForType:(NSPasteboardType)type
{
    (void)pasteboard;
    (void)type;
    // If the pasteboard has changed in between, this one may belong to somebody else.
    (void)item;
    const std::shared_ptr<MacClipboard::Shared> shared = _shared.lock();
    if (shared && shared->promise == _promise) shared->Fulfil(_promise);
}

@end

void MacClipboard::Shared::WritePromise(const CopyInfo& info, GetCopy get)
{
    promise = std::make_shared<Promised>();
    promise->info = info;
    promise->get = std::move(get);
    WriteItems(info.kind == CopyKind::Text ? 1 : info.count);
}

void MacClipboard::Shared::WriteItems(size_t count)
{
    const bool isText = promise->info.kind == CopyKind::Text;
    promise->items.clear();
    NSMutableArray<NSPasteboardItem*>* items = [NSMutableArray array];
    for (size_t i = 0; i < count; ++i)
    {
        PromisedItem* provider = [[PromisedItem alloc] init];
        provider->_shared = weak_from_this();
        provider->_promise = promise;
        NSPasteboardItem* item = [[NSPasteboardItem alloc] init];
        promise->items.push_back(item);
        [item setDataProvider:provider forTypes:@[ isText ? NSPasteboardTypeString : NSPasteboardTypeFileURL ]];
        [items addObject:item];
    }
    Write(items);
}

// Everything is there, and whoever pastes now has it at once. This is a promise too: otherwise nobody would know that somebody has
// pasted it.
void MacClipboard::Shared::WriteContent()
{
    const size_t count = promise->info.kind == CopyKind::Text ? 1 : promise->fetch->Tops().size();
    if (count) WriteItems(count);
}

bool MacClipboard::Shared::TakesTooLong(const Promised& wanted) const
{
    const auto time = Clock::now() - wanted.since;
    if (wanted.late || time >= patience.end) return true;
    // Nobody knows how far a text is.
    if (wanted.info.kind == CopyKind::Text) return time >= patience.text;
    return time >= patience.look && patience.most * wanted.fetch->State().percent < time * 100;
}

// Like a dialog: events, timers and the main queue go on.
void MacClipboard::Shared::GoOnWhile(const std::function<bool()>& waits)
{
    ++waiting;
    while (waits())
    {
        @autoreleasepool
        {
            NSEvent* event = [NSApp nextEventMatchingMask:NSEventMaskAny
                                                untilDate:[NSDate dateWithTimeIntervalSinceNow:WaitStep]
                                                   inMode:NSDefaultRunLoopMode
                                                  dequeue:YES];
            if (event) [NSApp sendEvent:event];
        }
    }
    --waiting;
}

bool MacClipboard::Shared::Guard(const std::shared_ptr<Promised>& wanted)
{
    if (!MacGuard::CanGuard(*wanted->fetch)) return false;
    // It is pasted in two places.
    if (std::ranges::any_of(guarded, [&](const Guarded& g) { return g.guard->Files() == wanted->fetch; })) return true;
    auto guard = std::make_unique<MacGuard>(wanted->fetch, finder.guard);
    const auto start = Clock::now();
    GoOnWhile([&] { return !guard->IsReady() && !guard->HasFailed() && Clock::now() - start < GuardPatience; });
    if (!guard->IsReady() || wanted->fetch->Failed()) return false;
    guarded.push_back({std::move(guard), wanted, Clock::now()});
    if (guarded.size() == 1) LookAfterGuarded();
    return true;
}

void MacClipboard::Shared::LookAfterGuarded()
{
    std::vector<std::shared_ptr<Promised>> failed;
    std::erase_if(guarded,
                  [&](Guarded& g)
                  {
                      if (g.guard->LetGo()) return false;
                      // Finder still has to copy what has come last.
                      if (g.one->fetch->Failed()) failed.push_back(g.one);
                      else Keep(g.one->fetch);
                      return true;
                  });
    for (Guarded& g : guarded)
    {
        // macOS remembers the answer that Finder has got, and would give it to every other program too. So they have to ask again,
        // but not before Finder has all of the paths.
        if (g.isPromisedAgain || waiting || (!g.guard->WasAsked() && Clock::now() - g.since < PathsPatience)) continue;
        g.isPromisedAgain = true;
        if (IsInPasteboard(g.one)) WriteContent();
    }
    for (const std::shared_ptr<Promised>& one : failed)
    {
        if (!IsInPasteboard(one)) continue;
        // So that it can be pasted again.
        one->spent = true;
        AfterPaste();
    }
    if (guarded.empty()) return;
    const std::shared_ptr<Shared> self = shared_from_this();
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, ReadStep), dispatch_get_main_queue(), ^{
      self->LookAfterGuarded();
    });
}

void MacClipboard::Shared::Fulfil(const std::shared_ptr<Promised>& wanted)
{
    if (!wanted->fetch)
    {
        wanted->fetch = wanted->get(true);
        wanted->since = Clock::now();
    }
    Fetch& fetch = *wanted->fetch;
    const bool isFinder = wanted->info.kind != CopyKind::Text && finder.pastes();
    GoOnWhile(
        [&]
        {
            if (fetch.Ended()) return false;
            const auto time = Clock::now() - wanted->since;
            // With the list it can have the paths, so this is worth waiting for.
            if (isFinder && !fetch.Listed()) return time < patience.end;
            return !TakesTooLong(*wanted) && !(isFinder && time >= patience.finder && MacGuard::CanGuard(fetch));
        });
    const bool hasPaths = isFinder && !fetch.Ended() && Guard(wanted);

    // All or nothing: a program that gets only some of the files says nothing about the others.
    const bool isNew = !fetch.Ended() && !wanted->late && !hasPaths;
    if (isNew)
    {
        wanted->late = true;
        Unfollow(wanted->fetch);
        wanted->hold = std::make_unique<Fetch::Hold>(wanted->fetch);
        late.push_back(wanted);
    }
    if ((wanted->late && !hasPaths) || fetch.Failed()) wanted->spent = true;
    else if (wanted->info.kind == CopyKind::Text)
        [wanted->items.front() setData:ToTextData(fetch) forType:NSPasteboardTypeString];
    else
    {
        // Now all of them: otherwise macOS asks for each, and that takes seconds for some hundred. There may be fewer than were
        // promised, if some had to be left out.
        const std::vector<fs::path> files = fetch.Tops();
        for (size_t i = 0; i < std::min(files.size(), wanted->items.size()); ++i)
            if (NSData* data = ToUrlData(files[i])) [wanted->items[i] setData:data forType:NSPasteboardTypeFileURL];
        Keep(wanted->fetch);
    }
    // Finder may still get nothing, and another program may be waiting for it too.
    if (!wanted->spent && !hasPaths) Unfollow(wanted->fetch);
    // Not from in here: the program is still waiting for this answer.
    const std::shared_ptr<Shared> self = shared_from_this();
    const std::shared_ptr<Promised> one = wanted;
    dispatch_async(dispatch_get_main_queue(), ^{
      self->AfterPaste();
      if (isNew) self->Follow(one);
    });
}

// Makes it possible to paste again after a failure. For what is late, see Follow.
void MacClipboard::Shared::AfterPaste()
{
    TellReady();
    if (waiting) return;
    if (afterwards) return std::exchange(afterwards, {})();
    if (!IsOurs() || !promise->spent || !promise->fetch->Failed()) return;
    const std::shared_ptr<Promised> old = promise;
    const std::shared_ptr<Shared> self = shared_from_this();
    if (old->again >= std::size(PauseBeforeAgain)) return;
    const std::chrono::nanoseconds pause = PauseBeforeAgain[old->again];
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, pause.count()), dispatch_get_main_queue(), ^{
      if (self->waiting || self->promise != old || !self->IsOurs()) return;
      self->WritePromise(old->info, old->get);
      self->promise->again = old->again + 1;
    });
}

void MacClipboard::Shared::Follow(const std::shared_ptr<Promised>& one)
{
    if (!Follows(one)) return;
    // Whoever waits just now would get nothing if the pasteboard changed.
    if (one->fetch->Ended() && !waiting && !afterwards) LookAfter(one);
    const std::shared_ptr<Shared> self = shared_from_this();
    const std::shared_ptr<Promised> same = one;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, ReadStep), dispatch_get_main_queue(), ^{
      self->Follow(same);
    });
}

// It has come, or never will.
void MacClipboard::Shared::LookAfter(const std::shared_ptr<Promised>& one)
{
    const bool isText = one->info.kind == CopyKind::Text;
    if (!one->arrived)
    {
        if (one->fetch->Failed())
        {
            Drop(one);
            if (IsInPasteboard(one)) AfterPaste();
            return;
        }
        one->arrived = Clock::now();
        one->late = one->spent = false;
        if (const std::vector<fs::path> files = one->fetch->Tops(); !isText && !files.empty()) one->first = files.front();
        if (IsInPasteboard(one)) WriteContent();
    }
    const bool isShort = one->fetch->EndedAt() - one->since < patience.away;
    std::error_code error;
    // A text comes within seconds, so it can be copied once more. And files can be deleted by another program.
    const bool isGone = isText ? !IsInPasteboard(one) : one->first.empty() || !fs::exists(one->first, error);
    if (isGone || (isShort && Clock::now() - *one->arrived >= patience.ready)) Drop(one);
    else if (!isText) Keep(one->fetch);
    TellReady();
}

void MacClipboard::Shared::Unfollow(const std::shared_ptr<Fetch>& fetch)
{
    std::erase_if(late,
                  [&](const std::shared_ptr<Promised>& one)
                  {
                      if (one->fetch != fetch) return false;
                      if (one->get) one->hold.reset();
                      return true;
                  });
}

void MacClipboard::Shared::Drop(const std::shared_ptr<Promised>& one)
{
    Unfollow(one->fetch);
    // Then it can still be pasted.
    if (promise && promise->fetch == one->fetch) return;
    // Nobody has got its files, and nobody can any more. Deleting them takes a while, and the main thread has other things to do.
    std::erase_if(kept, [&](const Kept& k) { return k.fetch == one->fetch; });
    dispatch_async_f(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), new std::shared_ptr<Fetch>(std::move(one->fetch)),
                     [](void* fetch) { delete static_cast<std::shared_ptr<Fetch>*>(fetch); });
}

std::shared_ptr<Promised> MacClipboard::Shared::Shown() const
{
    std::shared_ptr<Promised> shown;
    for (const std::shared_ptr<Promised>& one : late)
        if (one->arrived && (!shown || !IsInPasteboard(shown))) shown = one;
    return shown;
}

void MacClipboard::Shared::TellReady()
{
    const std::shared_ptr<Promised> shown = Shown();
    std::optional<Late> now;
    if (shown) now = {shown->fetch->State().getting, shown->fetch->From(), IsInPasteboard(shown)};
    if (now == told) return;
    told = std::move(now);
    if (onReady) onReady();
}

void MacClipboard::Shared::PutBack(const std::shared_ptr<Promised>& one)
{
    if (!Follows(one) || IsInPasteboard(one)) return;
    one->get = {};
    promise = one;
    WriteContent();
    Unfollow(one->fetch);
    TellReady();
    // The user has done this, so it is a copy. Otherwise another computer that pastes what was copied here before would get these
    // files for it.
    ++copies;
    if (onCopy) onCopy(Info());
}

bool MacFinder::IsInFront()
{
    if (NSProcessInfo.processInfo.operatingSystemVersion.majorVersion != FinderThatWaits) return false;
    return [NSWorkspace.sharedWorkspace.frontmostApplication.bundleIdentifier isEqualToString:@"com.apple.finder"];
}

fs::path MacFinder::OwnProgram()
{
    std::string path(PATH_MAX, '\0');
    auto size = static_cast<uint32_t>(path.size());
    return _NSGetExecutablePath(path.data(), &size) == 0 ? fs::path(path.c_str()) : fs::path();
}

MacClipboard::MacClipboard(fs::path folder, NSPasteboard* pasteboard, MacPatience patience, MacFinder finder)
    : m_folder(std::move(folder)), m_shared(std::make_shared<Shared>())
{
    m_shared->pasteboard = pasteboard;
    m_shared->patience = patience;
    m_shared->finder = std::move(finder);
    if ([pasteboard.types containsObject:OwnMark]) [pasteboard clearContents];
    m_shared->seen = pasteboard.changeCount;
}

MacClipboard::~MacClipboard()
{
    Unwatch();
    m_shared->onReady = {};
    m_shared->late.clear();
    m_shared->guarded.clear();
}

std::chrono::seconds MacClipboard::MayStillRead(uint64_t size) const { return TimeToCopy(size); }

void MacClipboard::OnReady(std::function<void()> changed) { m_shared->onReady = std::move(changed); }

std::optional<MacClipboard::Late> MacClipboard::Ready() const { return m_shared->told; }

void MacClipboard::PutBack()
{
    if (const std::shared_ptr<Promised> one = m_shared->Shown())
        m_shared->WhenFree([shared = m_shared, one] { shared->PutBack(one); });
}

void MacClipboard::Dismiss()
{
    if (const std::shared_ptr<Promised> one = m_shared->Shown()) m_shared->Drop(one);
    m_shared->TellReady();
}

void MacClipboard::End()
{
    Unwatch();
    ++m_shared->order;
    m_shared->late.clear();
    m_shared->guarded.clear();
    m_shared->afterwards = {};
    if (m_shared->IsOurs()) m_shared->seen = [m_shared->pasteboard clearContents];
    m_shared->promise.reset();
}

bool MacClipboard::IsLate() const { return m_shared->promise && m_shared->promise->late; }

fs::path MacClipboard::OwnFolder()
{
    NSURL* caches = [NSFileManager.defaultManager URLsForDirectory:NSCachesDirectory inDomains:NSUserDomainMask].firstObject;
    NSString* name = NSBundle.mainBundle.bundleIdentifier ?: @"InputHop";
    return fs::path(caches.path.fileSystemRepresentation) / name.UTF8String / "Clipboard";
}

void MacClipboard::Watch(std::function<void(const CopyInfo&)> onCopy)
{
    const std::shared_ptr<Shared> shared = m_shared;
    shared->watching = true;
    OnMain(^{
      shared->onCopy = onCopy;
      // What is there already at the beginning is no copy.
      shared->seen = shared->pasteboard.changeCount;
      [shared->timer invalidate];
      shared->timer = [NSTimer timerWithTimeInterval:LookEvery
                                             repeats:YES
                                               block:^(NSTimer* timer) {
                                                 (void)timer;
                                                 shared->Look();
                                               }];
      // Also while a menu is open.
      [NSRunLoop.mainRunLoop addTimer:shared->timer forMode:NSRunLoopCommonModes];
    });
}

void MacClipboard::Unwatch()
{
    const std::shared_ptr<Shared> shared = m_shared;
    shared->watching = false;
    OnMain(^{
      shared->onCopy = {};
      [shared->timer invalidate];
      shared->timer = nil;
    });
}

// The main thread may be waiting for the end of this very thread. So nobody waits for it after Unwatch, and then it reads later
// than this returns. So read is no reference.
template <class T>
static T Read(const std::shared_ptr<std::atomic<bool>>& watching, std::function<T()> read)
{
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    const auto given = std::make_shared<T>();
    dispatch_async(dispatch_get_main_queue(), ^{
      *given = read();
      dispatch_semaphore_signal(done);
    });
    while (*watching)
        if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, ReadStep)) == 0) return std::move(*given);
    return {};
}

std::optional<std::string> MacClipboard::ReadText()
{
    const std::shared_ptr<Shared> shared = m_shared;
    return Read<std::optional<std::string>>({shared, &shared->watching},
                                            [shared]() -> std::optional<std::string>
                                            {
                                                NSString* text = [shared->pasteboard stringForType:NSPasteboardTypeString];
                                                if (!text) return std::nullopt;
                                                text = [text stringByReplacingOccurrencesOfString:@"\r\n" withString:@"\n"];
                                                text = [text stringByReplacingOccurrencesOfString:@"\r" withString:@"\n"];
                                                // Not UTF8String: a text may have zeros in it.
                                                NSData* data = [text dataUsingEncoding:NSUTF8StringEncoding
                                                                  allowLossyConversion:YES];
                                                return std::string(static_cast<const char*>(data.bytes), data.length);
                                            });
}

std::vector<fs::path> MacClipboard::ReadFiles()
{
    const std::shared_ptr<Shared> shared = m_shared;
    return Read<std::vector<fs::path>>({shared, &shared->watching},
                                       [shared]
                                       {
                                           std::vector<fs::path> files;
                                           NSArray<NSURL*>* urls =
                                               [shared->pasteboard readObjectsForClasses:@[ NSURL.class ]
                                                                                 options:@{
                                                                                     NSPasteboardURLReadingFileURLsOnlyKey : @YES
                                                                                 }];
                                           for (NSURL* url in urls)
                                               if (const char* path = url.filePathURL.fileSystemRepresentation)
                                                   files.emplace_back(path);
                                           return files;
                                       });
}

void MacClipboard::Offer(const CopyInfo& info, GetCopy get)
{
    const std::shared_ptr<Shared> shared = m_shared;
    const CopyInfo copy = info;
    const int number = ++shared->order;
    OnMain(^{
      const int copies = shared->copies;
      shared->WhenFree(
          [shared, copy, get, number, copies]
          {
              // Something newer has come while this one waited.
              if (number != shared->order || copies != shared->copies) return;
              // Somebody has just copied something here: that one is newer. But an emptied pasteboard is no copy.
              if (shared->pasteboard.changeCount != shared->seen && shared->Info() != CopyInfo{}) return shared->Look();
              shared->WritePromise(copy, get);
          });
    });
}

void MacClipboard::Withdraw()
{
    const std::shared_ptr<Shared> shared = m_shared;
    const int number = ++shared->order;
    OnMain(^{
      shared->WhenFree(
          [shared, number]
          {
              if (number != shared->order) return;
              if (shared->IsOurs()) shared->seen = [shared->pasteboard clearContents];
              shared->promise.reset();
          });
    });
}
