module vui.host;
import :desktop;
import :platform.linux.notification;
import :platform.linux.portal_protocol;
import :platform.linux.portal_file;
import dbusto;
import rstd;
import vui;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::host::detail {
namespace {
namespace async = rstd::async;
using Error = DesktopPortalError;
using dbusto::Message;
using dbusto::PropertyMap;
using dbusto::Value;
constexpr auto desktop = "org.freedesktop.portal.Desktop"_str;
constexpr auto desktop_path = "/org/freedesktop/portal/desktop"_str;
constexpr auto notifications = "org.freedesktop.portal.Notification"_str;
constexpr auto reply_purpose = "im.reply-with-text"_str;

auto action_name(Serial id) -> String { return rstd::format("vui-{}", id); }
auto notification_name(Serial id) -> String { return rstd::format("vui_{}", id); }
auto supports_reply(const dbusto::Connection &bus) -> async::coro<DesktopResult> {
    auto query = dbusto::method_call(desktop, desktop_path, "org.freedesktop.DBus.Properties"_str, "Get"_str, dbusto::pack(String::make(notifications), "SupportedOptions"_Str));
    auto reply = co_await bus.call(rstd::move(query));
    if (!reply)
        co_return Err(portal::bus_error(reply.unwrap_err()));
    auto args = dbusto::unpack<Value>(reply->body);
    if (!args)
        co_return Err(Error::Failed);
    auto fields = dbusto::Codec<PropertyMap>::decode(args->get<0>());
    if (!fields)
        co_return Err(Error::Failed);
    auto entry = fields->get("button-purpose"_Str);
    if (!entry)
        co_return Err(Error::Unsupported);
    auto purposes = dbusto::Codec<Vec<String>>::decode(**entry);
    if (!purposes)
        co_return Err(Error::Failed);
    for (const auto &purpose : *purposes)
        if (purpose.as_str() == reply_purpose)
            co_return Ok(empty {});
    co_return Err(Error::Unsupported);
}

auto add_call(const dbusto::Connection &bus, DesktopNotification &notice, Serial id, Serial generation)
    -> async::coro<Result<Message, Error>> {
    bool reply {};
    for (const auto &button : notice.buttons)
        reply |= button.reply;
    bool version_two {};
    if (reply || !notice.icon_bytes.is_empty()) {
        auto result = co_await bus.call(portal::version_call(notifications));
        if (!result)
            co_return Err(portal::bus_error(result.unwrap_err()));
        auto version = portal::version_reply(*result);
        if (!version)
            co_return Err(version.unwrap_err());
        version_two = *version >= u32(2);
    }

    PropertyMap fields;
    fields.insert("title"_Str, Value::Text(rstd::move(notice.title)));
    fields.insert("body"_Str, Value::Text(rstd::move(notice.body)));
    if (reply) {
        if (!version_two)
            co_return Err(Error::Unsupported);
        auto supported = co_await supports_reply(bus);
        if (!supported)
            co_return Err(supported.unwrap_err());
        fields.insert("category"_Str, Value::Text("im.received"_Str));
    }
    using Icon = rstd::tuple<String, Value>;
    if (!notice.icon_name.is_empty()) {
        Vec<String> names;
        names.push(rstd::move(notice.icon_name));
        fields.insert("icon"_Str, dbusto::Codec<Icon>::encode(Icon { "themed"_Str, dbusto::Codec<Vec<String>>::encode(rstd::move(names)) }));
    } else if (!notice.icon_bytes.is_empty()) {
        if (version_two) {
            if (!bus.supports_unix_fd())
                co_return Err(Error::Unsupported);
            auto file = portal::sealed_file("vui-icon", notice.icon_bytes.as_slice());
            if (!file)
                co_return Err(file.unwrap_err());
            fields.insert("icon"_Str, dbusto::Codec<Icon>::encode(Icon { "file-descriptor"_Str, Value::FileDescriptor(rstd::move(*file)) }));
        } else {
            fields.insert("icon"_Str, dbusto::Codec<Icon>::encode(Icon { "bytes"_Str, Value::Octets(dbusto::Bytes::copy_from_slice(notice.icon_bytes.as_slice())) }));
        }
    }
    // The target identifies the exact revision even if a notification ID is reused.
    if (notice.default_action) {
        fields.insert("default-action"_Str, Value::Text(action_name(notice.default_action)));
        fields.insert("default-action-target"_Str, Value::UInt64(u64(generation)));
    }
    if (!notice.buttons.is_empty()) {
        Vec<PropertyMap> buttons;
        for (auto &button : notice.buttons) {
            PropertyMap props;
            props.insert("label"_Str, Value::Text(rstd::move(button.label)));
            props.insert("action"_Str, Value::Text(action_name(button.id)));
            props.insert("target"_Str, Value::UInt64(u64(generation)));
            if (button.reply)
                props.insert("purpose"_Str, Value::Text(String::make(reply_purpose)));
            buttons.push(rstd::move(props));
        }
        fields.insert("buttons"_Str, dbusto::Codec<Vec<PropertyMap>>::encode(rstd::move(buttons)));
    }
    co_return Ok(dbusto::method_call(desktop, desktop_path, notifications, "AddNotification"_str, dbusto::pack(notification_name(id), rstd::move(fields))));
}
}

auto LinuxNotifications::validate(const DesktopNotification &notice) -> DesktopResult {
    if ((!notice.icon_name.is_empty() && !notice.icon_bytes.is_empty()) ||
        contains_nul(notice.icon_name.as_str().as_bytes()) || notice.buttons.len() > usize(16))
        return Err(Error::InvalidArgument);
    bool reply {};
    for (usize i; i < notice.buttons.len(); ++i) {
        const auto &button = notice.buttons[i];
        if (!button.id || button.id == notice.default_action || !valid_label(button.label) || (reply && button.reply))
            return Err(Error::InvalidArgument);
        for (usize j; j < i; ++j)
            if (button.id == notice.buttons[j].id)
                return Err(Error::InvalidArgument);
        reply |= button.reply;
    }
    return Ok(empty {});
}

auto LinuxNotifications::send(const dbusto::Connection &bus, NotificationCommand &command)
    -> async::coro<DesktopResult> {
    const auto id = command.id;
    Visible next { id, 0, String::make(), {} };
    Message call;
    if (command.notification) {
        auto &notice = *command.notification;
        if (notice.default_action)
            next.actions.push({ notice.default_action, false });
        for (const auto &button : notice.buttons)
            next.actions.push({ button.id, button.reply });
        if (!next.actions.is_empty()) {
            // ActionInvoked can be broadcast and carries no application or window identity.
            array<u8, 8> nonce {};
            if (!rstd::random::fill_secure(nonce.as_mut_slice()))
                co_return Err(Error::Failed);
            next.generation = u64::from_ne_bytes(nonce).to_primitive();
        }
        if (!next.actions.is_empty() && visible_.len() >= usize(256)) {
            bool replacing {};
            for (const auto &item : visible_)
                replacing |= item.id == id;
            if (!replacing)
                co_return Err(Error::Busy);
        }
        auto request = co_await add_call(bus, notice, id, next.generation);
        if (!request)
            co_return Err(request.unwrap_err());
        call = rstd::move(*request);
    } else {
        call = dbusto::method_call(desktop, desktop_path, notifications, "RemoveNotification"_str, dbusto::pack(notification_name(id)));
    }
    auto sent = co_await bus.call(rstd::move(call));
    if (!sent)
        co_return Err(portal::bus_error(sent.unwrap_err()));
    if (!sent->sender.as_str().starts_with(":"_str) || !sent->body.is_empty())
        co_return Err(Error::Failed);
    visible_.retain([id](const Visible &item) {
        return item.id != id;
    });
    if (!next.actions.is_empty()) {
        next.owner = rstd::move(sent->sender);
        visible_.push(rstd::move(next));
    }
    co_return Ok(empty {});
}

auto LinuxNotifications::receive(const Message &signal) const -> Option<DesktopEvent> {
    if (signal.type != dbusto::MessageType::Signal || signal.path.as_str() != desktop_path ||
        signal.interface.as_str() != notifications || signal.member.as_str() != "ActionInvoked"_str)
        return None();
    auto data = dbusto::unpack<String, String, Vec<Value>>(signal.body);
    if (!data)
        return None();
    const auto &params = data->get<2>();
    if (params.is_empty() || params.len() > usize(3) || !params[usize(0)].is_UInt64())
        return None();
    const auto generation = params[usize(0)].as_UInt64().value.to_primitive();
    for (const auto &notice : visible_) {
        if (notice.owner != signal.sender || notice.generation != generation || notification_name(notice.id) != data->get<0>())
            continue;
        for (const auto &action : notice.actions) {
            if (action_name(action.id) != data->get<1>())
                continue;
            String activation = String::make();
            Option<String> text;
            if (params.len() >= usize(2)) {
                auto fields = dbusto::Codec<PropertyMap>::decode(params[usize(1)]);
                if (!fields)
                    return None();
                if (auto token = fields->get("activation-token"_Str); token && (**token).is_Text())
                    activation = (**token).as_Text().value.clone();
            }
            if (params.len() == usize(3)) {
                if (!action.reply || !params[usize(2)].is_Text())
                    return None();
                text = Some(params[usize(2)].as_Text().value.clone());
            }
            return Some(DesktopEvent::NotificationAction(notice.id, action.id, rstd::move(text), rstd::move(activation)));
        }
    }
    return None();
}

void LinuxNotifications::disconnect(Vec<DesktopEvent> &events, DesktopPortalError error) {
    for (auto &notice : visible_)
        events.push(DesktopEvent::Service(DesktopService::Notification, notice.id, Err(error)));
    visible_.clear();
}
}
