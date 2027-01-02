#include "MacGuard.h"

#import <Foundation/Foundation.h>
#include <crt_externs.h>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <map>

namespace fs = std::filesystem;

namespace
{
// What the guard says.
constexpr char Ready = 'r', Asked = 'a';

void CloseFd(int& fd)
{
    if (fd >= 0) close(fd);
    fd = -1;
}

// Both ends are not for other programs that InputHop starts: as long as one of them has it, the guard would not notice the end.
bool MakePipe(int (&ends)[2])
{
    if (pipe(ends) != 0) return false;
    for (const int fd : ends) fcntl(fd, F_SETFD, FD_CLOEXEC);
    return true;
}
}

// The side of InputHop.

bool MacGuard::CanGuard(const Fetch& fetch)
{
    return fetch.Listed()
        && std::ranges::count_if(fetch.Entries(), [](const FileEntry& e) { return !e.folder; }) <= ptrdiff_t{MostFiles};
}

MacGuard::MacGuard(std::shared_ptr<Fetch> fetch, const fs::path& program) : m_fetch(std::move(fetch)), m_hold(m_fetch)
{
    const std::vector<FileEntry>& entries = m_fetch->Entries();
    for (size_t i = 0; i < entries.size(); ++i)
        if (!entries[i].folder && m_fetch->Look(i, entries[i].size) != Arrival::Yes) m_open.emplace_back(m_open.size(), i);
    m_ready = m_open.empty();
    if (!m_ready) m_gone = !Start(program);
}

MacGuard::~MacGuard()
{
    CloseFd(m_to);
    CloseFd(m_from);
    if (const pid_t process = m_process)
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
          waitpid(process, nullptr, 0);
        });
}

bool MacGuard::Start(const fs::path& program)
{
    int to[2] = {-1, -1}, from[2] = {-1, -1};
    if (!MakePipe(to) || !MakePipe(from))
    {
        for (int* fd : {&to[0], &to[1], &from[0], &from[1]}) CloseFd(*fd);
        return false;
    }
    m_to = to[1];
    m_from = from[0];
    fcntl(m_to, F_SETNOSIGPIPE, 1);
    fcntl(m_from, F_SETFL, O_NONBLOCK);

    posix_spawn_file_actions_t files;
    posix_spawn_file_actions_init(&files);
    posix_spawn_file_actions_adddup2(&files, to[0], STDIN_FILENO);
    posix_spawn_file_actions_adddup2(&files, from[1], STDOUT_FILENO);
    posix_spawnattr_t how;
    posix_spawnattr_init(&how);
    // Nothing else of InputHop is open there, and Ctrl+C in a terminal does not end it.
    posix_spawnattr_setflags(&how, POSIX_SPAWN_CLOEXEC_DEFAULT | POSIX_SPAWN_SETPGROUP);
    std::string name = program.string(), argument = Argument;
    char* const arguments[] = {name.data(), argument.data(), nullptr};
    const bool started = posix_spawn(&m_process, name.c_str(), &files, &how, arguments, *_NSGetEnviron()) == 0;
    posix_spawnattr_destroy(&how);
    posix_spawn_file_actions_destroy(&files);
    CloseFd(to[0]);
    CloseFd(from[1]);
    if (!started) m_process = 0;
    return started && std::ranges::all_of(m_open, [this](const auto& file) { return Say(m_fetch->PathOf(file.second).string()); })
        && Say({});
}

// Every text ends with a zero: a name may have any other character in it.
bool MacGuard::Say(const std::string& text)
{
    for (size_t done = 0; done <= text.size();)
    {
        const ssize_t now = write(m_to, text.c_str() + done, text.size() + 1 - done);
        if (now < 0 && errno == EINTR) continue;
        if (now <= 0) return false;
        done += static_cast<size_t>(now);
    }
    return true;
}

void MacGuard::Listen()
{
    char said = 0;
    while (m_from >= 0 && !m_gone)
    {
        const ssize_t size = read(m_from, &said, 1);
        if (size < 0 && errno == EINTR) continue;
        if (size < 0 && errno == EAGAIN) return;
        if (size <= 0) m_gone = true;
        else if (said == Ready) m_ready = true;
        else if (said == Asked) m_asked = true;
    }
}

bool MacGuard::IsReady()
{
    Listen();
    return m_ready && !m_gone;
}

bool MacGuard::HasFailed()
{
    Listen();
    return m_gone;
}

bool MacGuard::WasAsked()
{
    Listen();
    return m_asked;
}

