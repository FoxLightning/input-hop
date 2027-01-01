#include "MacUpdates.h"

#import <AppKit/AppKit.h>
#include <signal.h>
#include <stdio.h>
#include <unistd.h>
#include <atomic>
#include <chrono>
#include <memory>

namespace
{
NSString* Text(const std::string& text) { return [NSString stringWithUTF8String:text.c_str()]; }

// $1: the disk image, $2: this app, $3: a folder for the new one. The new app must meet the same requirement as this one:
// otherwise macOS would forget the Accessibility permission, and nobody could click there any more.
constexpr const char* Unpack = R"sh(mkdir "$3/image" || exit 1
hdiutil attach -quiet -nobrowse -readonly -mountpoint "$3/image" "$1" || exit 1
ditto "$3/image/InputHop.app" "$3/InputHop.app"; copied=$?
hdiutil detach -quiet -force "$3/image"
[ $copied = 0 ] && codesign --verify --strict --all-architectures \
    -R="$(codesign -d -r- "$2" 2> /dev/null | sed -n 's/^designated => //p')" "$3/InputHop.app")sh";

bool Swap(NSString* a, NSString* b)
{
    return renamex_np(a.fileSystemRepresentation, b.fileSystemRepresentation, RENAME_SWAP) == 0;
}

// 0 if macOS does not start it within 20 seconds.
pid_t StartAnother(NSString* app)
{
    constexpr pid_t TooLate = -1;
    NSWorkspaceOpenConfiguration* how = [NSWorkspaceOpenConfiguration configuration];
    how.createsNewApplicationInstance = YES;
    const auto process = std::make_shared<std::atomic<pid_t>>(0);
    const dispatch_semaphore_t opened = dispatch_semaphore_create(0);
    [NSWorkspace.sharedWorkspace openApplicationAtURL:[NSURL fileURLWithPath:app]
                                        configuration:how
                                    completionHandler:^(NSRunningApplication* started, NSError* error) {
                                      (void)error;
                                      // Nobody waits any more, and two of them would push each other out of the host.
                                      if (started && process->exchange(started.processIdentifier) == TooLate)
                                          [started forceTerminate];
                                      dispatch_semaphore_signal(opened);
                                    }];
    dispatch_semaphore_wait(opened, dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_SEC));
    return process->exchange(TooLate);
}
}

std::string MacUpdates::Package() const
{
    // Not on the disk image, not in the place where macOS runs a downloaded app that was not moved, not one of another user.
    NSString* app = NSBundle.mainBundle.bundlePath;
    const bool own = access(app.fileSystemRepresentation, W_OK) == 0
                  && access(app.stringByDeletingLastPathComponent.fileSystemRepresentation, W_OK) == 0;
    return own ? "InputHop-mac.dmg" : "";
}

void MacUpdates::Fetch(const std::string& url, std::function<void(std::string)> done)
{
    const auto handler = ^(NSData* data, NSURLResponse* response, NSError* error) {
      (void)error;
      const bool ok = [response isKindOfClass:NSHTTPURLResponse.class] && ((NSHTTPURLResponse*)response).statusCode == 200;
      const std::string file = ok ? std::string(static_cast<const char*>(data.bytes), data.length) : "";
      dispatch_async(dispatch_get_main_queue(), ^{
        done(file);
      });
    };
    // Not from the cache of macOS: GitHub already keeps old files for five minutes.
    NSURLRequest* request = [NSURLRequest requestWithURL:[NSURL URLWithString:Text(url)]
                                             cachePolicy:NSURLRequestReloadIgnoringLocalCacheData
                                         timeoutInterval:30];
    [[NSURLSession.sharedSession dataTaskWithRequest:request completionHandler:handler] resume];
}

// Waits until the new app is connected to the host, for half a minute. Nobody else could help: without the connection there may
// be no mouse here. If there was no connection before, it only has to run for three seconds.
bool MacUpdates::TakesOver(pid_t process, bool connected) const
{
    if (!process) return false;
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    while (Clock::now() - start < std::chrono::seconds(30))
    {
        [NSThread sleepForTimeInterval:0.1];
        if (kill(process, 0) != 0) return false;
        if (connected ? m_works() : Clock::now() - start > std::chrono::seconds(3)) return true;
    }
    kill(process, SIGKILL);
    return false;
}

bool MacUpdates::Install(const std::string& package)
{
    NSString* app = NSBundle.mainBundle.bundlePath;
    NSFileManager* files = NSFileManager.defaultManager;
    // On the same disk as the app, so that the two can change places.
    NSURL* folder = [files URLForDirectory:NSItemReplacementDirectory
                                  inDomain:NSUserDomainMask
                         appropriateForURL:[NSURL fileURLWithPath:app]
                                    create:YES
                                     error:nil];
    if (!folder) return false;
    NSString* image = [folder.path stringByAppendingPathComponent:@"InputHop.dmg"];
    NSString* fresh = [folder.path stringByAppendingPathComponent:@"InputHop.app"];
    bool ok = [[NSData dataWithBytes:package.data() length:package.size()] writeToFile:image atomically:NO];
    if (ok)
    {
        NSTask* task = [NSTask launchedTaskWithExecutableURL:[NSURL fileURLWithPath:@"/bin/sh"]
                                                   arguments:@[ @"-c", Text(Unpack), @"sh", image, app, folder.path ]
                                                       error:nil
                                          terminationHandler:nil];
        [task waitUntilExit];
        ok = task && task.terminationStatus == 0 && Swap(fresh, app);
    }
    bool complete = true; // The good app is in its place.
    if (ok)
    {
        // Otherwise macOS slows a program without a window down, and the half minute gets longer.
        const id<NSObject> activity = [NSProcessInfo.processInfo beginActivityWithOptions:NSActivityUserInitiated
                                                                                   reason:@"Installing an update"];
        const bool connected = m_stop();
        ok = TakesOver(StartAnother(app), connected);
        if (!ok)
        {
            complete = Swap(fresh, app);
            m_start();
        }
        [NSProcessInfo.processInfo endActivity:activity];
    }
    // If the old app could not go back, it is still in this folder.
    if (complete) [files removeItemAtURL:folder error:nil];
    if (ok) [NSApp terminate:nil];
    return ok;
}

void MacUpdates::OpenPage(const std::string& url) { [NSWorkspace.sharedWorkspace openURL:[NSURL URLWithString:Text(url)]]; }
