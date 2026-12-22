#include "aud_io.h"

#if defined(_WIN32)
#error "aud_io_posix.cpp is for POSIX platforms"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cerrno>
#include <fcntl.h>
#include <filesystem>
#include <memory>
#include <mutex>
#include <random>
#include <stdexcept>
#include <cstdlib>
#include <cstdio>
#include <string>
#include <thread>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <signal.h>
#include <libproc.h>
#include <sys/file.h>
#include <system_error>
#include <stdexcept>
#include <cstdlib>

namespace impl {
namespace fs = std::filesystem;
constexpr uint64_t magic = 0x314f494455414d53ull;
constexpr uint32_t capacity = 16384, max_frames = 8192;
constexpr uint32_t payload_bytes = 32 * 1024 * 1024;
static_assert(std::atomic_ref<uint64_t>::is_always_lock_free);
thread_local std::string error;

void require(bool ok, const char *message) {
    if (!ok)
        throw std::runtime_error(message);
}
template <class F> int control(F &&f) noexcept {
    try {
        f();
        error.clear();
        return AUD_IO_OK;
    } catch (const std::exception &e) {
        try { error = e.what(); } catch (...) {}
        return AUD_IO_SYSTEM;
    } catch (...) {
        return AUD_IO_SYSTEM;
    }
}
uint32_t sample_bytes(uint32_t t) noexcept {
    switch (t) {
    case AUD_IO_S16: return 2;
    case AUD_IO_S24: return 3;
    case AUD_IO_S32:
    case AUD_IO_F32: return 4;
    case AUD_IO_F64:
    case AUD_IO_S64: return 8;
    case AUD_IO_S8:
    case AUD_IO_U8: return 1;
    default: return 0;
    }
}
bool valid(aud_io_format f) noexcept {
    uint32_t bits = sample_bytes(f.sample_type) * 8;
    bool integer = f.sample_type != AUD_IO_F32 && f.sample_type != AUD_IO_F64;
    return f.sample_rate > 0 && f.channels > 0 && bits &&
           uint64_t(f.channels) * (bits / 8) <= payload_bytes / 2 &&
           (f.valid_bits == 0 ||
            (f.valid_bits <= bits && f.valid_bits >= 1 && (integer || f.valid_bits == bits)));
}
bool same_format(aud_io_format a, aud_io_format b) noexcept {
    return std::memcmp(&a, &b, sizeof(a)) == 0;
}
uint32_t frame_bytes(aud_io_format f) noexcept { return f.channels * sample_bytes(f.sample_type); }
struct Layout { uint32_t bytes, words, frames; };
Layout layout(aud_io_format f) noexcept {
    uint32_t bytes = frame_bytes(f), words = (bytes + 7) / 8;
    return {bytes, words, std::min(capacity, payload_bytes / (words * 8))};
}
bool valid_name(const char *name) noexcept {
    if (!name || !*name) return false;
    size_t n = 0;
    for (; name[n]; ++n) {
        unsigned char c = static_cast<unsigned char>(name[n]);
        bool alnum = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        if (n >= 64 || !(alnum || (n > 0 && (c == '_' || c == '-')))) return false;
    }
    return true;
}
std::string file_name(const char *name) {
    const char *hex = "0123456789abcdef";
    std::string out;
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(name); *p; ++p) {
        out += hex[*p >> 4];
        out += hex[*p & 15];
    }
    return out;
}
uint64_t random_id() {
    uint64_t value = 0;
    static std::random_device rd;
    for (auto *p = reinterpret_cast<unsigned char *>(&value); p != reinterpret_cast<unsigned char *>(&value) + sizeof(value); ++p)
        *p = static_cast<unsigned char>(rd());
    return value ? value : 1;
}
fs::path directory() {
    const char *home = std::getenv("HOME");
    fs::path root = home && *home ? fs::path(home) : fs::temp_directory_path();
    root /= "Library";
    root /= "Application Support";
    root /= "aud-io";
    root /= "sources";
    root /= std::to_string(static_cast<unsigned long long>(getuid()));
    fs::create_directories(root);
    return root;
}
uint64_t process_birth(pid_t pid) noexcept {
    proc_bsdinfo info{};
    int size = proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, &info, sizeof(info));
    if (size != static_cast<int>(sizeof(info))) return 0;
    return (uint64_t(info.pbi_start_tvsec) << 32) ^ uint64_t(info.pbi_start_tvusec);
}
bool process_alive(const struct Descriptor &d) noexcept;

