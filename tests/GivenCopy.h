#pragma once
#include <chrono>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <utility>

#include "Loopback.h"
#include "Transfer.h"

// A transfer inside this computer, for the tests of the system clipboards: something real comes, and only after a while.
class GivenCopy
{
public:
    // folder: where the files go, does not exist yet. a, b: a pair from LoopbackTest. names, keeps: see SystemClipboard.
    // old: see Fetch. onBlock: after every block that was sent. As long as it does not return, no file is complete.
    GivenCopy(
        Given given, const std::filesystem::path& folder, Socket a, Socket b, bool everything,
        std::chrono::milliseconds after = {}, bool names = true, bool keeps = true, const std::shared_ptr<Fetch>& old = nullptr,
        std::function<void()> onBlock = [] {})
        : fetch(std::make_shared<Fetch>(
              1, given.list.info, folder, old, [] {}, everything, names,
              [keeps](uint64_t) { return keeps ? Room::Disk : Room::Direct; }))
    {
        const auto run = [](Socket s, bool accepts, const auto& work)
        {
            Session session{.socket = s, .tx = {}, .rx = {}};
            Purpose purpose = Purpose::Clipboard;
            if (!Greet(session, Key256{}, accepts, purpose)) work(session);
            Close(s);
        };
        m_giver = std::async(std::launch::async,
                             [=, given = std::move(given)]
                             {
                                 std::this_thread::sleep_for(after);
                                 run(a, true, [&](Session& s) { Give(s, given, onBlock); });
                             });
        m_getter = std::async(std::launch::async,
                              [=, this]
                              {
                                  run(b, false,
                                      [&](Session& s)
                                      {
                                          if (!fetch->Receive(s, [] { return true; })) fetch->GiveUp();
                                      });
                              });
    }

    static Given Text(const std::string& text)
    {
        Given given;
        given.text = text;
        given.list.info = {CopyKind::Text, 1};
        given.list.entries.push_back({.path = {}, .folder = false, .program = false, .size = text.size(), .changed = 0});
        return given;
    }
    static Given Files(const std::vector<std::filesystem::path>& files)
    {
        Given given;
        given.list = FindFiles(files, given.places, [] { return true; });
        return given;
    }

    const std::shared_ptr<Fetch> fetch;

private:
    std::future<void> m_giver, m_getter;
};
