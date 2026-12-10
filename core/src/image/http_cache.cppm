export module vui:image.http_cache;

#if LITO_FEAT_IMAGE_HTTP && defined(__linux__) && !defined(__ANDROID__)
import :image.http;
import rstd;

using namespace rstd::prelude;
using rstd::bytes::Bytes;
using rstd::fs::Dir;

export namespace vui {
// Uses a dedicated cache directory owned by the caller.
class ImageHttpDiskCache {
    struct State;
    Box<State, rstd::alloc::SharedAllocator> state_;

    void write_entry(ref<str> public_url, const Bytes &bytes, u64 expiry,
                     u64 received_at, Option<u64> generation) const;

  public:
    ImageHttpDiskCache(Dir directory, u64 maximum_bytes);
    ImageHttpDiskCache(ImageHttpDiskCache &&) noexcept;
    auto operator=(ImageHttpDiskCache &&) noexcept -> ImageHttpDiskCache &;
    ~ImageHttpDiskCache();

    auto read_versioned(ref<str> public_url) const -> Option<ImageHttpResponse>;
    void write_versioned(ref<str> public_url, const Bytes &bytes,
                         const Option<ImageHttpVersion> &version, Option<u64> generation = {}) const;
    void erase(ref<str> public_url, Option<u64> generation = {}) const;
    auto bytes_used() const -> u64;
    auto generation() const -> u64;
    auto refresh_usage() const -> bool;
    auto set_maximum(u64 maximum_bytes) const -> bool;
    auto clear() const -> bool;
};
} // namespace vui
#endif