/* Wire v1 is intentionally identical to the Windows implementation. */
struct alignas(64) Header {
    uint64_t signature = magic, bytes = 0;
    uint32_t protocol = 1, frames = capacity;
    char name[65]{};
    uint8_t name_padding[39]{};
    alignas(64) uint64_t generation = 0;
    uint64_t format_words[2]{}, process_birth = 0, pid = 0;
    uint8_t head_padding[24]{};
    alignas(64) uint64_t head = 0;
    uint8_t alive_padding[56]{};
    alignas(64) uint64_t alive = 1;
    uint8_t end_padding[56]{};
};
struct Wire {
    Header header;
    uint64_t sequences[capacity];
    uint64_t payload[payload_bytes / 8];
};
struct Descriptor {
    uint64_t signature = magic;
    uint32_t protocol = 1, bytes = sizeof(Descriptor), pid = 0, reserved = 0;
    uint64_t process_birth = 0;
    aud_io_source source{};
};
static_assert(sizeof(aud_io_format) == 16);
static_assert(sizeof(aud_io_source) == 96 && offsetof(aud_io_source, generation) == 88);
static_assert(sizeof(aud_io_read_result) == 32 && offsetof(aud_io_read_result, generation) == 24);
static_assert(sizeof(Descriptor) == 128 && offsetof(Descriptor, source) == 32);
static_assert(offsetof(Wire, sequences) == 320 && offsetof(Wire, payload) == 131392);
static_assert(offsetof(Header, generation) == 128 && offsetof(Header, head) == 192 && offsetof(Header, alive) == 256);

uint64_t load(const uint64_t &x) noexcept {
    return std::atomic_ref<uint64_t>(const_cast<uint64_t &>(x)).load(std::memory_order_seq_cst);
}
void store(uint64_t &x, uint64_t v) noexcept {
    std::atomic_ref<uint64_t>(x).store(v, std::memory_order_seq_cst);
}
bool snapshot(const Header &h, aud_io_format &format, uint64_t &generation) noexcept {
    generation = load(h.generation);
    if (!generation) return false;
    std::array<uint64_t, 2> words{load(h.format_words[0]), load(h.format_words[1])};
    std::memcpy(&format, words.data(), sizeof(format));
    return load(h.generation) == generation && load(h.alive) == 1 && valid(format);
}
void configure(Header &h, const Descriptor &d, uint64_t position = 0) noexcept {
    store(h.generation, 0);
    store(h.alive, 0);
    std::array<uint64_t, 2> words{};
    std::memcpy(words.data(), &d.source.format, sizeof(d.source.format));
    store(h.format_words[0], words[0]);
    store(h.format_words[1], words[1]);
    store(h.process_birth, d.process_birth);
    store(h.pid, d.pid);
    store(h.head, position);
    store(h.alive, 1);
    store(h.generation, d.source.generation);
}
struct Lock {
    int fd = -1;
    fs::path path;
    ~Lock() {
        if (fd >= 0) close(fd);
        if (!path.empty()) {
            std::error_code ec;
            fs::remove(path, ec);
        }
    }
    Lock() = default;
    Lock(const Lock &) = delete;
    Lock &operator=(const Lock &) = delete;
    Lock(Lock &&o) noexcept : fd(o.fd), path(std::move(o.path)) { o.fd = -1; }
    Lock &operator=(Lock &&o) noexcept { if (this != &o) { if (fd >= 0) close(fd); fd = o.fd; path = std::move(o.path); o.fd = -1; } return *this; }
};

