#pragma once
#import <AppKit/AppKit.h>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "Clipboard.h"
#include "Transfer.h"

// How long a program may wait for a paste, and how long its files stay.
struct MacPatience
{
    std::chrono::milliseconds look{3000};   // After this it is clear how fast it goes.
    std::chrono::milliseconds most{15'000}; // Nobody waits if it will take longer than this,
    std::chrono::milliseconds end{30'000};  // and in no case longer than this.
    std::chrono::milliseconds finder{1000}; // Finder can wait for the files themselves, see MacGuard: then it gets the paths.
    // So long InputHop says that it is there now. If it took longer than away, nobody may be looking any more: then until the user
    // does something.
    std::chrono::milliseconds ready{15'000}, away{60'000};
    std::chrono::milliseconds text = TextPatience; // For a text: nobody expects that it takes a while.
    // Finder may still copy files out of our folder when something else is in the pasteboard, and does not tell when it is done.
    // Large files stay longer. keepOld: if there are others too.
    std::chrono::milliseconds keep = std::chrono::minutes(60), keepOld = std::chrono::minutes(15);
};

// The one program that can have the paths of files which are still on their way.
struct MacFinder
{
    std::function<bool()> pastes = IsInFront;
    std::filesystem::path guard = OwnProgram(); // See MacGuard.

    // Only with a macOS where it was tried: another Finder may not wait, and would copy files full of zeros.
    static bool IsInFront();
    static std::filesystem::path OwnProgram();
};

// The pasteboard of macOS. It belongs to the main thread: everything here goes there by itself.
// A program that pastes waits until the main thread has the data. Meanwhile the main thread goes on with its other work, so the
// windows of InputHop and its Cancel button stay alive, and the mouse has its own thread anyway.
// But it stands still while it waits, and Finder gives up after 60 seconds for each file. So Finder gets the paths after a moment
// and waits for the files themselves, see MacGuard. For other programs a transfer that takes long goes on without them, and then
// the files lie ready in the pasteboard: the user pastes once more. If something else was copied meanwhile, that stays there, and
// the user can put the files back.
class MacClipboard final : public SystemClipboard
{
public:
    // Make it and delete it on the main thread. The tests take a pasteboard of their own.
    explicit MacClipboard(std::filesystem::path folder = OwnFolder(), NSPasteboard* pasteboard = NSPasteboard.generalPasteboard,
                          MacPatience patience = {}, MacFinder finder = {});
    ~MacClipboard() override;

    // What has taken too long and is there now, until somebody pastes it.
    struct Late
    {
        CopyInfo info;
        std::string from; // The name of the other computer.
        bool isInPasteboard = false; // Otherwise something else has taken its place. Only for files.
        friend bool operator==(const Late&, const Late&) = default;
    };
    // These four only on the main thread. changed: Ready gives something else now.
    void OnReady(std::function<void()> changed);
    // What is in the pasteboard comes first, then the newest.
    [[nodiscard]] std::optional<Late> Ready() const;
    // The files of Ready into the pasteboard again. For all computers this is a new copy, made on this one.
    void PutBack();
    // The user has seen it. If it is not in the pasteboard, its files go.
    void Dismiss();
    // A program did not wait any longer. The transfer goes on. Only on the main thread.
    [[nodiscard]] bool IsLate() const;

    void Watch(std::function<void(const CopyInfo&)> onCopy) override;
    void Unwatch() override;
    std::optional<std::string> ReadText() override;
    std::vector<std::filesystem::path> ReadFiles() override;
    void Offer(const CopyInfo& info, GetCopy get) override;
    void Withdraw() override;
    [[nodiscard]] std::filesystem::path Folder() const override { return m_folder; }
    [[nodiscard]] std::chrono::seconds MayStillRead(uint64_t size) const override;

    // Before InputHop ends: macOS asks for everything that was promised then, and nobody may wait any more.
    void End();

    static std::filesystem::path OwnFolder();

    struct Shared;

private:
    const std::filesystem::path m_folder;
    const std::shared_ptr<Shared> m_shared; // What waits for the main thread may be there longer than this object.
};
