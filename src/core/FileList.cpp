#include "FileList.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <exception>
#include <map>
#include <set>
#include <string_view>

#include "Settings.h"

namespace fs = std::filesystem;

namespace
{
constexpr size_t MaxPathSize = 4096;

// The clock of the files begins in another year on every system, but always at the beginning of a second.
std::chrono::seconds YearsBetweenClocks()
{
    using namespace std::chrono;
    static const seconds between = round<seconds>(duration<double>(system_clock::now().time_since_epoch())
                                                  - duration<double>(fs::file_time_type::clock::now().time_since_epoch()));
    return between;
}

class Finder
{
public:
    Finder(CopyList& list, std::vector<fs::path>& places, const std::function<bool()>& goOn, int most)
        : m_list(list), m_places(places), m_goOn(goOn), m_most(static_cast<size_t>(most))
    {
    }

    // What was copied itself.
    void AddTop(const fs::path& copied)
    {
        // A folder may come with a / at the end. And a link would lead into its folder with it.
        const fs::path place = copied.has_filename() ? copied : copied.parent_path();
        // From a search, files of several folders can be copied together, and two may have the same name.
        const std::string own = NameOf(place);
        std::string name = own;
        if (!own.empty() && !m_tops.insert(own).second)
        {
            const fs::path whole = FromUtf8(own);
            int& number = m_numbers.try_emplace(own, 1).first->second;
            do name = ToUtf8(whole.stem()) + " (" + std::to_string(++number) + ")" + ToUtf8(whole.extension());
            while (!m_tops.insert(name).second);
        }
        Add(place, name);
    }

private:
    static std::string NameOf(const fs::path& place)
    {
        try
        {
            return ToUtf8(place.filename());
        }
        catch (const std::exception&)
        {
            // Windows also has names that are no text.
            return {};
        }
    }

    // path: its name in the list. Empty if it has none, like a whole disk.
    void Add(const fs::path& place, const std::string& path)
    {
        // Once stopped it does not go on, also if the next answer would be another one.
        m_stopped = m_stopped || m_list.entries.size() > m_most || !m_goOn();
        if (m_stopped) return;
        if (path.empty() || path.size() > MaxPathSize) return LeaveOut();
        std::error_code error;
        const fs::file_status status = fs::symlink_status(place, error);
        FileEntry entry{.path = path};
        if (!error && status.type() == fs::file_type::directory) entry.folder = true;
        else if (!error && status.type() == fs::file_type::regular)
        {
            entry.size = fs::file_size(place, error);
            // On Windows every file would be one.
            entry.program = !OwnNameRules.windows && (status.permissions() & fs::perms::owner_exec) != fs::perms::none;
        }
        else return LeaveOut();
        const fs::file_time_type time = fs::last_write_time(place, error);
        if (error) return LeaveOut();
        entry.changed = ToSeconds(time);
        entry.stamp = StampOf(time);

        m_list.entries.push_back(std::move(entry));
        m_places.push_back(place);
        if (status.type() != fs::file_type::directory) return;
        fs::directory_iterator inside(place, error);
        if (error) return LeaveOut();
        for (; !m_stopped && inside != fs::directory_iterator(); inside.increment(error))
        {
            const std::string name = NameOf(inside->path());
            Add(inside->path(), name.empty() ? name : path + '/' + name);
        }
        if (error) LeaveOut();
    }

    void LeaveOut() { ++m_list.leftOut; }