std::string mapping_name(const Descriptor &d) {
    // macOS limits POSIX shared-memory names to a small fixed length. Keep the
    // descriptor filename readable, but derive a short stable mapping name.
    uint64_t hash = 1469598103934665603ull;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(d.source.name); *p; ++p)
    {
        hash ^= *p;
        hash *= 1099511628211ull;
    }
    char suffix[17]{};
    std::snprintf(suffix, sizeof(suffix), "%016llx", static_cast<unsigned long long>(hash));
    return std::string("/a") + std::to_string(static_cast<unsigned long long>(getuid())) + "-" + suffix;
}
struct Mapping {
    int fd = -1;
    Wire *wire = nullptr;
    uint64_t initial_head = 0, initial_generation = 0;
    aud_io_format prepared{};
    std::vector<uint8_t> scratch_a, scratch_b;
    bool writable = false;
    ~Mapping() {
        if (wire) munmap(wire, sizeof(Wire));
        if (fd >= 0) close(fd);
    }
    void commit(aud_io_format) noexcept {}
    static std::unique_ptr<Mapping> create(Descriptor &d) {
        auto m = std::make_unique<Mapping>();
        auto name = mapping_name(d);
        m->fd = shm_open(name.c_str(), O_CREAT | O_RDWR, 0600);
        require(m->fd >= 0, "Cannot create shared memory");
        require(ftruncate(m->fd, sizeof(Wire)) == 0, "Cannot size shared memory");
        m->wire = static_cast<Wire *>(mmap(nullptr, sizeof(Wire), PROT_READ | PROT_WRITE, MAP_SHARED, m->fd, 0));
        require(m->wire != MAP_FAILED, "Cannot map sender memory");
        m->writable = true;
        bool fresh = m->wire->header.signature != magic || m->wire->header.protocol != 1 ||
                     m->wire->header.bytes != sizeof(Wire) || m->wire->header.frames != capacity ||
                     std::memcmp(m->wire->header.name, d.source.name, 65) != 0;
        if (fresh) {
            std::memset(m->wire, 0, sizeof(Header));
            m->wire->header.signature = magic;
            m->wire->header.bytes = sizeof(Wire);
            m->wire->header.protocol = 1;
            m->wire->header.frames = capacity;
            std::memcpy(m->wire->header.name, d.source.name, sizeof(m->wire->header.name));
        }
        configure(m->wire->header, d);
        return m;
    }
    static std::unique_ptr<Mapping> open(const Descriptor &d, bool prepare = false) {
        auto m = std::make_unique<Mapping>();
        m->fd = shm_open(mapping_name(d).c_str(), O_RDONLY, 0);
        require(m->fd >= 0, "Source memory unavailable");
        m->wire = static_cast<Wire *>(mmap(nullptr, sizeof(Wire), PROT_READ, MAP_SHARED, m->fd, 0));
        require(m->wire != MAP_FAILED, "Cannot map receiver memory");
        const auto &h = m->wire->header;
        aud_io_format format{}; uint64_t generation = 0;
        require(h.signature == magic && h.protocol == 1 && h.bytes == sizeof(Wire) && h.frames == capacity &&
                snapshot(h, format, generation) && load(h.pid) == d.pid &&
                std::memcmp(h.name, d.source.name, 65) == 0, "Incompatible source memory");
        m->initial_head = load(h.head);
        m->initial_generation = generation;
        m->prepared = format;
        if (prepare) { m->scratch_a.resize(frame_bytes(format)); m->scratch_b.resize(frame_bytes(format)); }
        return m;
    }
};

bool process_alive(const Descriptor &d) noexcept {
    if (d.pid == 0 || d.process_birth == 0) return false;
    if (kill(static_cast<pid_t>(d.pid), 0) != 0 && errno != EPERM) return false;
    return process_birth(static_cast<pid_t>(d.pid)) == d.process_birth;
}