bool MacGuard::LetGo()
{
    std::error_code error;
    std::erase_if(m_open,
                  [&](const auto& file)
                  {
                      const auto [number, entry] = file;
                      const Arrival arrival = m_fetch->Look(entry, m_fetch->Entries()[entry].size);
                      if (arrival == Arrival::NotYet) return false;
                      // The other computer could not read it, and it was deleted here. But what has failed is still there, full of
                      // zeros: the guard has to delete it first.
                      if (arrival == Arrival::Never && fs::exists(m_fetch->PathOf(entry), error)) return false;
                      Say(std::to_string(number));
                      return true;
                  });
    return !m_open.empty() && !m_fetch->Failed();
}

// The guard. All of it is only touched on its queue.

@interface GuardedFile : NSObject <NSFilePresenter>
- (instancetype)initWithPath:(const char*)path queue:(NSOperationQueue*)queue;
@end

@implementation GuardedFile {
    NSURL* _url;
    NSOperationQueue* _queue;
    NSMutableArray<void (^)(void)>* _waiting;
@public
    BOOL _isOpen;    // Whoever asks may go on at once.
    BOOL _wasAsked;
}

- (instancetype)initWithPath:(const char*)path queue:(NSOperationQueue*)queue
{
    self = [super init];
    if (!self) return nil;
    _url = [NSURL fileURLWithFileSystemRepresentation:path isDirectory:NO relativeToURL:nil];
    _queue = queue;
    _waiting = [NSMutableArray array];
    _isOpen = YES;
    return self;
}

- (NSURL*)presentedItemURL
{
    return _url;
}
- (NSOperationQueue*)presentedItemOperationQueue
{
    return _queue;
}

- (void)relinquishPresentedItemToReader:(void (^)(void (^)(void)))reader
{
    [self ask:^{
      reader(nil);
    }];
}

// Finder can also move the files instead of copying them.
- (void)relinquishPresentedItemToWriter:(void (^)(void (^)(void)))writer
{
    [self ask:^{
      writer(nil);
    }];
}

- (void)ask:(void (^)(void))goOn
{
    _wasAsked = YES;
    if (_isOpen) return goOn();
    [_waiting addObject:goOn];
    (void)write(STDOUT_FILENO, &Asked, 1);
}

- (void)open
{
    _isOpen = YES;
    for (void (^goOn)(void) in _waiting) goOn();
    [_waiting removeAllObjects];
}

@end

namespace
{
bool Hear(std::string& text)
{
    text.clear();
    int c = 0;
    while ((c = getchar()) > 0) text += static_cast<char>(c);
    return c == 0;
}

// The system hears about those who present a file only after a while. Whoever reads before that would not wait.
bool IsKnown(GuardedFile* file)
{
    for (int i = 0; i < 100 && !file->_wasAsked; ++i)
    {
        if (i) usleep(20'000);
        NSFileCoordinator* const reader = [[NSFileCoordinator alloc] initWithFilePresenter:nil];
        [reader coordinateReadingItemAtURL:file.presentedItemURL
                                   options:NSFileCoordinatorReadingWithoutChanges
                                     error:nil
                                byAccessor:^(NSURL* url) {
                                  (void)url;
                                }];
        [file.presentedItemOperationQueue waitUntilAllOperationsAreFinished];
    }
    return file->_wasAsked;
}
}

int MacGuard::Run()
{
    // It ends by itself when InputHop has gone, and not before: "killall InputHop" means both.
    for (const int number : {SIGINT, SIGTERM, SIGHUP}) std::signal(number, SIG_IGN);
    std::signal(SIGPIPE, SIG_IGN);
    @autoreleasepool
    {
        NSOperationQueue* const queue = [[NSOperationQueue alloc] init];
        queue.maxConcurrentOperationCount = 1;
        const auto onQueue = [&](void (^work)(void))
        { [queue addOperations:@[ [NSBlockOperation blockOperationWithBlock:work] ] waitUntilFinished:YES]; };

        std::string text;
        std::map<size_t, std::string> open; // What is not complete.
        NSMutableArray<GuardedFile*>* const files = [NSMutableArray array];
        while (Hear(text) && !text.empty())
        {
            open.emplace(files.count, text);
            [files addObject:[[GuardedFile alloc] initWithPath:text.c_str() queue:queue]];
        }
        for (GuardedFile* file in files) [NSFileCoordinator addFilePresenter:file];
        // They become known one after another.
        if (!files.count || !IsKnown(files.lastObject)) return 1;
        onQueue(^{
          for (GuardedFile* file in files) file->_isOpen = NO;
        });
        (void)write(STDOUT_FILENO, &Ready, 1);

        while (Hear(text))
        {
            const size_t number = std::strtoul(text.c_str(), nullptr, 10);
            if (!open.erase(number)) continue;
            GuardedFile* const file = files[number];
            onQueue(^{
              [file open];
            });
            [NSFileCoordinator removeFilePresenter:file];
        }
        // First this. Whoever waits goes on when this process has gone.
        for (const auto& [number, path] : open) unlink(path.c_str());
    }
    return 0;
}