    CopyList& m_list;
    std::vector<fs::path>& m_places;
    const std::function<bool()>& m_goOn;
    const size_t m_most;
    std::set<std::string> m_tops;
    std::map<std::string, int> m_numbers; // The last one that a name has got.
    bool m_stopped = false;
};

// The rules of UTF-8: no broken letters, and none that is longer than it has to be.
bool IsUtf8(std::string_view text)
{
    for (size_t i = 0; i < text.size();)
    {
        const auto first = static_cast<uint8_t>(text[i]);
        const size_t size = first < 0x80 ? 1 : first >> 5 == 0b110 ? 2 : first >> 4 == 0b1110 ? 3 : first >> 3 == 0b11110 ? 4 : 0;
        if (!size || size > text.size() - i) return false;
        uint32_t letter = size == 1 ? first : first & (0xFFU >> (size + 1));
        for (size_t k = 1; k < size; ++k)
        {
            const auto next = static_cast<uint8_t>(text[i + k]);
            if (next >> 6 != 0b10) return false;
            letter = letter << 6 | (next & 0x3F);
        }
        constexpr uint32_t Least[] = {0, 0, 0x80, 0x800, 0x10000};
        if (letter < Least[size] || letter > 0x10FFFF || (letter >= 0xD800 && letter <= 0xDFFF)) return false;
        i += size;
    }
    return true;
}

// In UTF-16, as Windows counts. Only for UTF-8.
size_t LengthInUtf16(std::string_view text)
{
    size_t length = 0;
    for (const char c : text)
    {
        const auto byte = static_cast<uint8_t>(c);
        if (byte >> 6 != 0b10) length += byte >= 0xF0 ? 2 : 1;
    }
    return length;
}

bool WindowsTakes(std::string_view name)
{
    if (name.back() == '.' || name.back() == ' ') return false;
    for (const char c : name)
        if (static_cast<uint8_t>(c) < 0x20 || std::string_view(R"(<>:"\|?*)").find(c) != std::string_view::npos) return false;
    // Devices, also with an ending: NUL.txt.
    std::string base(name.substr(0, name.find('.')));
    while (!base.empty() && base.back() == ' ') base.pop_back();
    for (char& c : base)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    static const std::set<std::string, std::less<>> Devices{"CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$"};
    if (Devices.contains(base)) return false;
    if (!base.starts_with("COM") && !base.starts_with("LPT")) return true;
    const std::string_view number = std::string_view(base).substr(3);
    // Windows also takes the small raised 1, 2 and 3.
    static const std::set<std::string, std::less<>> Raised{"\xC2\xB9", "\xC2\xB2", "\xC2\xB3"};
    return !(number.size() == 1 && number[0] >= '0' && number[0] <= '9') && !Raised.contains(number);
}

class Writer
{
public:
    template <class T>
    void Number(T value)
    {
        const auto* const p = reinterpret_cast<const uint8_t*>(&value);
        data.insert(data.end(), p, p + sizeof(value));
    }
    void Text(const std::string& text)
    {
        Number(static_cast<uint16_t>(text.size()));
        data.insert(data.end(), text.begin(), text.end());
    }
    std::vector<uint8_t> data;
};

class Reader
{
public:
    explicit Reader(const std::vector<uint8_t>& data) : m_data(data) {}
    template <class T>
    T Number()
    {
        T value{};
        if (const uint8_t* const p = Take(sizeof(value))) std::memcpy(&value, p, sizeof(value));
        return value;
    }
    std::string Text()
    {
        const size_t size = Number<uint16_t>();
        const auto* const p = reinterpret_cast<const char*>(Take(size));
        return p ? std::string(p, size) : std::string();
    }
    [[nodiscard]] bool Broken() const { return m_broken; }
    [[nodiscard]] bool AtEnd() const { return !m_broken && m_at == m_data.size(); }

private:
    const uint8_t* Take(size_t size)
    {
        if (m_broken || size > m_data.size() - m_at)
        {
            m_broken = true;
            return nullptr;
        }
        m_at += size;
        return m_data.data() + m_at - size;
    }

    const std::vector<uint8_t>& m_data;
    size_t m_at = 0;
    bool m_broken = false;
};
}

int64_t ToSeconds(fs::file_time_type time)
{
    return (std::chrono::floor<std::chrono::seconds>(time.time_since_epoch()) + YearsBetweenClocks()).count();
}

fs::file_time_type FromSeconds(int64_t seconds)
{
    // Up to the year 2200: another computer may send anything.
    constexpr int64_t Latest = int64_t{230} * 366 * 24 * 3600;
    const std::chrono::seconds time(std::clamp<int64_t>(seconds, 0, Latest));
    return fs::file_time_type(std::chrono::duration_cast<fs::file_time_type::duration>(time - YearsBetweenClocks()));
}

int64_t StampOf(fs::file_time_type time) { return static_cast<int64_t>(time.time_since_epoch().count()); }

bool IsUnchanged(const FileEntry& before, const FileEntry& now)
{
    return before.folder ? now.folder && before.path == now.path : before == now;
}

uint64_t TotalSize(const std::vector<FileEntry>& entries)
{
    uint64_t total = 0;
    // The sizes come from another computer: the sum must not start from 0 again.
    for (const FileEntry& e : entries) total += std::min(e.size, UINT64_MAX - total);
    return total;
}

bool IsTooLarge(const std::vector<FileEntry>& files, const CopyLimits& limits)
{
    return files.size() > static_cast<size_t>(limits.files) || TotalSize(files) > limits.Bytes();
}

std::string ToUtf8(const fs::path& path)
{
    const std::u8string text = path.generic_u8string();
    return {text.begin(), text.end()};
}

fs::path FromUtf8(const std::string& text)
{
    // With \\ on Windows: a path that begins with \\?\ must not have any other.
    return fs::path(std::u8string(text.begin(), text.end())).make_preferred();
}

CopyList FindFiles(const std::vector<fs::path>& copied, std::vector<fs::path>& places, const std::function<bool()>& goOn, int most)
{
    CopyList list;
    Finder finder(list, places, goOn, most);
    for (const fs::path& place : copied) finder.AddTop(place);
    const auto tops =
        std::ranges::count_if(list.entries, [](const FileEntry& e) { return e.path.find('/') == std::string::npos; });
    list.info.count = static_cast<uint16_t>(std::min<std::ptrdiff_t>(tops, 0xFFFF));
    if (tops) list.info.kind = tops == 1 && list.entries.front().folder ? CopyKind::Folder : CopyKind::Files;
    return list;
}

ListProblem CheckList(const CopyList& list, const NameRules& rules, std::vector<bool>& takes, const CopyLimits& limits)
{
    takes.assign(list.entries.size(), true);
    if (list.info.kind == CopyKind::Text)
    {
        if (list.entries.size() != 1 || !list.entries.front().path.empty() || list.entries.front().folder)
            return ListProblem::Refused;
        return list.entries.front().size > MaxTextSize ? ListProblem::TooLarge : ListProblem::None;
    }
    if (list.info.kind != CopyKind::Files && list.info.kind != CopyKind::Folder) return ListProblem::Refused;
    if (IsTooLarge(list.entries, limits)) return ListProblem::TooLarge;

    std::set<std::string_view> all, folders, taken; // taken: of the folders.
    for (size_t i = 0; i < list.entries.size(); ++i)
    {
        const FileEntry& entry = list.entries[i];
        const std::string_view path = entry.path;
        const size_t slash = path.rfind('/');
        const std::string_view name = slash == std::string_view::npos ? path : path.substr(slash + 1);
        // Nobody who keeps to the rules sends these: they lead out of the folder, or nowhere.
        if (name.empty() || name == "." || name == ".." || path.find('\0') != std::string_view::npos) return ListProblem::Refused;
        if (!all.insert(path).second) return ListProblem::Refused;
        const bool inside = slash != std::string_view::npos;
        if (inside && !folders.contains(path.substr(0, slash))) return ListProblem::Refused;
        if (entry.folder && entry.size) return ListProblem::Refused;
        if (entry.folder) folders.insert(path);

        takes[i] = (!inside || taken.contains(path.substr(0, slash))) && IsUtf8(name) && (!rules.windows || WindowsTakes(name))
                && (!rules.longestPath || LengthInUtf16(path) <= rules.longestPath);
        if (entry.folder && takes[i]) taken.insert(path);
    }
    return ListProblem::None;
}

std::vector<uint8_t> ListToBytes(const CopyList& list)
{
    Writer out;
    out.Number(static_cast<uint8_t>(list.info.kind));
    out.Number(list.info.count);
    out.Text(CleanName(list.from));
    out.Number(list.leftOut);
    out.Number(static_cast<uint32_t>(list.entries.size()));
    for (const FileEntry& e : list.entries)
    {
        out.Text(e.path);
        out.Number(static_cast<uint8_t>((e.folder ? 1 : 0) | (e.program ? 2 : 0)));
        out.Number(e.size);
        out.Number(e.changed);
        out.Number(e.stamp);
    }
    return std::move(out.data);
}

bool ListFromBytes(const std::vector<uint8_t>& data, CopyList& list)
{
    Reader in(data);
    list = {};
    list.info.kind = ToCopyKind(in.Number<uint8_t>());
    list.info.count = in.Number<uint16_t>();
    list.from = CleanName(in.Text());
    list.leftOut = in.Number<uint32_t>();
    const auto count = in.Number<uint32_t>();
    for (uint32_t i = 0; i < count && !in.Broken(); ++i)
    {
        FileEntry e;
        e.path = in.Text();
        const auto what = in.Number<uint8_t>();
        e.folder = what & 1;
        e.program = what & 2;
        e.size = in.Number<uint64_t>();
        e.changed = in.Number<int64_t>();
        e.stamp = in.Number<int64_t>();
        list.entries.push_back(std::move(e));
    }
    return in.AtEnd();
}
