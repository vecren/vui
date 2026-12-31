module vui.host;
import :desktop;
import :platform.linux.portal_task;
import :platform.linux.portal_sessions;
import dbusto;
import rstd;
import vui;

using namespace rstd::prelude;
using namespace rstd::literals;
using dbusto::ObjectPath;
using dbusto::PropertyMap;
using dbusto::Value;

namespace vui::host::detail::portal {
namespace {
constexpr auto screen_interface = "org.freedesktop.portal.ScreenCast"_str;
constexpr auto location_interface = "org.freedesktop.portal.Location"_str;

auto valid_session(ref<str> path) -> bool {
    return path.starts_with("/org/freedesktop/portal/desktop/session/"_str) && dbusto::valid_path(path);
}

auto location_fix(const PropertyMap &data) -> Option<LocationFix> {
    auto number = [&](ref<str> name) -> Option<double> {
        auto entry = data.get(String::make(name));
        if (!entry || !(*entry)->is_Floating())
            return None();
        auto value = (*entry)->as_Floating().value;
        if (!__builtin_isfinite(value))
            return None();
        return Some(value);
    };
    auto latitude = number("Latitude"_str), longitude = number("Longitude"_str);
    if (!latitude || !longitude || *latitude < -90 || *latitude > 90 || *longitude < -180 || *longitude > 180)
        return None();
    LocationFix fix { .latitude = *latitude, .longitude = *longitude };
    fix.accuracy = number("Accuracy"_str);
    fix.altitude = number("Altitude"_str);
    fix.speed = number("Speed"_str);
    fix.heading = number("Heading"_str);
    // GeoClue uses sentinel values for measurements it cannot provide.
    if (fix.altitude && *fix.altitude == -__DBL_MAX__)
        fix.altitude = None();
    if (fix.speed && *fix.speed < 0)
        fix.speed = None();
    if (fix.heading && *fix.heading < 0)
        fix.heading = None();
    if (auto value = data.get("Timestamp"_Str)) {
        auto time = dbusto::Codec<rstd::tuple<u64, u64>>::decode(**value);
        if (!time)
            return None();
        const auto seconds = time->get<0>().to_primitive(), micros = time->get<1>().to_primitive();
        if (micros >= 1'000'000 || seconds > (~Serial {} - micros) / 1'000'000)
            return None();
        fix.timestamp_us = Some(Serial(seconds * 1'000'000 + micros));
    }
    return Some(fix);
}

auto watch_session(Context &ctx, const String &path, bool positions) -> rstd::async::coro<DesktopResult> {
    for (;;) {
        auto signal = co_await ctx.next_signal();
        if (!signal)
            co_return Err(signal.unwrap_err());
        if (signal->type != dbusto::MessageType::Signal)
            continue;
        if (signal->interface.as_str() == "org.freedesktop.portal.Session"_str &&
            signal->member.as_str() == "Closed"_str && signal->path == path)
            co_return Ok(empty {});
        if (!positions || signal->interface.as_str() != location_interface ||
            signal->member.as_str() != "LocationUpdated"_str || signal->path.as_str() != "/org/freedesktop/portal/desktop"_str)
            continue;
        auto update = dbusto::unpack<ObjectPath, PropertyMap>(signal->body);
        if (!update || update->get<0>().text != path)
            continue;
        auto fix = location_fix(update->get<1>());
        if (!fix)
            co_return Err(DesktopPortalError::Failed);
        ctx.publish(PortalUpdate::Location(*fix));
    }
}

auto start_session(Context &ctx, ref<str> interface, const String &path) -> dbusto::Message {
    PropertyMap options;
    options.insert("handle_token"_Str, Value::Text(ctx.token()));
    return method(interface, "Start"_str, dbusto::pack(ObjectPath { path.clone() }, ctx.parent.clone(), rstd::move(options)));
}

auto screen_streams(const PropertyMap &data, bool multiple) -> Option<Vec<ScreenCastStream>> {
    auto value = data.get("streams"_Str);
    if (!value)
        return None();
    using Streams = Vec<rstd::tuple<u32, PropertyMap>>;
    auto streams = dbusto::Codec<Streams>::decode(**value);
    if (!streams || streams->is_empty() || (!multiple && streams->len() != usize(1)))
        return None();
    Vec<ScreenCastStream> result;
    for (const auto &stream : *streams) {
        ScreenCastStream info { .node = stream.get<0>().to_primitive() };
        const auto &properties = stream.get<1>();
        if (auto serial = properties.get("pipewire-serial"_Str)) {
            if (!(*serial)->is_UInt64())
                return None();
            info.pipewire_serial = Some(Serial((*serial)->as_UInt64().value.to_primitive()));
        }
        if (auto type = properties.get("source_type"_Str)) {
            if (!(*type)->is_UInt32())
                return None();
            info.source_type = (*type)->as_UInt32().value.to_primitive();
        }
        if (auto size = properties.get("size"_Str)) {
            auto pair = dbusto::Codec<rstd::tuple<i32, i32>>::decode(**size);
            if (!pair)
                return None();
            info.size = Some(Size { Scalar(pair->get<0>().to_primitive()), Scalar(pair->get<1>().to_primitive()) });
        }
        result.push(rstd::move(info));
    }
    return Some(rstd::move(result));
}
} // namespace

auto screen_cast(Context &ctx, const ScreenCastOptions &options) -> rstd::async::coro<DesktopResult> {
    if (!ctx.supports_unix_fd())
        co_return Err(DesktopPortalError::Unsupported);
    PropertyMap create;
    create.insert("session_handle_token"_Str, Value::Text(ctx.token()));
    create.insert("handle_token"_Str, Value::Text(ctx.token()));
    auto session = co_await ctx.request(method(screen_interface, "CreateSession"_str, dbusto::pack(rstd::move(create))));
    if (!session)
        co_return Err(session.unwrap_err());
    // ScreenCast returns a string here, unlike Location's object path.
    auto handle = session->get("session_handle"_Str);
    if (!handle || !(*handle)->is_Text() || !valid_session((*handle)->as_Text().value.as_str()))
        co_return Err(DesktopPortalError::Failed);
    const auto &path = (*handle)->as_Text().value;
    ctx.set_session(path.clone());
    PropertyMap select;
    select.insert("handle_token"_Str, Value::Text(ctx.token()));
    select.insert("types"_Str, Value::UInt32(u32(options.types)));
    select.insert("multiple"_Str, Value::Boolean(options.multiple));
    auto selected = co_await ctx.request(method(screen_interface, "SelectSources"_str, dbusto::pack(ObjectPath { path.clone() }, rstd::move(select))));
    if (!selected)
        co_return Err(selected.unwrap_err());
    auto started = co_await ctx.request(start_session(ctx, screen_interface, path));
    if (!started)
        co_return Err(started.unwrap_err());
    auto streams = screen_streams(*started, options.multiple);
    if (!streams)
        co_return Err(DesktopPortalError::Failed);
    {
        auto reply = co_await ctx.call(method(screen_interface, "OpenPipeWireRemote"_str, dbusto::pack(ObjectPath { path.clone() }, PropertyMap {})));
        if (!reply)
            co_return Err(reply.unwrap_err());
        auto remote = dbusto::unpack<dbusto::UnixFd>(reply->body);
        if (!remote || !remote->get<0>().is_open())
            co_return Err(DesktopPortalError::Failed);
        auto fd = remote->get<0>().as_fd().try_clone_to_owned();
        if (!fd)
            co_return Err(DesktopPortalError::Failed);
        ctx.publish(PortalUpdate::ScreenCast(rstd::move(*streams), rstd::sync::Arc<rstd::os::fd::OwnedFd>::make(rstd::move(*fd))));
    }
    co_return co_await watch_session(ctx, path, false);
}

auto location(Context &ctx, const LocationOptions &options) -> rstd::async::coro<DesktopResult> {
    PropertyMap create;
    create.insert("session_handle_token"_Str, Value::Text(ctx.token()));
    create.insert("accuracy"_Str, Value::UInt32(u32(options.accuracy)));
    create.insert("distance-threshold"_Str, Value::UInt32(u32(options.distance)));
    create.insert("time-threshold"_Str, Value::UInt32(u32(options.seconds)));
    auto session = co_await ctx.call(method(location_interface, "CreateSession"_str, dbusto::pack(rstd::move(create))));
    if (!session)
        co_return Err(session.unwrap_err());
    auto handle = dbusto::unpack<ObjectPath>(session->body);
    if (!handle || !valid_session(handle->get<0>().text.as_str()))
        co_return Err(DesktopPortalError::Failed);
    const auto &path = handle->get<0>().text;
    ctx.set_session(path.clone());
    auto started = co_await ctx.request(start_session(ctx, location_interface, path));
    if (!started)
        co_return Err(started.unwrap_err());
    ctx.publish(PortalUpdate::LocationStarted());
    co_return co_await watch_session(ctx, path, true);
}
} // namespace vui::host::detail::portal
