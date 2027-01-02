#pragma once
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "Copy.h"

class Fetch;

// Whether so much room is there, and leaveFree stays free besides. All in bytes.
constexpr bool HasRoom(uint64_t available, uint64_t needed, uint64_t leaveFree)
{
    return available >= leaveFree && available - leaveFree >= needed;
}

// The clipboard of the system. Every system has its own, and the tests have an invented one.
class SystemClipboard
{
public:
    SystemClipboard() = default;
    virtual ~SystemClipboard() = default;
    SystemClipboard(const SystemClipboard&) = delete;
    SystemClipboard& operator=(const SystemClipboard&) = delete;

    // From now until Unwatch, onCopy hears about every copy that somebody makes on this computer, in any way, but not about what
    // Offer puts there. Kind None: something that InputHop cannot send, or with the count 0: the clipboard is empty now.
    // It is called on any thread and does not wait.
    // What is there already at the beginning is no copy.
    virtual void Watch(std::function<void(const CopyInfo&)> onCopy) = 0;
    // After it onCopy is not called any more, and a Read does not wait, also one that is waiting already.
    virtual void Unwatch() = 0;

    // What somebody has copied here. For any thread except that of the window, and may wait.
    // UTF-8, lines end with \n. Empty if there is no text any more.
    virtual std::optional<std::string> ReadText() = 0;
    virtual std::vector<std::filesystem::path> ReadFiles() = 0;
    // Why one of these two had nothing. Gone: it is not there any more. A system that could read only a part of what somebody has
    // copied gives nothing at all, and says here what was wrong.
    virtual CopyProblem ReadProblem() { return CopyProblem::Gone; }

    // How a promise is kept, see Fetch. Does not wait, and is never null. Keep the pointer as long as somebody may still want it.
    // everything: somebody pastes, so the transfer begins. Otherwise only the names and sizes come for now: some programs look at
    // them without a paste. The content follows when somebody waits for it or calls Begin.
    using GetCopy = std::function<std::shared_ptr<Fetch>(bool everything)>;
    // Promises what another computer has, without having it. Takes the place of everything that was there, except of a copy that
    // onCopy has not heard about yet: that one is newer. (Wayland has no safe way for the last one, there the gap is only small.)
    // This and Withdraw may be called on any thread and do not wait for anything. The last one counts, also if they come from
    // different threads.
    virtual void Offer(const CopyInfo& info, GetCopy get) = 0;
    // The promise cannot be kept any more. Does nothing if somebody has copied something else since then.
    virtual void Withdraw() = 0;

    // Whether programs see the files in Folder with their own eyes. Otherwise they have numbers there: nothing has to be made
    // before the content comes, and two names cannot be in each other's way.
    [[nodiscard]] virtual bool NeedsNames() const { return true; }
    // Whether files of this size together come to Folder. Otherwise a program reads them while they come, see Fetch::Reader, and
    // they are nowhere on the disk. Only for a system whose programs read through InputHop. others: so much room is needed for what
    // is on its way already. leaveFree: so much has to stay free.
    [[nodiscard]] virtual bool KeepsFiles(uint64_t /*size*/, uint64_t /*others*/, uint64_t /*leaveFree*/) const { return true; }
    // How long a program may still read files of this size after they have come. Only for a system that does not tell when it is
    // done: the others have a Fetch::Hold meanwhile.
    [[nodiscard]] virtual std::chrono::seconds MayStillRead(uint64_t /*size*/) const { return {}; }
    // Only for files from other computers. InputHop deletes what it finds there.
    [[nodiscard]] virtual std::filesystem::path Folder() const = 0;
};
