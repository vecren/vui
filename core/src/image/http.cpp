module vui;

#if LITO_FEAT_IMAGE_HTTP
import :image.http;
import :image.memory;
import lihttpto;
import lifetchto;
import licrypto;
import ncrequest;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::async::coro;
using rstd::bytes::Bytes;
using rstd::sync::Arc;
using rstd::time::Duration;
using rstd::time::Instant;
using rstd::time::SystemTime;

namespace vui {
struct ImageHttpCacheReceiptData {
    lifetchto::http::CacheReceipt receipt;
    Arc<ncrequest::RequestControl> control;

    ImageHttpCacheReceiptData(lifetchto::http::CacheReceipt value, Arc<ncrequest::RequestControl> request)
        : receipt(rstd::move(value)), control(rstd::move(request)) {}

    static auto make(lifetchto::http::CacheReceipt receipt, Arc<ncrequest::RequestControl> control)
        -> ImageHttpCacheReceipt {
        return ImageHttpCacheReceipt(Arc<ImageHttpCacheReceiptData>::make_in(
            image_allocator(ImageMemoryKind::Control),
            rstd::move(receipt),
            rstd::move(control)));
    }

    static auto apply(Arc<ImageHttpCacheReceiptData> state, bool publish) -> coro<bool> {
        if (publish && state->control->is_canceled()) {
            state->receipt.request_abort();
            co_return false;
        }
        if (publish)
            co_return (co_await state->receipt.confirm()).unwrap_or(false);
        co_return (co_await state->receipt.invalidate()).unwrap_or(false);
    }
};

ImageHttpCacheReceipt::ImageHttpCacheReceipt(Arc<ImageHttpCacheReceiptData> state)
    : state_(rstd::move(state)) {}
ImageHttpCacheReceipt::ImageHttpCacheReceipt(ImageHttpCacheReceipt &&) noexcept = default;
auto ImageHttpCacheReceipt::operator=(ImageHttpCacheReceipt &&) noexcept -> ImageHttpCacheReceipt & = default;
ImageHttpCacheReceipt::~ImageHttpCacheReceipt() = default;
auto ImageHttpCacheReceipt::clone() const -> ImageHttpCacheReceipt { return ImageHttpCacheReceipt(state_.clone()); }
auto ImageHttpCacheReceipt::publish() const -> coro<bool> { return ImageHttpCacheReceiptData::apply(state_.clone(), true); }
auto ImageHttpCacheReceipt::invalidate() const -> coro<bool> { return ImageHttpCacheReceiptData::apply(state_.clone(), false); }

namespace {
auto monotonic_deadline(Instant now, u64 seconds_left, u32 elapsed_ns) -> Option<Instant> {
    return now.checked_add(Duration::from_secs(seconds_left) -
                           Duration::from_nanos(u64(elapsed_ns.to_primitive())));
}

auto parse_url(ref<str> input) -> Option<lihttpto::Url> {
    if (input.len() > usize(16 * 1024) || input.contains("\0"_str))
        return None();
    auto url = lihttpto::Url::parse(input);
    if (url.is_err() || url->http_origin().is_none() || url->userinfo().is_some())
        return None();
    return Some(rstd::move(url).unwrap());
}

auto allowed_header(ref<str> name) -> bool {
    return name == "referer"_str || name == "user-agent"_str || name == "accept"_str ||
           name == "accept-language"_str || name == "origin"_str;
}

} // namespace

auto ImageHttpVersion::from_body(const Bytes &bytes, u64 received_at, u64 expires_at,
                                 Option<Instant> original_deadline, bool varies)
    -> Option<ImageHttpVersion> {
    const auto tick = Instant::now();
    const auto now = SystemTime::now().as_unix_time();
    if (now.seconds < i64() || bytes.is_empty())
        return None();
    const auto wall = u64(now.seconds.to_primitive());
    if (wall < received_at || wall >= expires_at)
        return None();
    auto deadline = monotonic_deadline(tick, expires_at - wall, now.nanoseconds);
    if (!deadline)
        return None();
    if (original_deadline && *original_deadline < *deadline)
        deadline = original_deadline;
    auto digest = licrypto::sha256_digest(bytes.as_slice());
    if (!digest)
        return None();
    auto version =
        ImageHttpVersion(rstd::move(digest).unwrap(), received_at, expires_at, *deadline, varies);
    if (!version.fresh())
        return None();
    return Some(rstd::move(version));
}

auto ImageHttpVersion::matches_body(const Bytes &bytes) const -> bool {
    auto digest = licrypto::sha256_digest(bytes.as_slice());
    return digest && *digest == entity_;
}

auto ImageHttpVersion::fresh() const -> bool {
    const auto now = SystemTime::now().as_unix_time().seconds;
    return now >= i64() && fresh_at(u64(now.to_primitive()), Instant::now());
}

auto image_http_url(ref<str> url) -> bool { return parse_url(url).is_some(); }

auto fetch_image_http(Arc<ncrequest::Session> session, String url,
                      Vec<ImageHttpHeader> headers, Arc<ncrequest::RequestControl> control,
                      ImageHttpOptions options) -> coro<Option<ImageHttpResponse>> {
    const auto encoded_limit = options.max_encoded_bytes;
    if (encoded_limit == usize() || headers.len() > usize(16) || control->is_canceled())
        co_return None();
    auto parsed = parse_url(url.as_str());
    if (!parsed)
        co_return None();
    ncrequest::Request request(rstd::move(parsed).unwrap());
    for (auto &header : headers) {
        header.name.as_mut_str().make_ascii_lowercase();
        const auto name = header.name.as_str();
        const auto value = header.value.as_str();
        if (!allowed_header(name) || value.len() > usize(8192) || request.header(name).is_some() ||
            request.try_set_header(name, value).is_err())
            co_return None();
    }

    lifetchto::http::RedirectPolicy redirect;
    redirect.max_hops = usize(3);
    redirect.allow_cross_origin = headers.is_empty();
    lifetchto::http::ExecutionPolicy policy;
    policy.redirect = Some(rstd::move(redirect));
    using lifetchto::http::CacheMode;
    using lifetchto::http::CacheProvider;
    const bool use_store = options.cache_mode == ImageHttpCacheMode::Default &&
                           session->cache_capabilities().provider == CacheProvider::Store;
    policy.cache = use_store                                            ? CacheMode::Default
                   : options.cache_mode == ImageHttpCacheMode::Disabled ? CacheMode::Disabled
                                                                        : CacheMode::Bypass;
    request.options().collect_bytes = Some(usize(encoded_limit));
    auto &execution = request.options().execution;
    execution.policy = Some(rstd::move(policy));
    execution.cookies = ncrequest::RequestCookies::Disabled();
    execution.cache_after_redirect = false;
    Option<lifetchto::http::CacheReceipt> receipt;
    if (use_store) {
        receipt = Some(lifetchto::http::CacheReceipt {});
        execution.cache_receipt = Some(receipt->clone());
    }

    auto pending = session->get(rstd::move(request), Some(control.clone()));
    if (pending.is_err())
        co_return None();
    auto response = co_await pending->response();
    if (response.is_err())
        co_return None();
    const auto arrived = Instant::now();
    const auto received = SystemTime::now().as_unix_time();
    auto &transfer = **response;
    const auto length = lihttpto::content_length(transfer.header());
    if (transfer.head().status.value() != u16(200) || control->is_canceled() || length.is_err() ||
        (length->is_some() && **length > u64(encoded_limit.to_primitive()))) {
        transfer.cancel();
        co_return None();
    }

    const auto cache = transfer.cache();
    const bool varies = transfer.header().contains("vary"_str);
    const bool redirected = transfer.execution().snapshot().redirects != usize();
    if (redirected)
        receipt = None();
    auto bytes = co_await transfer.bytes(encoded_limit, image_allocator(ImageMemoryKind::Encoded));
    if (bytes.is_err() || control->is_canceled())
        co_return None();
    Option<ImageHttpVersion> version;
    if (!redirected && received.seconds >= i64() && cache.fresh_until && *cache.fresh_until > received.seconds) {
        const auto remaining = u64((*cache.fresh_until - received.seconds).to_primitive());
        version = ImageHttpVersion::from_body(
            *bytes,
            u64(received.seconds.to_primitive()),
            u64(cache.fresh_until->to_primitive()),
            monotonic_deadline(arrived, remaining, received.nanoseconds),
            varies);
    }
    if (control->is_canceled())
        co_return None();
    if (version && !version->fresh())
        version = None();
    auto cache_receipt = receipt ? Some(ImageHttpCacheReceiptData::make(receipt.take().unwrap(), control.clone()))
                                 : None<ImageHttpCacheReceipt>();
    co_return Some(ImageHttpResponse { rstd::move(bytes).unwrap(), rstd::move(version), rstd::move(cache_receipt), cache.from_cache(), cache.validation == lifetchto::http::CacheValidation::Confirmed });
}
} // namespace vui
#endif
