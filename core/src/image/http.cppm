export module vui:image.http;

#if LITO_FEAT_IMAGE_HTTP
import rstd;
import licrypto;
import ncrequest;

using namespace rstd::prelude;
using rstd::async::coro;
using rstd::bytes::Bytes;
using rstd::sync::Arc;
using rstd::time::Instant;

export namespace vui {
struct ImageHttpHeader {
    String name, value;

    auto clone() const -> ImageHttpHeader { return { name.clone(), value.clone() }; }
    auto operator==(const ImageHttpHeader &other) const -> bool {
        return name.as_str() == other.name.as_str() && value.as_str() == other.value.as_str();
    }
};

class ImageHttpVersion {
    licrypto::Sha256Digest entity_;
    u64 received_at_, expires_at_;
    Instant deadline_;

    ImageHttpVersion(licrypto::Sha256Digest entity, u64 received_at, u64 expires_at,
                     Instant deadline)
        : entity_(rstd::move(entity)),
          received_at_(received_at),
          expires_at_(expires_at),
          deadline_(deadline) {}

  public:
    // Use only with an admitted HTTP body or a verified versioned cache entry.
    static auto from_body(const Bytes &bytes, u64 received_at, u64 expires_at,
                          Option<Instant> original_deadline = {})
        -> Option<ImageHttpVersion>;
    auto same_entity(const ImageHttpVersion &other) const -> bool {
        return entity_ == other.entity_;
    }
    auto matches_body(const Bytes &bytes) const -> bool;
    auto received_at() const -> u64 { return received_at_; }
    auto expires_at() const -> u64 { return expires_at_; }
    auto fresh_at(u64 now, Instant instant) const -> bool {
        return now >= received_at_ && now < expires_at_ && instant < deadline_;
    }
    auto fresh() const -> bool;
};

struct ImageHttpCacheReceiptData;

class ImageHttpCacheReceipt {
    Arc<ImageHttpCacheReceiptData> state_;

    explicit ImageHttpCacheReceipt(Arc<ImageHttpCacheReceiptData> state);
    friend struct ImageHttpCacheReceiptData;

  public:
    ImageHttpCacheReceipt(ImageHttpCacheReceipt &&) noexcept;
    auto operator=(ImageHttpCacheReceipt &&) noexcept -> ImageHttpCacheReceipt &;
    ~ImageHttpCacheReceipt();
    auto clone() const -> ImageHttpCacheReceipt;
    // Publish only after at least one decode of this response succeeds.
    auto publish() const -> coro<bool>;
    // Discard the representation returned to this reader, never its replacement.
    auto invalidate() const -> coro<bool>;
};

struct ImageHttpResponse {
    Bytes bytes;
    // Only present for an anonymous, unredirected, reusable response.
    Option<ImageHttpVersion> version;
    Option<ImageHttpCacheReceipt> cache;
    bool from_cache {}, revalidated {};
};

auto image_http_url(ref<str> url) -> bool;
auto image_http_public_cacheable(ref<str> url, slice<ImageHttpHeader> headers) -> bool;
enum class ImageHttpCacheMode { Disabled,
                                Default,
                                Bypass };
struct ImageHttpOptions {
    usize max_encoded_bytes { 32 * 1024 * 1024 };
    // An optional response header that also rules out public reuse.
    String private_response_header;
    ImageHttpCacheMode cache_mode { ImageHttpCacheMode::Disabled };
};

// Default uses the caller's configured cache for eligible public requests only.
auto fetch_image_http(Arc<ncrequest::Session> session, String url,
                      Vec<ImageHttpHeader> headers, Arc<ncrequest::RequestControl> control,
                      ImageHttpOptions options = {}) -> coro<Option<ImageHttpResponse>>;
} // namespace vui

export namespace rstd {
template <>
struct Impl<clone::Clone, vui::ImageHttpHeader>
    : DefaultInImpl<clone::Clone, vui::ImageHttpHeader> {
    auto clone() const -> vui::ImageHttpHeader { return self().clone(); }
};
} // namespace rstd
#endif
