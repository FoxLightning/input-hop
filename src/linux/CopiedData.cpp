#include "CopiedData.h"

#include <poll.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <string_view>
#include <utility>

namespace fs = std::filesystem;

namespace
{
using namespace std::chrono_literals;

// Another program makes its data now. For a list of 500,000 files Qt needs 0.4 seconds on a fast computer.
constexpr auto TextPause = 2s, FilesPause = 5s;

// -1 if this is no hexadecimal digit.
int FromHexDigit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

CopyInfo FilesInfo(size_t count) { return {CopyKind::Files, static_cast<uint16_t>(std::clamp<size_t>(count, 1, UINT16_MAX))}; }
}

PipeData ReadPipe(int pipe, size_t most, std::chrono::milliseconds patience)
{
    PipeData out;
    std::vector<char> part(64 * 1024);
    pollfd p{.fd = pipe, .events = POLLIN, .revents = 0};
    while (out.data.size() <= most)
    {
        const int ready = poll(&p, 1, static_cast<int>(patience.count()));
        const ssize_t n = ready > 0 ? read(pipe, part.data(), part.size()) : -1;
        if (n == 0) return out;
        if (n > 0) out.data.append(part.data(), static_cast<size_t>(n));
        else if (ready == 0 || errno != EINTR)
        {
            out.problem = CopyProblem::Gone;
            return out;
        }
    }
    out.problem = CopyProblem::TooLarge;
    return out;
}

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

CopiedData ReadCopied(const std::vector<std::string>& types, const ReadType& read)
{
    const auto has = [&](const char* type) { return std::ranges::find(types, type) != types.end(); };
    CopiedData out;
    // Files first: some programs offer their names as text too.
    if (has(FilesType))
    {
        const PipeData uris = read(FilesType, MaxUrisSize, FilesPause);
        out.problem = uris.problem;
        if (out.problem != CopyProblem::None)
        {
            // The window shows at least how many have come. The last line may be a part of a path, and that can be another file.
            out.info = FilesInfo(static_cast<size_t>(std::ranges::count(uris.data, '\n')));
            return out;
        }
        out.files = ToPaths(uris.data);
        if (!out.files.empty())
        {
            out.info = FilesInfo(out.files.size());
            return out;
        }
    }
    const char* const plain = has(TextType) ? TextType : has("text/plain") ? "text/plain" : nullptr;
    if (!plain)
    {
        out.info.count = types.empty() ? 0 : 1;
        return out;
    }
    // Twice as much as can be sent: every second byte may be a \r.
    PipeData text = read(plain, MaxTextSize * 2, TextPause);
    out.info = {CopyKind::Text, 1};
    out.problem = text.problem;
    if (out.problem != CopyProblem::None) return out;
    out.text = std::move(text.data);
    std::erase(out.text, '\r');
    return out;
}