bool read_descriptor(const fs::path &path, Descriptor &d) {
    int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0) return false;
    ssize_t n = read(fd, &d, sizeof(d)); close(fd);
    if (n != sizeof(d) || d.signature != magic || d.protocol != 1 || d.bytes != sizeof(d) ||
        !valid(d.source.format) || !std::memchr(d.source.name, 0, sizeof(d.source.name)) || !valid_name(d.source.name))
        return false;
    return path.filename().string() == file_name(d.source.name) + ".source";
}
std::vector<Descriptor> enumerate(const fs::path &root) {
    std::vector<Descriptor> out;
    std::error_code ec;
    for (const auto &entry : fs::directory_iterator(root, ec)) {
        if (entry.path().extension() != ".source") continue;
        Descriptor d{};
        if (!read_descriptor(entry.path(), d)) continue;
        if (!process_alive(d)) { fs::remove(entry.path(), ec); fs::remove(root / (file_name(d.source.name) + ".alias"), ec); continue; }
        try {
            auto m = Mapping::open(d);
            d.source.format = m->prepared; d.source.generation = m->initial_generation;
            out.push_back(d);
        } catch (...) {}
    }
    std::sort(out.begin(), out.end(), [](const Descriptor &a, const Descriptor &b) { return std::strcmp(a.source.name, b.source.name) < 0; });
    return out;
}
void publish_record(const fs::path &target, const void *data, size_t size) {
    auto temp = target; temp += "." + std::to_string(random_id()) + ".tmp";
    int fd = open(temp.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
    require(fd >= 0, "Cannot publish source descriptor");
    bool ok = write(fd, data, size) == static_cast<ssize_t>(size); close(fd);
    if (!ok) { fs::remove(temp); throw std::runtime_error("Cannot publish source descriptor"); }
    std::error_code ec; fs::rename(temp, target, ec);
    if (ec) { fs::remove(temp); throw std::runtime_error("Cannot commit source descriptor"); }
}
void publish(const fs::path &root, const Descriptor &d) { publish_record(root / (file_name(d.source.name) + ".source"), &d, sizeof(d)); }
struct AliasRecord { uint64_t process_birth; uint32_t pid; char alias[AUD_IO_ALIAS_CAPACITY]; };
static_assert(offsetof(AliasRecord, alias) == 12);
fs::path alias_path(const fs::path &root, const Descriptor &d) { return root / (file_name(d.source.name) + ".alias"); }
bool valid_alias(const char *alias) noexcept { return alias && std::strlen(alias) < AUD_IO_ALIAS_CAPACITY; }
void publish_alias(const fs::path &root, const Descriptor &d, const char *alias) {
    AliasRecord record{}; record.process_birth = d.process_birth; record.pid = d.pid;
    std::memcpy(record.alias, alias, std::strlen(alias) + 1);
    publish_record(alias_path(root, d), &record, offsetof(AliasRecord, alias) + sizeof(record.alias));
}
aud_io_source_alias read_alias(const fs::path &root, const Descriptor &d) {
    aud_io_source_alias result{}; std::memcpy(result.name, d.source.name, sizeof(result.name));
    int fd = open(alias_path(root, d).c_str(), O_RDONLY); if (fd < 0) return result;
    AliasRecord record{}; auto n = read(fd, &record, sizeof(record)); close(fd);
    if (n == static_cast<ssize_t>(offsetof(AliasRecord, alias) + sizeof(record.alias)) && record.process_birth == d.process_birth &&
        record.pid == d.pid && std::memchr(record.alias, 0, sizeof(record.alias)) && valid_alias(record.alias))
        std::memcpy(result.alias, record.alias, std::strlen(record.alias) + 1);
    return result;
}
std::string reserve_name(const fs::path &root, const char *requested, Lock &reservation) {
    require(valid_name(requested), "Name must match ^[A-Za-z0-9][A-Za-z0-9_-]{0,63}$");
    std::string base(requested);
    for (unsigned index = 0; index < 10000; ++index) {
        std::string suffix = index == 0 ? "" : "_" + std::to_string(index);
        size_t length = std::min(base.size(), size_t(64) - suffix.size());
        std::string candidate = base.substr(0, length) + suffix;
        auto path = root / (file_name(candidate.c_str()) + ".lock");
        int fd = open(path.c_str(), O_CREAT | O_EXCL | O_RDWR, 0600);
        if (fd >= 0) { reservation.fd = fd; reservation.path = path; return candidate; }
        if (errno != EEXIST) throw std::runtime_error("Cannot reserve source display name");
        Descriptor d{};
        auto source = root / (file_name(candidate.c_str()) + ".source");
        if (read_descriptor(source, d) && !process_alive(d)) { unlink(path.c_str()); unlink(source.c_str()); continue; }
    }
    throw std::runtime_error("Too many sources with the same display name");
}

bool frame(const Mapping &m, uint64_t index, Layout l, uint8_t *out) noexcept {
    uint32_t slot = uint32_t(index % l.frames); const uint64_t &sequence = m.wire->sequences[slot];
    uint64_t expected = index * 2 + 2;
    for (int retry = 0; retry < 2; ++retry) {
        if (load(sequence) != expected) continue;
        for (uint32_t word = 0; word < l.words; ++word) {
            uint64_t value = load(m.wire->payload[size_t(slot) * l.words + word]);
            std::memcpy(out + size_t(word) * 8, &value, std::min(8u, l.bytes - word * 8));
        }
        if (load(sequence) == expected) return true;
    }
    return false;
}
double decode(const uint8_t *data, uint32_t type) noexcept {
    switch (type) {
    case AUD_IO_S16: { int16_t v; std::memcpy(&v, data, 2); return double(v) / 32768.; }
    case AUD_IO_S24: { int32_t v = int32_t(uint32_t(data[0]) | (uint32_t(data[1]) << 8) | (uint32_t(data[2]) << 16)); if (v & 0x800000) v -= 0x1000000; return double(v) / 8388608.; }
    case AUD_IO_S32: { int32_t v; std::memcpy(&v, data, 4); return double(v) / 2147483648.; }
    case AUD_IO_S8: { int8_t v; std::memcpy(&v, data, 1); return double(v) / 128.; }
    case AUD_IO_U8: return (double(*data) - 128.) / 128.;
    case AUD_IO_S64: { int64_t v; std::memcpy(&v, data, 8); return double(v) / 9223372036854775808.; }
    case AUD_IO_F32: { float v; std::memcpy(&v, data, 4); return std::isfinite(v) ? v : 0.; }
    case AUD_IO_F64: { double v; std::memcpy(&v, data, 8); return std::isfinite(v) ? v : 0.; }
    default: return 0;
    }
}
void encode(uint8_t *data, aud_io_format f, double value) noexcept {
    if (f.sample_type == AUD_IO_F32) { float v = float(value); std::memcpy(data, &v, 4); return; }
    if (f.sample_type == AUD_IO_F64) { std::memcpy(data, &value, 8); return; }
    uint32_t bits = sample_bytes(f.sample_type) * 8, valid_bits = f.valid_bits ? f.valid_bits : bits;
    double scale = std::ldexp(1., int(valid_bits) - 1);
    int64_t maximum = valid_bits == 64 ? INT64_MAX : int64_t((uint64_t(1) << (valid_bits - 1)) - 1);
    int64_t minimum = valid_bits == 64 ? INT64_MIN : -int64_t(uint64_t(1) << (valid_bits - 1));
    int64_t n = value >= 1. ? maximum : value <= -1. ? minimum : int64_t(std::llround(value * scale));
    n = std::clamp(n, minimum, maximum); uint64_t packed = uint64_t(n) << (bits - valid_bits);
    if (f.sample_type == AUD_IO_U8) packed = (packed + 128) & 255;
    std::memcpy(data, &packed, sample_bytes(f.sample_type));
}
} // namespace impl

