module vui.host;
import :desktop;
import :platform.linux.portal_actions;
import :platform.linux.portal_file;
import :platform.linux.portal_protocol;
import :platform.linux.portal_task;
import dbusto;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

using dbusto::PropertyMap;
using dbusto::Value;
using rstd::async::coro;

namespace vui::host::detail::portal {
namespace {
constexpr auto printers = "org.freedesktop.portal.Print"_str;
constexpr auto launchers = "org.freedesktop.portal.DynamicLauncher"_str;

auto request_options(Context &ctx) -> PropertyMap {
    auto options = PropertyMap::make();
    options.insert("handle_token"_Str, Value::Text(ctx.token()));
    return options;
}

auto text(const PropertyMap &values, ref<str> key, bool optional = false) -> Option<String> {
    const auto found = values.get(String::make(key));
    if (!found)
        return optional ? Some(String::make()) : None<String>();
    if (!(**found).is_Text())
        return None();
    return Some((**found).as_Text().value.clone());
}

auto screenshot(Context &ctx, bool interactive) -> coro<DesktopResult> {
    auto args = request_options(ctx);
    args.insert("interactive"_Str, Value::Boolean(interactive));
    auto result = co_await ctx.request(method("org.freedesktop.portal.Screenshot"_str, "Screenshot"_str, dbusto::pack(ctx.parent.clone(), rstd::move(args))));
    if (!result)
        co_return Err(result.unwrap_err());
    auto uri = text(*result, "uri"_str);
    if (!uri || !uri_has_scheme(uri->as_str()))
        co_return Err(DesktopPortalError::Failed);
    ctx.publish(PortalUpdate::Screenshot(rstd::move(*uri)));
    co_return Ok(empty {});
}

auto account(Context &ctx, const String &reason) -> coro<DesktopResult> {
    auto args = request_options(ctx);
    if (!reason.is_empty())
        args.insert("reason"_Str, Value::Text(reason.clone()));
    auto result = co_await ctx.request(method("org.freedesktop.portal.Account"_str, "GetUserInformation"_str, dbusto::pack(ctx.parent.clone(), rstd::move(args))));
    if (!result)
        co_return Err(result.unwrap_err());
    auto id = text(*result, "id"_str);
    auto name = text(*result, "name"_str);
    auto image = text(*result, "image"_str, true);
    if (!id || !name || !image)
        co_return Err(DesktopPortalError::Failed);
    ctx.publish(PortalUpdate::Account(rstd::move(*id), rstd::move(*name), rstd::move(*image)));
    co_return Ok(empty {});
}

auto inhibit(Context &ctx, unsigned flags, const String &reason) -> coro<DesktopResult> {
    auto args = request_options(ctx);
    if (!reason.is_empty())
        args.insert("reason"_Str, Value::Text(reason.clone()));
    // Inhibit returns a live Request handle without a Response signal.
    auto reply = co_await ctx.call(method("org.freedesktop.portal.Inhibit"_str, "Inhibit"_str, dbusto::pack(ctx.parent.clone(), u32(flags), rstd::move(args))));
    if (!reply)
        co_return Err(reply.unwrap_err());
    auto handle = request_handle(*reply);
    if (!handle)
        co_return Err(handle.unwrap_err());
    ctx.publish(PortalUpdate::Inhibited());
    co_return co_await ctx.hold_request(rstd::move(*handle));
}

auto device(Context &ctx, PortalDevice device) -> coro<DesktopResult> {
    auto args = request_options(ctx);
    if (device == PortalDevice::Camera) {
        auto result = co_await ctx.request(method("org.freedesktop.portal.Camera"_str, "AccessCamera"_str, dbusto::pack(rstd::move(args))));
        if (!result)
            co_return Err(result.unwrap_err());
    } else {
        Vec<String> names;
        names.push(device == PortalDevice::Microphone ? "microphone"_Str : "speakers"_Str);
        auto result = co_await ctx.request(method("org.freedesktop.portal.Device"_str, "AccessDevice"_str, dbusto::pack(rstd::process::id(), rstd::move(names), rstd::move(args))));
        if (!result)
            co_return Err(result.unwrap_err());
    }
    co_return Ok(empty {});
}

auto print_options(Context &ctx) -> PropertyMap {
    auto args = request_options(ctx);
    Vec<String> formats;
    formats.push("pdf"_Str);
    args.insert("supported_output_file_formats"_Str, dbusto::Codec<Vec<String>>::encode(rstd::move(formats)));
    return args;
}

auto open_pdf(ref<rstd::path::Path> path) -> Result<dbusto::UnixFd, Error> {
    auto file = open_pdf_file(path);
    if (!file)
        return Err(file.unwrap_err());
    return Ok(dbusto::UnixFd(rstd::move(*file).into_owned_fd()));
}

auto print_pdf(Context &ctx, const PortalAction &options) -> coro<DesktopResult> {
    const auto &title = options.is_PrintFile() ? options.as_PrintFile().title : options.as_Print().title;
    if (!ctx.supports_unix_fd())
        co_return Err(Error::Unsupported);
    Option<dbusto::UnixFd> file;
    if (options.is_PrintFile()) {
        auto path = options.as_PrintFile().path.as_path();
        auto worker = async::spawn_blocking([target = rstd::path::PathBuf::from(path)] {
            return open_pdf(target.as_path());
        });
        if (!worker)
            co_return Err(Error::Failed);
        auto opened = co_await rstd::move(worker).unwrap();
        if (!opened)
            co_return Err(Error::Failed);
        if (!*opened)
            co_return Err(opened->unwrap_err());
        file = Some(rstd::move(*opened).unwrap());
    } else {
        auto bytes = options.as_Print().pdf.as_slice();
        auto memory = sealed_file("vui-print.pdf", bytes);
        if (!memory)
            co_return Err(memory.unwrap_err());
        file = Some(rstd::move(*memory));
    }
    auto prepared = co_await ctx.request(method(printers, "PreparePrint"_str, dbusto::pack(ctx.parent.clone(), title.clone(), PropertyMap::make(), PropertyMap::make(), print_options(ctx))));
    if (!prepared)
        co_return Err(prepared.unwrap_err());
    const auto token = prepared->get("token"_Str);
    if (!token || !(**token).is_UInt32())
        co_return Err(DesktopPortalError::Failed);
    auto args = print_options(ctx);
    args.insert("token"_Str, (**token).clone());
    auto printed = co_await ctx.request(method(printers, "Print"_str, dbusto::pack(ctx.parent.clone(), title.clone(), rstd::move(*file), rstd::move(args))));
    if (!printed)
        co_return Err(printed.unwrap_err());
    co_return Ok(empty {});
}

auto valid_launcher_id(const String &id) -> bool {
    if (!id.as_str().ends_with(".desktop"_str) || id.as_str() == ".desktop"_str)
        return false;
    for (auto byte : id.as_str().as_bytes())
        if (byte == u8('/') || byte.to_primitive() < 32)
            return false;
    return true;
}

auto install(Context &ctx, const auto &options) -> coro<DesktopResult> {
    if (!valid_launcher_id(options.desktop_file_id) || !valid_label(options.name) || options.icon.is_empty() ||
        !options.desktop_entry.as_str().starts_with("[Desktop Entry]"_str) ||
        contains_nul(options.desktop_entry.as_str().as_bytes()) ||
        (!options.target.is_empty() && !uri_has_scheme(options.target.as_str())))
        co_return Err(DesktopPortalError::InvalidArgument);
    auto args = request_options(ctx);
    args.insert("editable_icon"_Str, Value::Boolean(true));
    if (!options.target.is_empty()) {
        args.insert("launcher_type"_Str, Value::UInt32(u32(2)));
        args.insert("target"_Str, Value::Text(options.target.clone()));
    }
    auto icon = Value::Structure(dbusto::pack("bytes"_Str, Value::Octets(dbusto::Bytes::copy_from_slice(options.icon.as_slice()))));
    auto prepared = co_await ctx.request(method(launchers, "PrepareInstall"_str, dbusto::pack(ctx.parent.clone(), options.name.clone(), rstd::move(icon), rstd::move(args))));
    if (!prepared)
        co_return Err(prepared.unwrap_err());
    auto token = text(*prepared, "token"_str);
    if (!token || token->is_empty())
        co_return Err(DesktopPortalError::Failed);
    auto installed = co_await ctx.call(method(launchers, "Install"_str, dbusto::pack(rstd::move(*token), options.desktop_file_id.clone(), options.desktop_entry.clone(), PropertyMap::make())));
    if (!installed)
        co_return Err(installed.unwrap_err());
    if (!installed->body.is_empty())
        co_return Err(DesktopPortalError::Failed);
    co_return Ok(empty {});
}

auto uninstall(Context &ctx, const String &id) -> coro<DesktopResult> {
    if (!valid_launcher_id(id))
        co_return Err(DesktopPortalError::InvalidArgument);
    auto removed = co_await ctx.call(method(launchers, "Uninstall"_str, dbusto::pack(id.clone(), PropertyMap::make())));
    if (!removed)
        co_return Err(removed.unwrap_err());
    if (!removed->body.is_empty())
        co_return Err(DesktopPortalError::Failed);
    co_return Ok(empty {});
}
}

auto action(Context &ctx, const PortalAction &options) -> rstd::async::coro<DesktopResult> {
    if (options.is_Screenshot())
        co_return co_await screenshot(ctx, options.as_Screenshot().interactive);
    if (options.is_Account())
        co_return co_await account(ctx, options.as_Account().reason);
    if (options.is_Inhibit())
        co_return co_await inhibit(ctx, options.as_Inhibit().flags, options.as_Inhibit().reason);
    if (options.is_Device())
        co_return co_await device(ctx, options.as_Device().device);
    if (options.is_Print() || options.is_PrintFile())
        co_return co_await print_pdf(ctx, options);
    if (options.is_InstallLauncher())
        co_return co_await install(ctx, options.as_InstallLauncher());
    if (options.is_UninstallLauncher())
        co_return co_await uninstall(ctx, options.as_UninstallLauncher().desktop_file_id);
    co_return Err(DesktopPortalError::Unsupported);
}
} // namespace vui::host::detail::portal
