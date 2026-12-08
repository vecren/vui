module vui.host;
import :platform.linux.portal_protocol;
import :desktop;
import dbusto;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::host::detail::portal {
namespace {
constexpr auto desktop = "org.freedesktop.portal.Desktop"_str;
constexpr auto desktop_path = "/org/freedesktop/portal/desktop"_str;
constexpr auto bus_daemon = "org.freedesktop.DBus"_str;
constexpr auto bus_daemon_path = "/org/freedesktop/DBus"_str;
constexpr auto settings = "org.freedesktop.portal.Settings"_str;
constexpr auto appearance = "org.freedesktop.appearance"_str;
constexpr auto color_scheme = "color-scheme"_str;
constexpr auto request = "org.freedesktop.portal.Request"_str;
constexpr auto requests_path = "/org/freedesktop/portal/desktop/request/"_str;
using dbusto::MessageType;
using dbusto::PropertyMap;
using dbusto::Value;

auto contains_nul(slice<u8> bytes) -> bool {
    for (auto byte : bytes)
        if (byte == u8())
            return true;
    return false;
}

auto receives(const dbusto::Message &message, ref<str> interface, ref<str> member) -> bool {
    return message.type == MessageType::Signal && message.interface.as_str() == interface &&
           message.member.as_str() == member;
}

auto request_path_valid(ref<str> path) -> bool {
    return path.starts_with(requests_path) && dbusto::valid_path(path);
}

auto scheme(const Value &value) -> Option<DesktopColorScheme> {
    if (!value.is_UInt32())
        return None();
    switch (value.as_UInt32().value.to_primitive()) {
    case 1:
        return Some(DesktopColorScheme::Dark);
    case 2:
        return Some(DesktopColorScheme::Light);
    default:
        return Some(DesktopColorScheme::NoPreference);
    }
}

void add_option(PropertyMap &map, ref<str> key, Value value) {
    map.insert(String::make(key), rstd::move(value));
}

auto file_filters(slice<FileChooserFilter> filters) -> Result<Value, DesktopPortalError> {
    using Pattern = rstd::tuple<u32, String>;
    using Filter = rstd::tuple<String, Vec<Pattern>>;
    auto encoded = Vec<Filter>::make();
    for (const auto &filter : filters) {
        if (contains_nul(filter.label.as_str().as_bytes()))
            return Err(DesktopPortalError::InvalidArgument);
        auto patterns = Vec<Pattern>::make();
        for (const auto &pattern : filter.patterns) {
            if (contains_nul(pattern.pattern.as_str().as_bytes()) ||
                (pattern.kind != FileChooserFilterKind::Glob && pattern.kind != FileChooserFilterKind::MimeType))
                return Err(DesktopPortalError::InvalidArgument);
            patterns.push(Pattern { u32(pattern.kind == FileChooserFilterKind::MimeType), pattern.pattern.clone() });
        }
        encoded.push(Filter { filter.label.clone(), rstd::move(patterns) });
    }
    return Ok(dbusto::Codec<Vec<Filter>>::encode(rstd::move(encoded)));
}

auto uri_has_scheme(ref<str> text) -> bool {
    const auto bytes = text.as_bytes();
    bool colon {};
    for (usize i; i < bytes.len(); ++i) {
        const auto byte = bytes[i].to_primitive();
        if (byte <= ' ' || byte == 127)
            return false;
        if (colon)
            continue;
        const bool letter = (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z');
        if (letter)
            continue;
        if (i == usize())
            return false;
        if (byte == ':')
            colon = true;
        else if ((byte < '0' || byte > '9') && byte != '+' && byte != '-' && byte != '.')
            return false;
    }
    return colon;
}

auto local_uri(ref<str> text) -> bool {
    const auto bytes = text.as_bytes();
    return bytes.len() >= usize(5) &&
           (bytes[usize(0)] == u8('f') || bytes[usize(0)] == u8('F')) &&
           (bytes[usize(1)] == u8('i') || bytes[usize(1)] == u8('I')) &&
           (bytes[usize(2)] == u8('l') || bytes[usize(2)] == u8('L')) &&
           (bytes[usize(3)] == u8('e') || bytes[usize(3)] == u8('E')) && bytes[usize(4)] == u8(':');
}

auto response(const dbusto::Message &message) -> Result<PropertyMap, DesktopPortalError> {
    if (!is_response(message))
        return Err(DesktopPortalError::Failed);
    auto payload = dbusto::unpack<u32, PropertyMap>(message.body);
    if (payload.is_err())
        return Err(DesktopPortalError::Failed);
    const auto code = payload->get<0>().to_primitive();
    if (code == 1)
        return Err(DesktopPortalError::Cancelled);
    if (code != 0)
        return Err(DesktopPortalError::Failed);
    return Ok(rstd::move(payload->get<1>()));
}
} // namespace

auto bus_error(const dbusto::Error &error) -> DesktopPortalError {
    if (error.is_Busy())
        return DesktopPortalError::Busy;
    if (error.is_Unsupported())
        return DesktopPortalError::Unsupported;
    if (error.is_Closed() || error.is_Io() || error.is_Authentication())
        return DesktopPortalError::Unavailable;
    if (error.is_Remote()) {
        const auto name = error.as_Remote().name.as_str();
        if (name == "org.freedesktop.DBus.Error.ServiceUnknown"_str ||
            name == "org.freedesktop.DBus.Error.NameHasNoOwner"_str)
            return DesktopPortalError::Unavailable;
        if (name == "org.freedesktop.DBus.Error.UnknownMethod"_str ||
            name == "org.freedesktop.DBus.Error.UnknownInterface"_str ||
            name == "org.freedesktop.DBus.Error.UnknownProperty"_str ||
            name == "org.freedesktop.portal.Error.NotSupported"_str)
            return DesktopPortalError::Unsupported;
        if (name == "org.freedesktop.DBus.Error.InvalidArgs"_str ||
            name == "org.freedesktop.portal.Error.InvalidArgument"_str)
            return DesktopPortalError::InvalidArgument;
        if (name == "org.freedesktop.portal.Error.Cancelled"_str)
            return DesktopPortalError::Cancelled;
    }
    return DesktopPortalError::Failed;
}

auto appearance_call() -> dbusto::Message {
    auto namespaces = Vec<String>::make();
    namespaces.push(String::make(appearance));
    return dbusto::method_call(desktop, desktop_path, settings, "ReadAll"_str, dbusto::pack(rstd::move(namespaces)));
}

auto appearance_reply(const dbusto::Message &message) -> Result<DesktopColorScheme, DesktopPortalError> {
    using Namespaces = rstd::collections::BTreeMap<String, PropertyMap>;
    auto payload = dbusto::unpack<Namespaces>(message.body);
    if (message.type != MessageType::MethodReturn || payload.is_err())
        return Err(DesktopPortalError::Failed);
    const auto values = payload->get<0>().get(String::make(appearance));
    if (!values)
        return Ok(DesktopColorScheme::NoPreference);
    const auto value = (*values)->get(String::make(color_scheme));
    if (!value)
        return Ok(DesktopColorScheme::NoPreference);
    const auto decoded = scheme(**value);
    if (!decoded)
        return Err(DesktopPortalError::Failed);
    return Ok(*decoded);
}

auto appearance_changed(const dbusto::Message &message) -> Option<DesktopColorScheme> {
    if (!receives(message, settings, "SettingChanged"_str) || message.path.as_str() != desktop_path ||
        message.body.len() != usize(3))
        return None();
    const auto &domain = message.body[usize(0)];
    const auto &key = message.body[usize(1)];
    const auto &value = message.body[usize(2)];
    if (!domain.is_Text() || domain.as_Text().value.as_str() != appearance ||
        !key.is_Text() || key.as_Text().value.as_str() != color_scheme || !value.is_Variant())
        return None();
    return scheme(*value.as_Variant().value);
}

auto appearance_match() -> ref<str> {
    return "type='signal',sender='org.freedesktop.portal.Desktop',interface='org.freedesktop.portal.Settings',"
           "member='SettingChanged',path='/org/freedesktop/portal/desktop',arg0='org.freedesktop.appearance',"
           "arg1='color-scheme'"_str;
}

auto response_match() -> ref<str> {
    return "type='signal',sender='org.freedesktop.portal.Desktop',interface='org.freedesktop.portal.Request',"
           "member='Response',path_namespace='/org/freedesktop/portal/desktop/request'"_str;
}

auto owner_loss_match() -> ref<str> {
    return "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',"
           "member='NameOwnerChanged',path='/org/freedesktop/DBus',arg0='org.freedesktop.portal.Desktop'"_str;
}

auto desktop_owner_lost(const dbusto::Message &message) -> bool {
    if (!receives(message, bus_daemon, "NameOwnerChanged"_str) || message.sender.as_str() != bus_daemon ||
        message.path.as_str() != bus_daemon_path || message.body.len() != usize(3))
        return false;
    const auto &name = message.body[usize(0)];
    const auto &previous = message.body[usize(1)];
    const auto &next = message.body[usize(2)];
    return name.is_Text() && name.as_Text().value.as_str() == desktop && previous.is_Text() &&
           !previous.as_Text().value.is_empty() && next.is_Text() &&
           previous.as_Text().value != next.as_Text().value;
}

auto version_call(ref<str> interface) -> dbusto::Message {
    return dbusto::method_call(desktop, desktop_path, "org.freedesktop.DBus.Properties"_str, "Get"_str, dbusto::pack(String::make(interface), String::make("version"_str)));
}

auto version_reply(const dbusto::Message &message) -> Result<u32, DesktopPortalError> {
    if (message.type != MessageType::MethodReturn || message.body.len() != usize(1))
        return Err(DesktopPortalError::Failed);
    const auto &value = message.body[usize()];
    if (!value.is_Variant() || !value.as_Variant().value->is_UInt32())
        return Err(DesktopPortalError::Failed);
    return Ok(value.as_Variant().value->as_UInt32().value);
}

auto request_path(ref<str> unique_name, ref<str> token) -> String {
    auto path = String::make(requests_path);
    const auto bytes = unique_name.as_bytes();
    for (usize i(unique_name.starts_with(":"_str) ? 1 : 0); i < bytes.len(); ++i) {
        const auto byte = bytes[i].to_primitive();
        path.push(char32_t(byte == '.' ? '_' : byte));
    }
    path.push('/');
    path.push_str(token);
    return path;
}

auto request_close(ref<str> path) -> dbusto::Message {
    return dbusto::method_call(desktop, path, request, "Close"_str);
}

auto file_chooser_call(ref<str> parent, ref<str> token, const FileChooserOptions &options)
    -> Result<dbusto::Message, DesktopPortalError> {
    const auto mode = options.mode;
    if ((mode != FileChooserMode::Open && mode != FileChooserMode::Save && mode != FileChooserMode::Directory) ||
        (mode == FileChooserMode::Save && options.multiple) ||
        (mode != FileChooserMode::Save && !options.current_name.is_empty()) ||
        contains_nul(options.title.as_str().as_bytes()) || contains_nul(options.accept_label.as_str().as_bytes()) ||
        contains_nul(options.current_name.as_str().as_bytes()) || contains_nul(options.current_folder.as_slice()))
        return Err(DesktopPortalError::InvalidArgument);

    auto args = PropertyMap::make();
    add_option(args, "handle_token"_str, Value::Text(String::make(token)));
    if (options.multiple)
        add_option(args, "multiple"_str, Value::Boolean(true));
    if (mode == FileChooserMode::Directory)
        add_option(args, "directory"_str, Value::Boolean(true));
    if (!options.accept_label.is_empty())
        add_option(args, "accept_label"_str, Value::Text(options.accept_label.clone()));
    if (!options.current_name.is_empty())
        add_option(args, "current_name"_str, Value::Text(options.current_name.clone()));
    if (!options.current_folder.is_empty()) {
        auto folder = Vec<u8>::make();
        folder.extend_from_slice(options.current_folder.as_slice());
        folder.push(u8());
        add_option(args, "current_folder"_str, Value::Octets(dbusto::Bytes::copy_from_slice(folder.as_slice())));
    }
    if (!options.filters.is_empty()) {
        auto encoded = file_filters(options.filters.as_slice());
        if (encoded.is_err())
            return Err(encoded.unwrap_err());
        add_option(args, "filters"_str, rstd::move(encoded).unwrap());
    }
    return Ok(dbusto::method_call(desktop, desktop_path, "org.freedesktop.portal.FileChooser"_str, mode == FileChooserMode::Save ? "SaveFile"_str : "OpenFile"_str, dbusto::pack(String::make(parent), options.title.clone(), rstd::move(args))));
}

auto open_uri_call(ref<str> parent, ref<str> token, const OpenUriOptions &options)
    -> Result<dbusto::Message, DesktopPortalError> {
    if (!uri_has_scheme(options.uri.as_str()))
        return Err(DesktopPortalError::InvalidArgument);
    if (local_uri(options.uri.as_str()))
        return Err(DesktopPortalError::Unsupported);
    auto args = PropertyMap::make();
    add_option(args, "handle_token"_str, Value::Text(String::make(token)));
    if (options.ask)
        add_option(args, "ask"_str, Value::Boolean(true));
    return Ok(dbusto::method_call(desktop, desktop_path, "org.freedesktop.portal.OpenURI"_str, "OpenURI"_str, dbusto::pack(String::make(parent), options.uri.clone(), rstd::move(args))));
}

auto request_handle(const dbusto::Message &message) -> Result<String, DesktopPortalError> {
    if (message.type != MessageType::MethodReturn || message.body.len() != usize(1))
        return Err(DesktopPortalError::Failed);
    const auto &handle = message.body[usize()];
    if (!handle.is_Path() || !request_path_valid(handle.as_Path().value.as_str()))
        return Err(DesktopPortalError::Failed);
    return Ok(handle.as_Path().value.clone());
}

auto is_response(const dbusto::Message &message) -> bool {
    return receives(message, request, "Response"_str) && request_path_valid(message.path.as_str());
}

auto file_chooser_result(const dbusto::Message &message) -> Result<Vec<String>, DesktopPortalError> {
    auto values = response(message);
    if (values.is_err())
        return Err(values.unwrap_err());
    const auto entry = values->get(String::make("uris"_str));
    if (!entry)
        return Err(DesktopPortalError::Failed);
    auto uris = dbusto::Codec<Vec<String>>::decode(**entry);
    if (uris.is_err() || uris->is_empty())
        return Err(DesktopPortalError::Failed);
    for (const auto &uri : *uris)
        if (!uri.as_str().starts_with("file://"_str))
            return Err(DesktopPortalError::Failed);
    return Ok(rstd::move(uris).unwrap());
}

auto open_uri_result(const dbusto::Message &message) -> Result<empty, DesktopPortalError> {
    auto values = response(message);
    if (values.is_err())
        return Err(values.unwrap_err());
    return Ok(empty {});
}
} // namespace vui::host::detail::portal
