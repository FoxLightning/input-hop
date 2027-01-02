#include "System.h"

#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <cstdint>
#ifdef __APPLE__
#include <pthread.h>
#endif

const NameRules OwnNameRules{};

bool RandomBytes(void* out, size_t size)
{
    constexpr size_t MaxAtOnce = 256;
    auto* p = static_cast<uint8_t*>(out);
    while (size)
    {
        const size_t part = std::min(size, MaxAtOnce);
        if (getentropy(p, part) != 0) return false;
        p += part;
        size -= part;
    }
    return true;
}

std::string OwnName()
{
    char name[256]{};
    if (gethostname(name, sizeof(name) - 1) != 0) return {};
    // Without the network after it, like ".local".
    const std::string whole = name;
    return whole.substr(0, whole.find('.'));
}

int64_t ChangeTimeOf(const std::filesystem::path& file)
{
    struct stat about{};
    if (stat(file.c_str(), &about) != 0) return 0;
#ifdef __APPLE__
    const timespec& time = about.st_ctimespec;
#else
    const timespec& time = about.st_ctim;
#endif
    return int64_t{time.tv_sec} * 1'000'000'000 + time.tv_nsec;
}

void KeepThreadFast()
{
#ifdef __APPLE__
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
}

void KeepThreadSlow()
{
#ifdef __APPLE__
    pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);
#endif
}
