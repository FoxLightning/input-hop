#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "Copy.h"
#include "System.h"

// One file or folder that somebody has copied, or that is inside a copied folder.
struct FileEntry
{
    std::string path; // UTF-8, with / between the names. Begins with the name of what was copied.
    bool folder = false;
    bool program = false; // May be started. Windows does not know this.
    uint64_t size = 0;
    int64_t changed = 0; // Seconds since 1970.
    int64_t stamp = 0; // The same as exactly as its own computer knows it, see StampOf. Only to compare it.
    bool operator==(const FileEntry&) const = default;
};

// What is given to another computer. Plain text is one entry without a path.
struct CopyList
{
    CopyInfo info;
    std::string from; // The name of the computer.
    uint32_t leftOut = 0; // Links, devices and files that cannot be read.
    std::vector<FileEntry> entries; // A folder comes before what is inside it.
    bool operator==(const CopyList&) const = default;
};

// Nobody can change this one: a program stands still while it waits for a text. For files see CopyLimits.
constexpr uint64_t MaxTextSize = 1 << 20;

uint64_t TotalSize(const std::vector<FileEntry>& entries);
bool IsTooLarge(const std::vector<FileEntry>& files, const CopyLimits& limits);

// Since 1970.
int64_t ToSeconds(std::filesystem::file_time_type time);
std::filesystem::file_time_type FromSeconds(int64_t seconds);
// Two changes within one second have two of these. Every system counts in its own way.
int64_t StampOf(std::filesystem::file_time_type time);
// It is still the same. A folder is that too when something else has come into it.
bool IsUnchanged(const FileEntry& before, const FileEntry& now);
std::string ToUtf8(const std::filesystem::path& path);
std::filesystem::path FromUtf8(const std::string& text); // Only for text that is UTF-8.

// The computer with the copy: goes through the copied files and folders. Symbolic links, devices and sockets are left out.
// places: where each entry is on this computer. goOn: is asked again and again, false: stop. most: with more entries than this it
// stops too, and the list has one too many.
CopyList FindFiles(const std::vector<std::filesystem::path>& copied, std::vector<std::filesystem::path>& places,
                   const std::function<bool()>& goOn, int most = CopyLimits{}.files);

// The computer that gets it. The list comes from another computer, so nothing in it is taken on trust.
enum class ListProblem { None, TooLarge, Refused };
// takes: for each entry, whether this system can have it. The rest is left out.
ListProblem CheckList(const CopyList& list, const NameRules& rules, std::vector<bool>& takes, const CopyLimits& limits = {});

std::vector<uint8_t> ListToBytes(const CopyList& list);
// False if it is broken.
bool ListFromBytes(const std::vector<uint8_t>& data, CopyList& list);
