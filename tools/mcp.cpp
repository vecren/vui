import rstd;
import rstd.argparse;
import vui.debug;

using namespace rstd::prelude;
using namespace rstd::literals;
using namespace rstd::argparse;
using rstd::ffi::OsString;

namespace {
auto display(const auto &report) -> int {
    if (report.target() == OutputTarget::Tag::Stderr)
        rstd::io::eprint("{}", report.text());
    else
        rstd::io::print("{}", report.text());
    return report.exit_code().to_primitive();
}
}

int main(int argc, char **argv) {
    rstd::env::args_init(argc, argv);
    auto command = Command::make("vui-mcp"_str);
    command.about("Bridge MCP over stdio to a local Vui window."_str);
    command.after_help("Choose one endpoint. TCP connects to 127.0.0.1 using VUI_DEBUG_TOKEN or VUI_DEBUG_INSPECT_TOKEN."_str);
    auto port = command.add_arg(Arg<u16>::value("port"_str, from_str_parser<u16>())
                                    .long_name("port"_str)
                                    .value_name("PORT"_str)
                                    .help("Connect to a TCP port for UI automation"_str));
    auto inspect_port = command.add_arg(Arg<u16>::value("inspect-port"_str, from_str_parser<u16>())
                                            .long_name("inspect-port"_str)
                                            .value_name("PORT"_str)
                                            .help("Connect to a TCP port for read-only layout inspection"_str));
    auto mode = ArgGroup::make("mode"_str);
    mode.arg(port).arg(inspect_port);
#if defined(__linux__) && !defined(__ANDROID__)
    auto connect = command.add_arg(Arg<OsString>::value("connect"_str, os_string_parser())
                                       .long_name("connect"_str)
                                       .value_name("SOCKET"_str)
                                       .help("Connect to the window for UI automation"_str));
    auto inspect = command.add_arg(Arg<OsString>::value("inspect"_str, os_string_parser())
                                       .long_name("inspect"_str)
                                       .value_name("SOCKET"_str)
                                       .help("Connect for read-only layout inspection"_str));
    mode.arg(connect).arg(inspect);
#endif
    command.add_group(rstd::move(mode).required().multiple(false));

    auto parser = rstd::move(command).build().unwrap();
    auto parsed = parser.parse_env();
    if (parsed.is_err())
        return display(parser.render_error(parsed.unwrap_err()));
    auto outcome = parsed.unwrap();
    if (outcome.is_Display())
        return display(outcome.as_Display().request);

    const auto &matches = outcome.as_Parsed().value;
    const auto observer = matches.get_one(inspect_port).unwrap();
    const auto automation = matches.get_one(port).unwrap();
    if (observer || automation) {
        auto number = observer ? **observer : **automation;
        if (number == u16()) {
            rstd::io::eprintln("Expected a TCP port from 1 to 65535");
            return 2;
        }
        return vui::debug::mcp_stdio(number, observer.is_some());
    }
#if defined(__linux__) && !defined(__ANDROID__)
    const auto inspection = matches.get_one(inspect).unwrap();
    const auto socket = inspection ? *inspection : matches.get_one(connect).unwrap().unwrap();
    auto path = ref<rstd::path::Path>(socket->as_os_str()).to_cstring().unwrap();
    return vui::debug::mcp_stdio(path.as_ptr(), inspection.is_some());
#else
    return 2;
#endif
}
