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
constexpr u64 maximum_age { 86400 };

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

auto public_url(const lihttpto::Url &url) -> bool {
    return url.query().is_none() && url.fragment().is_none();
}

auto allowed_header(ref<str> name) -> bool {
    return name == "referer"_str || name == "user-agent"_str || name == "accept"_str ||
           name == "accept-language"_str || name == "origin"_str;
}

auto unambiguous_age(const lihttpto::Headers &headers) -> bool {
    auto age = headers.get_unique_text("age"_str);
    return age && (!*age || lihttpto::delta_seconds((**age).trim_ascii()).is_some());
}

auto public_headers(const lihttpto::Headers &headers, ref<str> private_response_header) -> bool {
    return !headers.contains("vary"_str) && !headers.contains("set-cookie"_str) &&
           !headers.contains("content-range"_str) &&
           (private_response_header.is_empty() || !headers.contains(private_response_header)) &&
           unambiguous_age(headers);
}

auto public_freshness(const lihttpto::Headers &headers, const lihttpto::CachePolicy &policy,
                      i64 received, Duration transfer, ref<str> private_response_header) -> u64 {
    if (policy.request_time < i64() || received < policy.request_time ||
        !public_headers(headers, private_response_header))
        return u64();
    if (policy.fields.control.private_response || policy.fields.control.must_revalidate ||
        (headers.contains("date"_str) && !policy.fields.date) || !policy.fresh(received, {}))
        return u64();
    const auto elapsed = i64(transfer.as_secs().to_primitive());
    const auto age = rstd::cmp::max(policy.age(received), policy.fields.age + elapsed);
    if (age >= policy.lifetime())
        return u64();
    return u64(
        rstd::cmp::min(i64(maximum_age.to_primitive()), policy.lifetime() - age).to_primitive());
}

struct PublicImageCache {
    String private_response_header;

    bool admit(const lifetchto::http::CacheAdmissionContext &context) const {
        if (context.wire_response && context.wire_response != &context.response) {
            const auto &wire = context.wire_response->headers;
            const auto wire_control = lihttpto::CacheControl::parse(wire);
            if (!public_headers(wire, private_response_header.as_str()) || wire_control.private_response ||
                wire_control.must_revalidate || wire_control.no_store)
                return false;
        }
        const auto &headers = context.response.headers;
        const auto &policy = context.policy;
        const auto &control = policy.fields.control;
        return context.response.status.value() == u16(200) && public_url(context.request.url) &&
               public_headers(headers, private_response_header.as_str()) &&
               !control.private_response && !control.must_revalidate && !control.no_store &&
               (!headers.contains("date"_str) || policy.fields.date) &&
               (policy.lifetime() > i64() || policy.fields.etag || policy.fields.last_modified);
    }
};
} // namespace
} // namespace vui

namespace rstd {
template <>
struct Impl<lifetchto::http::CacheAdmission, vui::PublicImageCache> : ImplBase<vui::PublicImageCache> {
    bool admit(const lifetchto::http::CacheAdmissionContext &context) const { return self().admit(context); }
};
} // namespace rstd

namespace vui {
auto ImageHttpVersion::from_body(const Bytes &bytes, u64 received_at, u64 expires_at,
                                 Option<Instant> original_deadline)
    -> Option<ImageHttpVersion> {
    const auto tick = Instant::now();
    const auto now = SystemTime::now().as_unix_time();
    if (now.seconds < i64() || bytes.is_empty())
        return None();
    const auto wall = u64(now.seconds.to_primitive());
    if (wall < received_at || wall >= expires_at || expires_at - received_at > maximum_age)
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
        ImageHttpVersion(rstd::move(digest).unwrap(), received_at, expires_at, *deadline);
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

auto image_http_public_cacheable(ref<str> url, slice<ImageHttpHeader> headers) -> bool {
    if (!headers.is_empty())
        return false;
    auto parsed = parse_url(url);
    return parsed.is_some() && public_url(*parsed);
}

auto fetch_image_http(Arc<ncrequest::Session> session, String url,
                      Vec<ImageHttpHeader> headers, Arc<ncrequest::RequestControl> control,
                      ImageHttpOptions options) -> coro<Option<ImageHttpResponse>> {
    const auto encoded_limit = options.max_encoded_bytes;
    if (encoded_limit == usize() || headers.len() > usize(16) || control->is_canceled())
        co_return None();
    auto parsed = parse_url(url.as_str());
    if (!parsed)
        co_return None();
    const bool may_cache = headers.is_empty() && public_url(*parsed);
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
    const bool use_store = may_cache && options.cache_mode == ImageHttpCacheMode::Default &&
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
        execution.cache_admission = Some(Arc<rstd::dyn<lifetchto::http::CacheAdmission>>::make_in(
            image_allocator(ImageMemoryKind::Control),
            PublicImageCache { options.private_response_header.clone() }));
    }

    const auto started = Instant::now();
    const auto requested = SystemTime::now().as_unix_time().seconds;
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
    u64 freshness {};
    // Redirect cache directives are not represented by the final response.
    if (may_cache && transfer.execution().snapshot().redirects == usize()) {
        const auto &fields = transfer.header();
        if (use_store) {
            if (received.seconds >= i64() && cache.fresh_until && *cache.fresh_until > received.seconds)
                freshness = u64(rstd::cmp::min(i64(maximum_age.to_primitive()),
                                               *cache.fresh_until - received.seconds)
                                    .to_primitive());
        } else {
            const auto version_policy = lihttpto::CachePolicy::make(fields, requested, received.seconds);
            freshness = public_freshness(fields, version_policy, received.seconds, arrived - started, options.private_response_header.as_str());
        }
    } else {
        receipt = None();
    }
    auto bytes = co_await transfer.bytes(encoded_limit, image_allocator(ImageMemoryKind::Encoded));
    if (bytes.is_err() || control->is_canceled())
        co_return None();
    Option<ImageHttpVersion> version;
    if (freshness != u64()) {
        const auto issued = u64(received.seconds.to_primitive());
        version = ImageHttpVersion::from_body(
            *bytes,
            issued,
            issued + freshness,
            monotonic_deadline(arrived, freshness, received.nanoseconds));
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
