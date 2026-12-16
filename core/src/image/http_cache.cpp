module;
#if LITO_FEAT_IMAGE_HTTP && defined(__linux__) && !defined(__ANDROID__)
#include <fcntl.h>
#endif

module vui;

#if LITO_FEAT_IMAGE_HTTP && defined(__linux__) && !defined(__ANDROID__)
import :image.http_cache;
import :image.http;
import licrypto;
import rstd;
import :image.memory;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::bytes::Bytes;
using rstd::bytes::BytesMut;
using rstd::fs::Dir;
using rstd::fs::File;
using rstd::fs::FileLock;
using rstd::fs::Metadata;
using rstd::fs::OpenOptions;
using rstd::path::PathBuf;
using rstd::sync::Mutex;
using rstd::sync::atomic::Atomic;
using rstd::sync::atomic::Ordering;
using rstd::time::SystemTime;
using FsPath = rstd::path::Path;

namespace vui {
namespace {
constexpr usize item_limit { 32 * 1024 * 1024 };
constexpr usize entry_limit { 4096 };
constexpr u64 legacy_magic { 0x57575448554d4231ULL };  // WWTHUMB1
constexpr u64 version_magic { 0x57575448554d4232ULL }; // WWTHUMB2
constexpr u64 legacy_header_size { 24 };
constexpr u64 version_header_size { 32 };

auto not_found(const rstd::io::Error &error) -> bool {
    return error.kind() == rstd::io::ErrorKind { rstd::io::ErrorKind::NotFound };
}

auto owned_file(const Metadata &metadata) -> bool {
    return metadata.is_file() && metadata.nlink() == u64(1);
}

auto entry_path(ref<str> public_url) -> Option<PathBuf> {
    auto digest = licrypto::sha256_hex(public_url).ok();
    if (!digest)
        return None();
    digest->push_str(".thumb"_str);
    return Some(PathBuf::from(rstd::move(digest).unwrap()));
}

auto entry_name(ref<str> name) -> bool {
    if (name.len() != usize(70) || !name.ends_with(".thumb"_str))
        return false;
    auto bytes = name.as_bytes();
    for (usize i {}; i < usize(64); ++i) {
        const auto c = bytes[i].to_primitive();
        if ((c < '0' || c > '9') && (c < 'a' || c > 'f'))
            return false;
    }
    return true;
}

auto unix_now() -> Option<u64> {
    const auto seconds = SystemTime::now().as_unix_time().seconds;
    if (seconds < i64(0))
        return None();
    return Some(u64(seconds.to_primitive()));
}

auto open_file(const Dir &dir, ref<FsPath> path) -> Option<File> {
    // Stat and open can overlap a replacement that unlinks the previous inode.
    auto readable = [](const Metadata &info) {
        return info.is_file() && info.nlink() <= u64(1);
    };
    auto before = dir.symlink_metadata(path);
    if (!before || !readable(*before))
        return None();
    auto file =
        dir.open_file_with(
               path,
               OpenOptions::make().read(true).custom_flags(i32(O_NOFOLLOW | O_NONBLOCK)))
            .ok();
    if (!file)
        return None();
    auto after = file->metadata();
    if (!after || !readable(*after))
        return None();
    return file;
}

auto acquire_mutation(const Dir &dir, bool wait = false) -> Option<FileLock> {
    auto path = PathBuf::from(".lock"_str);
    auto existing = dir.symlink_metadata(path.as_path());
    if (existing ? !owned_file(*existing) : !not_found(existing.unwrap_err()))
        return None();
    auto file = dir.open_file_with(path.as_path(),
                                   OpenOptions::make()
                                       .write(true)
                                       .create(true)
                                       .custom_flags(i32(O_NOFOLLOW | O_NONBLOCK))
                                       .mode(u32(0600)));
    if (!file)
        return None();
    auto metadata = file->metadata();
    if (!metadata || !owned_file(*metadata))
        return None();
    if (wait)
        return FileLock::acquire(rstd::move(file).unwrap(), rstd::fs::FileLockMode::Exclusive).ok();
    auto lock = FileLock::try_acquire(rstd::move(file).unwrap(), rstd::fs::FileLockMode::Exclusive);
    if (!lock)
        return None();
    return rstd::move(lock).unwrap();
}

auto clear_pending(const Dir &dir, ref<FsPath> pending) -> bool {
    auto metadata = dir.symlink_metadata(pending);
    if (!metadata)
        return not_found(metadata.unwrap_err());
    return owned_file(*metadata) && dir.remove_file(pending).is_ok();
}

struct Entry {
    PathBuf path;
    u64 size;
    SystemTime modified;
};

struct Inventory {
    Vec<Entry, rstd::alloc::SharedAllocator> entries { image_allocator(ImageMemoryKind::Control) };
    u64 used {};
    usize count {};
};

auto inventory(const Dir &dir) -> Option<Inventory> {
    // Keep enumeration on the same directory descriptor used by every operation below.
    auto root = PathBuf::from(rstd::format("/proc/self/fd/{}", dir.as_raw_fd()));
    auto entries = rstd::fs::read_dir(root.as_path());
    if (!entries)
        return None();
    Inventory result;
    while (auto next = entries->next()) {
        if (!*next)
            return None();
        auto name = (**next).file_name();
        auto text = name.as_os_str().to_str();
        if (!text || !entry_name(*text))
            continue;
        auto path = PathBuf::from(rstd::move(name));
        auto info = dir.symlink_metadata(path.as_path());
        if (!info || !owned_file(*info))
            continue;
        if (++result.count > entry_limit || info->len() > u64::MAX - result.used)
            return None();
        result.used += info->len();
        auto modified = info->modified().ok();
        result.entries.push(
            Entry { rstd::move(path), info->len(), modified.unwrap_or(SystemTime::unix_epoch()) });
    }
    return Some(rstd::move(result));
}

auto trim(const Dir &dir, Inventory &entries, u64 maximum, usize count,
          const PathBuf *replacing = nullptr, u64 replacement_size = {}) -> bool {
    const auto fits = [&] {
        return entries.count <= count && entries.used - replacement_size <= maximum;
    };
    if (fits())
        return true;
    rstd::slice_::sort_unstable_by(entries.entries.deref_mut(), [](const Entry &a, const Entry &b) {
        return a.modified < b.modified;
    });
    for (const auto &entry : entries.entries) {
        if (replacing && entry.path.as_path() == replacing->as_path())
            continue;
        auto current = dir.symlink_metadata(entry.path.as_path());
        if (current && owned_file(*current) && dir.remove_file(entry.path.as_path()).is_ok()) {
            entries.used -= entry.size;
            --entries.count;
        }
        if (fits())
            return true;
    }
    return false;
}

auto read_u64(const File &file, u64 offset) -> Option<u64> {
    u64::ByteArray bytes {};
    if (!file.read_exact_at(bytes.as_mut_slice(), offset))
        return None();
    return Some(u64::from_be_bytes(bytes));
}

auto write_u64(File &file, u64 value) -> bool {
    const auto bytes = value.to_be_bytes();
    return file.write_all(bytes.as_slice()).is_ok();
}
} // namespace

struct ImageHttpDiskCache::State {
    Dir dir;
    Mutex<u64> maximum;
    mutable Atomic<u64> bytes_used { u64 {} };
    mutable Atomic<u64> generation { u64 {} };