struct aud_io_sender {
    impl::fs::path root; impl::Lock name_claim; impl::Descriptor descriptor{}; std::unique_ptr<impl::Mapping> mapping; uint64_t position = 0;
    ~aud_io_sender() {
        if (mapping) impl::store(mapping->wire->header.alive, 0);
        if (mapping) shm_unlink(impl::mapping_name(descriptor).c_str());
        std::error_code ec;
        impl::fs::remove(root / (impl::file_name(descriptor.source.name) + ".source"), ec);
        impl::fs::remove(impl::alias_path(root, descriptor), ec);
    }
};
struct aud_io_receiver {
    impl::fs::path root; std::atomic<bool> stop{false}; std::thread worker; std::mutex mutex; std::string selector; aud_io_format output{}; bool native = false;
    std::unique_ptr<impl::Mapping> owned; std::array<std::unique_ptr<impl::Mapping>, 2> retired; std::atomic<impl::Mapping *> current{nullptr}, hazard{nullptr}; aud_io_source selected{};
    uint64_t last_generation = 0; double cursor = 0; bool primed = false;
    void collect() { auto *protected_view = hazard.load(); for (auto &view : retired) if (view.get() != protected_view) view.reset(); }
    void replace(std::unique_ptr<impl::Mapping> next, aud_io_source info) {
        collect(); std::unique_ptr<impl::Mapping> *slot = nullptr; for (auto &v : retired) if (!v) { slot = &v; break; }
        current.store(next.get()); if (owned && slot) *slot = std::move(owned); owned = std::move(next); selected = info; collect();
    }
    void refresh() {
        std::string wanted;
        { std::lock_guard lock(mutex); wanted = selector; }
        auto all = impl::enumerate(root); const impl::Descriptor *found = nullptr;
        for (auto &d : all) if (wanted == d.source.name) { found = &d; break; }
        if (found) {
            std::lock_guard lock(mutex);
            if (owned && selected.generation == found->source.generation && std::strcmp(selected.name, found->source.name) == 0) { selected = found->source; collect(); return; }
        }
        if (!found) { std::lock_guard lock(mutex); replace(nullptr, {}); return; }
        try { auto next = impl::Mapping::open(*found, true); std::lock_guard lock(mutex); if (selector == wanted) replace(std::move(next), found->source); }
        catch (...) { std::lock_guard lock(mutex); replace(nullptr, {}); }
    }
    void run() noexcept { while (!stop.load()) { refresh(); std::this_thread::sleep_for(std::chrono::milliseconds(100)); } }
    ~aud_io_receiver() { stop.store(true); if (worker.joinable()) worker.join(); }
};
struct aud_io_watch {
    impl::fs::path root; std::atomic<bool> stop{false}; std::thread worker; aud_io_sources_changed callback = nullptr; aud_io_aliases_changed alias_callback = nullptr; void *user = nullptr;
    void run() noexcept {
        try {
            std::vector<aud_io_source> previous; std::vector<aud_io_source_alias> previous_aliases; bool first = true;
            while (!stop.load()) {
                auto sources = impl::enumerate(root); std::vector<aud_io_source> snapshot; std::vector<aud_io_source_alias> aliases;
                for (auto &d : sources) { if (callback) snapshot.push_back(d.source); else aliases.push_back(impl::read_alias(root, d)); }
                bool changed = first || snapshot.size() != previous.size() ||
                               (snapshot.size() && std::memcmp(snapshot.data(), previous.data(),
                                                               snapshot.size() * sizeof(aud_io_source)) != 0);
                bool alias_changed = first || aliases.size() != previous_aliases.size() ||
                                     (aliases.size() && std::memcmp(aliases.data(), previous_aliases.data(),
                                                                    aliases.size() * sizeof(aud_io_source_alias)) != 0);
                if (callback && changed) { callback(user, snapshot.data(), uint32_t(snapshot.size())); previous = snapshot; }
                if (alias_callback && alias_changed) { alias_callback(user, aliases.data(), uint32_t(aliases.size())); previous_aliases = aliases; }
                first = false; std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        } catch (...) {}
    }
    ~aud_io_watch() { stop.store(true); if (worker.joinable()) worker.join(); }
};

extern "C" {
const char *aud_io_version() { return AUD_IO_VERSION; }
const char *aud_io_last_error() { return impl::error.c_str(); }
uint32_t aud_io_sample_bytes(uint32_t t) { return impl::sample_bytes(t); }
int aud_io_list_sources(aud_io_source **sources, uint32_t *count) {
    if (!sources || !count) return AUD_IO_INVALID; *sources = nullptr; *count = 0;
    return impl::control([&] { auto list = impl::enumerate(impl::directory()); auto data = std::make_unique<aud_io_source[]>(list.size()); for (size_t i = 0; i < list.size(); ++i) data[i] = list[i].source; *count = uint32_t(list.size()); *sources = data.release(); });
}
void aud_io_free_sources(aud_io_source *p) { delete[] p; }
int aud_io_get_source(const char *name, aud_io_source *out) {
    if (!out || !impl::valid_name(name)) return AUD_IO_INVALID; *out = {}; bool found = false;
    int status = impl::control([&] { impl::Descriptor d{}; auto root = impl::directory(); if (!impl::read_descriptor(root / (impl::file_name(name) + ".source"), d)) return; if (!impl::process_alive(d)) return; try { auto m = impl::Mapping::open(d); *out = d.source; out->format = m->prepared; out->generation = m->initial_generation; found = true; } catch (...) {} });
    return status != AUD_IO_OK ? status : found ? AUD_IO_OK : AUD_IO_NOT_FOUND;
}
int aud_io_sender_open(const char *name, const aud_io_format *format, aud_io_sender **out) {
    if (!out || !format || !impl::valid(*format)) return AUD_IO_INVALID; *out = nullptr;
    return impl::control([&] { auto s = std::make_unique<aud_io_sender>(); s->root = impl::directory(); auto actual = impl::reserve_name(s->root, name, s->name_claim); std::memcpy(s->descriptor.source.name, actual.c_str(), actual.size() + 1); s->descriptor.pid = uint32_t(getpid()); s->descriptor.process_birth = impl::process_birth(getpid()); s->descriptor.source.format = *format; s->descriptor.source.generation = impl::random_id(); s->mapping = impl::Mapping::create(s->descriptor); impl::publish(s->root, s->descriptor); *out = s.release(); });
}
int aud_io_sender_set_alias(aud_io_sender *sender, const char *alias) {
    if (!sender) return AUD_IO_INVALID; if (!alias) alias = "";
    return impl::control([&] { impl::require(impl::valid_alias(alias), "Alias must be valid UTF-8 and at most 1024 bytes"); impl::publish_alias(sender->root, sender->descriptor, alias); });
}
int aud_io_sender_info(aud_io_sender *s, aud_io_source *out) { if (!s || !out) return AUD_IO_INVALID; *out = s->descriptor.source; return AUD_IO_OK; }
int aud_io_sender_set_format(aud_io_sender *s, const aud_io_format *f) {
    if (!s || !f || !impl::valid(*f)) return AUD_IO_INVALID;
    return impl::control([&] { if (impl::same_format(s->descriptor.source.format, *f)) return; auto d = s->descriptor; d.source.format = *f; d.source.generation = impl::random_id(); s->mapping->commit(*f); impl::configure(s->mapping->wire->header, d, s->position); try { impl::publish(s->root, d); } catch (...) { impl::configure(s->mapping->wire->header, s->descriptor, s->position); throw; } s->descriptor = d; });
}
void aud_io_sender_close(aud_io_sender *s) { delete s; }
uint32_t aud_io_sender_write(aud_io_sender *s, const void *pcm, uint64_t bytes, uint32_t frames) {
    if (!s || !pcm || frames > impl::max_frames) return 0; auto &m = *s->mapping; auto l = impl::layout(s->descriptor.source.format); uint32_t stride = l.bytes;
    if (bytes < uint64_t(stride) * frames || uint64_t(stride) * frames > impl::payload_bytes || s->position >= (uint64_t(1) << 62) - frames) return 0;
    const auto *data = static_cast<const uint8_t *>(pcm);
    for (uint32_t i = 0; i < frames; ++i) { uint64_t pos = s->position + i; uint32_t slot = uint32_t(pos % l.frames); impl::store(m.wire->sequences[slot], pos * 2 + 1); for (uint32_t word = 0; word < l.words; ++word) { uint64_t value = 0; std::memcpy(&value, data + uint64_t(i) * stride + size_t(word) * 8, std::min(8u, stride - word * 8)); impl::store(m.wire->payload[size_t(slot) * l.words + word], value); } impl::store(m.wire->sequences[slot], pos * 2 + 2); }
    s->position += frames; impl::store(m.wire->header.head, s->position); return frames;
}
int aud_io_receiver_open(const char *selector, const aud_io_format *output, aud_io_receiver **out) {
    if (!impl::valid_name(selector) || !out || (output && !impl::valid(*output))) return AUD_IO_INVALID; *out = nullptr;
    return impl::control([&] { auto r = std::make_unique<aud_io_receiver>(); r->root = impl::directory(); r->selector = selector; r->native = output == nullptr; if (output) r->output = *output; r->refresh(); r->worker = std::thread([p = r.get()] { p->run(); }); *out = r.release(); });
}
int aud_io_receiver_set_source(aud_io_receiver *r, const char *selector) { if (!r || !impl::valid_name(selector)) return AUD_IO_INVALID; return impl::control([&] { { std::lock_guard lock(r->mutex); r->selector = selector; r->replace(nullptr, {}); } r->refresh(); }); }
int aud_io_receiver_info(aud_io_receiver *r, aud_io_source *out) { if (!r || !out) return AUD_IO_INVALID; std::lock_guard lock(r->mutex); if (!r->owned) return AUD_IO_NOT_FOUND; aud_io_format format{}; uint64_t generation = 0; if (!impl::snapshot(r->owned->wire->header, format, generation)) return AUD_IO_NOT_FOUND; *out = r->selected; out->format = format; out->generation = generation; return AUD_IO_OK; }
void aud_io_receiver_close(aud_io_receiver *r) { delete r; }
aud_io_read_result aud_io_receiver_read(aud_io_receiver *r, void *pcm, uint64_t bytes, uint32_t frames) {
    aud_io_read_result result{}; result.flags = AUD_IO_WAITING; if (!r || !pcm || frames > impl::max_frames || bytes > impl::payload_bytes) return result;
    int silence = !r->native && r->output.sample_type == AUD_IO_U8 ? 128 : 0; std::memset(pcm, silence, size_t(bytes));
    impl::Mapping *m = nullptr; for (int retry = 0; retry < 3; ++retry) { m = r->current.load(); r->hazard.store(m); if (m == r->current.load()) break; r->hazard.store(nullptr); m = nullptr; }
    struct Clear { std::atomic<impl::Mapping *> &h; ~Clear() { h.store(nullptr); } } clear{r->hazard};
    if (!r->native) result.format = r->output; if (!m || impl::load(m->wire->header.alive) != 1) { r->primed = false; return result; }
    aud_io_format source{}; uint64_t generation = 0; if (!impl::snapshot(m->wire->header, source, generation)) return result; if (!impl::same_format(source, m->prepared)) return result;
    auto output = r->native ? source : r->output; result.format = output; result.generation = generation; result.flags = 0; uint32_t stride = impl::frame_bytes(output); frames = uint32_t(std::min<uint64_t>(frames, bytes / stride)); auto head = impl::load(m->wire->header.head); auto l = impl::layout(source); double target = std::min(double(source.sample_rate) * .020, double(l.frames) / 4);
    if (r->last_generation != result.generation) { r->last_generation = result.generation; r->primed = false; r->cursor = double(generation == m->initial_generation ? m->initial_head : 0); result.flags |= AUD_IO_DISCONTINUITY; }
    if (double(head) - r->cursor > l.frames) { r->cursor = std::max(0., double(head) - target); result.flags |= AUD_IO_DISCONTINUITY; }
    if (!r->primed) { if (!r->native && double(head) - r->cursor < target) { result.flags |= AUD_IO_WAITING; return result; } r->primed = true; }
    auto *outp = static_cast<uint8_t *>(pcm);
    if (r->native) { for (uint32_t i = 0; i < frames; ++i) { auto index = uint64_t(r->cursor); if (index >= head) break; if (!impl::frame(*m, index, l, m->scratch_a.data())) { result.flags |= AUD_IO_DISCONTINUITY; break; } std::memcpy(outp + uint64_t(i) * stride, m->scratch_a.data(), stride); r->cursor += 1; ++result.frames; } }
    else { double ratio = double(source.sample_rate) / output.sample_rate; double correction = std::clamp((double(head) - r->cursor - target) / std::max(1., target) * .0001, -.002, .002); if (std::abs(double(head) - r->cursor - target) < target * .25) correction = 0; double step = ratio * (1. + correction); uint32_t sb = impl::sample_bytes(source.sample_type), ob = impl::sample_bytes(output.sample_type); for (uint32_t i = 0; i < frames; ++i) { uint64_t index = uint64_t(r->cursor); double frac = r->cursor - double(index); if (index >= head || (frac > 1e-9 && index + 1 >= head)) break; if (!impl::frame(*m, index, l, m->scratch_a.data()) || (frac > 1e-9 && !impl::frame(*m, index + 1, l, m->scratch_b.data()))) { result.flags |= AUD_IO_DISCONTINUITY; break; } auto value = [&](uint32_t ch) { double x = impl::decode(m->scratch_a.data() + size_t(ch) * sb, source.sample_type); if (frac > 1e-9) x += (impl::decode(m->scratch_b.data() + size_t(ch) * sb, source.sample_type) - x) * frac; return x; }; for (uint32_t ch = 0; ch < output.channels; ++ch) { double x = 0; if (output.channels == 1 && source.channels == 2) x = (value(0) + value(1)) * .5; else if (source.channels == 1) x = value(0); else if (ch < source.channels) x = value(ch); impl::encode(outp + uint64_t(i) * stride + size_t(ch) * ob, output, x); } r->cursor += step; ++result.frames; } }
    if (impl::load(m->wire->header.generation) != generation || impl::load(m->wire->header.alive) != 1) { std::memset(pcm, silence, size_t(bytes)); result.frames = 0; result.flags = AUD_IO_WAITING | AUD_IO_DISCONTINUITY; r->primed = false; }
    if (result.frames < frames) result.flags |= AUD_IO_UNDERRUN; return result;
}
static int open_watch(aud_io_sources_changed callback, aud_io_aliases_changed alias_callback, void *user, aud_io_watch **out) {
    if ((!callback && !alias_callback) || !out) return AUD_IO_INVALID; *out = nullptr;
    return impl::control([&] { auto w = std::make_unique<aud_io_watch>(); w->root = impl::directory(); w->callback = callback; w->alias_callback = alias_callback; w->user = user; w->worker = std::thread([p = w.get()] { p->run(); }); *out = w.release(); });
}
int aud_io_watch_sources(aud_io_sources_changed callback, void *user, aud_io_watch **out) { return open_watch(callback, nullptr, user, out); }
int aud_io_watch_source_aliases(aud_io_aliases_changed callback, void *user, aud_io_watch **out) { return open_watch(nullptr, callback, user, out); }
void aud_io_watch_close(aud_io_watch *w) { delete w; }
}
