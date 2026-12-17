export module vui.debug:auth;
import rstd;
import licrypto;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::debug::local {
using Secret = rstd::array<u8, 32>;
using rstd::bytes::Bytes;
using rstd::bytes::BytesMut;
using rstd::time::Duration;
using rstd::time::Instant;

auto handshake_timeout() -> Duration { return Duration::from_millis(u64(3000)); }

auto tcp_key(bool inspect, Option<ref<str>> token = {}) -> Result<Secret, String> {
    auto name = inspect ? "VUI_DEBUG_INSPECT_TOKEN"_str : "VUI_DEBUG_TOKEN"_str;
    Option<String> value;
    if (!token) {
        value = rstd::env::var(name).ok();
        if (!value)
            return Err(rstd::format("Missing {}", name));
        token = Some(value->as_str());
    }
    auto decoded = licrypto::Sha256Digest::parse_hex(*token);
    if (!decoded)
        return Err("Expected a 64-digit hexadecimal TCP key"_Str);
    Secret key {};
    for (usize i {}; i < usize(32); ++i)
        key[i] = decoded->as_bytes()[i];
    return Ok(key);
}

struct Credentials {
    Secret automation {};
    Option<Secret> inspector;
    bool tcp {}, write {};

    auto load_tcp(bool inspect, Option<ref<str>> token, Option<ref<str>> inspect_token) -> Result<empty, String> {
        auto key = tcp_key(false, token);
        if (!key)
            return Err(key.unwrap_err());
        automation = key.unwrap();
        if (inspect) {
            auto other = tcp_key(true, inspect_token);
            if (!other)
                return Err(other.unwrap_err());
            if (automation.as_slice() == other->as_slice())
                return Err("Expected distinct automation and inspection keys"_Str);
            inspector = Some(other.unwrap());
        }
        tcp = true;
        return Ok(empty {});
    }
};

// Authenticate both nonces, the direction and the permission on every TCP connection.
struct Challenge {
    Secret server {}, client {};

    auto mac(const Secret &key, bool response, bool inspect) const -> Option<licrypto::HmacSha256> {
        auto h = licrypto::HmacSha256::make(key.as_slice());
        if (!h || !h->update(response ? "vui/server/1"_bytes : "vui/client/1"_bytes) ||
            !h->update(inspect ? "/inspect"_bytes : "/connect"_bytes) ||
            !h->update(server.as_slice()) || !h->update(client.as_slice()))
            return None();
        return Some(h.unwrap());
    }

    auto sign(const Secret &key, bool response, bool inspect) const -> Option<Bytes> {
        auto h = mac(key, response, inspect);
        if (!h)
            return None();
        auto digest = rstd::move(*h).finalize();
        if (!digest)
            return None();
        return Some(Bytes::copy_from_slice(digest->as_bytes()));
    }

    auto verify(const Secret &key, bool response, bool inspect, slice<u8> tag) const -> bool {
        auto h = mac(key, response, inspect);
        return h && rstd::move(*h).verify(tag).unwrap_or(false);
    }
};
}