    State(Dir directory, u64 maximum_bytes)
        : dir(rstd::move(directory)), maximum(maximum_bytes) {}
};

ImageHttpDiskCache::ImageHttpDiskCache(Dir directory, u64 maximum_bytes)
    : state_(Box<State, rstd::alloc::SharedAllocator>::make_in(
          image_allocator(ImageMemoryKind::Control), rstd::move(directory), maximum_bytes)) {}

ImageHttpDiskCache::ImageHttpDiskCache(ImageHttpDiskCache &&) noexcept = default;
auto ImageHttpDiskCache::operator=(ImageHttpDiskCache &&) noexcept -> ImageHttpDiskCache & = default;
ImageHttpDiskCache::~ImageHttpDiskCache() = default;

auto ImageHttpDiskCache::read_versioned(ref<str> public_url) const -> Option<ImageHttpResponse> {
    if (!image_http_url(public_url))
        return None();
    auto path = entry_path(public_url);
    auto now = unix_now();
    if (!path || !now)
        return None();
    auto file = open_file(state_->dir, path->as_path());
    if (!file)
        return None();
    auto info = file->metadata();
    if (!info || info->len() <= legacy_header_size)
        return None();
    auto tag = read_u64(*file, u64(0));
    if (!tag || (*tag != legacy_magic && *tag != version_magic))
        return None();
    const auto header_size = *tag == version_magic ? version_header_size : legacy_header_size;
    if (info->len() <= header_size || info->len() > header_size + u64(item_limit.to_primitive()))
        return None();
    const auto size = info->len() - header_size;
    auto expiry = read_u64(*file, u64(8));
    auto length = read_u64(*file, u64(16));
    if (!expiry || *expiry <= *now || !length || *length != size)
        return None();
    const auto received_at = *tag == version_magic ? read_u64(*file, u64(24)) : None<u64>();
    if (*tag == version_magic && (!received_at || *received_at > *now))
        return None();
    const auto capacity = usize(size.to_primitive());
    auto storage = BytesMut::try_with_capacity_in(capacity, image_allocator(ImageMemoryKind::Encoded));
    if (storage.is_err())
        return None();
    auto bytes = rstd::move(storage).unwrap();
    bytes.resize(capacity, u8(0));
    if (!file->read_exact_at(bytes.as_mut_slice(), header_size))
        return None();
    now = unix_now();
    if (!now || *now >= *expiry || (received_at && *now < *received_at))
        return None();
    auto body = bytes.freeze();
    auto version = received_at
                       ? ImageHttpVersion::from_body(body, *received_at, *expiry)
                       : None<ImageHttpVersion>();
    return Some(ImageHttpResponse { rstd::move(body), rstd::move(version) });
}

void ImageHttpDiskCache::write_versioned(ref<str> public_url, const Bytes &bytes,
                                         const Option<ImageHttpVersion> &version,
                                         Option<u64> generation) const {
    if (!image_http_url(public_url))
        return;
    // This URL-only store cannot select a representation by Vary.
    if (!version || !version->fresh() || version->varies_by_request()) {
        erase(public_url, generation);
        return;
    }
    if (!version->matches_body(bytes))
        return;
    write_entry(public_url, bytes, version->expires_at(), version->received_at(), generation);
}

void ImageHttpDiskCache::write_entry(ref<str> public_url, const Bytes &bytes, u64 expiry,
                                     u64 received_at, Option<u64> generation) const {
    if (bytes.is_empty() || bytes.len() > item_limit)
        return;
    auto path = entry_path(public_url);
    auto now = unix_now();
    if (!path || !now || expiry <= *now || received_at > *now)
        return;

    auto guard = state_->maximum.lock();
    if (!guard || (generation && *generation != this->generation()))
        return;
    const auto &dir = state_->dir;
    auto lock = acquire_mutation(dir);
    if (!lock)
        return;
    auto target = dir.symlink_metadata(path->as_path());
    if (target ? !owned_file(*target) : !not_found(target.unwrap_err()))
        return;

    const auto pending = PathBuf::from(".pending"_str);
    const auto size = u64(bytes.len().to_primitive());
    const auto new_size = size + version_header_size;
    if (new_size > **guard || !clear_pending(dir, pending.as_path()))
        return;
    auto entries = inventory(dir);
    if (!entries)
        return;
    const auto old_size = target ? target->len() : u64 {};
    if (old_size > entries->used)
        return;
    const bool fits = trim(dir, *entries, **guard - new_size, target ? entry_limit : entry_limit - usize(1), &*path, old_size);
    state_->bytes_used.store(entries->used, Ordering::Release);
    if (!fits)
        return;
    auto temp = dir.open_file_with(pending.as_path(),
                                   OpenOptions::make()
                                       .write(true)
                                       .create_new(true)
                                       .custom_flags(i32(O_NOFOLLOW))
                                       .mode(u32(0600)));
    if (!temp)
        return;
    if (!write_u64(*temp, version_magic) ||
        !write_u64(*temp, expiry) || !write_u64(*temp, size) ||
        !write_u64(*temp, received_at) || !temp->write_all(bytes.as_slice()) ||
        !dir.rename(pending.as_path(), dir, path->as_path()))
        (void)dir.remove_file(pending.as_path());
    else
        state_->bytes_used.store(entries->used - old_size + new_size, Ordering::Release);
}

void ImageHttpDiskCache::erase(ref<str> public_url, Option<u64> generation) const {
    if (!image_http_url(public_url))
        return;
    auto path = entry_path(public_url);
    if (!path)
        return;
    auto guard = state_->maximum.lock();
    if (!guard || (generation && *generation != this->generation()))
        return;
    const auto &dir = state_->dir;
    auto lock = acquire_mutation(dir);
    if (!lock)
        return;
    auto target = dir.symlink_metadata(path->as_path());
    if (target && owned_file(*target) && dir.remove_file(path->as_path())) {
        const auto used = bytes_used();
        state_->bytes_used.store(used > target->len() ? used - target->len() : u64 {}, Ordering::Release);
    }
}

auto ImageHttpDiskCache::bytes_used() const -> u64 {
    return state_->bytes_used.load(Ordering::Acquire);
}

auto ImageHttpDiskCache::generation() const -> u64 {
    return state_->generation.load(Ordering::Acquire);
}

auto ImageHttpDiskCache::refresh_usage() const -> bool {
    auto guard = state_->maximum.lock();
    if (!guard)
        return false;
    const auto entries = inventory(state_->dir);
    if (!entries)
        return false;
    state_->bytes_used.store(entries->used, Ordering::Release);
    return true;
}

auto ImageHttpDiskCache::set_maximum(u64 maximum) const -> bool {
    auto guard = state_->maximum.lock();
    if (!guard)
        return false;
    const auto &dir = state_->dir;
    auto lock = acquire_mutation(dir, true);
    if (!lock)
        return false;
    auto entries = inventory(dir);
    if (!entries)
        return false;
    const bool fits = trim(dir, *entries, maximum, entry_limit);
    if (fits)
        **guard = maximum;
    state_->bytes_used.store(entries->used, Ordering::Release);
    return fits;
}

auto ImageHttpDiskCache::clear() const -> bool {
    auto guard = state_->maximum.lock();
    if (!guard)
        return false;
    const auto &dir = state_->dir;
    auto lock = acquire_mutation(dir, true);
    if (!lock)
        return false;
    const auto pending = PathBuf::from(".pending"_str);
    if (!clear_pending(dir, pending.as_path()))
        return false;
    auto entries = inventory(dir);
    if (!entries)
        return false;
    state_->generation.store(generation() + u64(1), Ordering::Release);
    const bool cleared = trim(dir, *entries, u64 {}, usize {});
    state_->bytes_used.store(entries->used, Ordering::Release);
    return cleared;
}
} // namespace vui
#endif
