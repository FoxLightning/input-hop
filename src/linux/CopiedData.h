#pragma once
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "Copy.h"
#include "FileList.h"

// What another program has put into the clipboard of Wayland. Here and not in LinuxClipboard, so that the tests need no desktop.

constexpr const char* TextType = "text/plain;charset=utf-8";
constexpr const char* FilesType = "text/uri-list";

// For as many files as can be sent. Most paths are much shorter, but every letter that is not English has 6 bytes or more in such a
// list.
constexpr size_t MaxUrisSize = size_t{LargestLimits.files} * 1024;

struct PipeData
{
    std::string data;
    // None: this is everything. TooLarge: there is more. Gone: the program has not given the rest.
    CopyProblem problem = CopyProblem::None;
};
// Until the program closes its end. patience: for how long nothing may come.
PipeData ReadPipe(int pipe, size_t most, std::chrono::milliseconds patience);

// Every byte that is no plain letter as %20.
std::string ToUri(const std::filesystem::path& path);
// Only what is on this computer. Empty lines and comments are allowed.
std::vector<std::filesystem::path> ToPaths(const std::string& uris);

struct CopiedData
{
    CopyInfo info;
    std::string text; // Lines end with \n.
    std::vector<std::filesystem::path> files;
    // Why there is no text and no file here, although somebody has copied some. A part is never taken for the whole.
    CopyProblem problem = CopyProblem::None;
};
// types: what the program offers. read: gets one of them from it, as ReadPipe.
using ReadType = std::function<PipeData(const char* type, size_t most, std::chrono::milliseconds patience)>;
CopiedData ReadCopied(const std::vector<std::string>& types, const ReadType& read);
