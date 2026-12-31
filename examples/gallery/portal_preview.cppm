module vui.examples.gallery:portal_preview;
import vui.host;
import rstd;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace examples::gallery::detail {
class PortalPreview {
    Option<rstd::process::Child> child_;

  public:
    ~PortalPreview() { stop(); }

    auto start(const vui::host::ScreenCastSession &cast) -> bool {
        stop();
        if (cast.streams.is_empty() || !cast.remote)
            return false;
        auto input = cast.remote->try_clone();
        if (!input)
            return false;
        const auto &stream = cast.streams[usize(0)];
        auto target = stream.pipewire_serial ? rstd::format("target-object={}", *stream.pipewire_serial)
                                             : rstd::format("path={}", stream.node);
        auto command = rstd::process::Command::make("gst-launch-1.0"_str);
        // Hand only the portal-authorized PipeWire connection to the preview.
        command.set_stdin(rstd::process::Stdio(rstd::move(*input)))
            .arg("-q"_str)
            .arg("pipewiresrc"_str)
            .arg("fd=0"_str)
            .arg(target.as_str())
            .arg("!"_str)
            .arg("videoconvert"_str)
            .arg("!"_str)
            .arg("autovideosink"_str);
        auto preview = command.spawn();
        if (!preview)
            return false;
        child_ = Some(rstd::move(*preview));
        return true;
    }

    auto running() -> bool {
        if (!child_)
            return false;
        auto status = child_->try_wait();
        if (!status) {
            stop();
            return false;
        }
        if (!*status)
            return true;
        child_ = None();
        return false;
    }

    void stop() {
        if (auto child = child_.take()) {
            (void)child->kill();
            (void)child->wait();
        }
    }
};
} // namespace examples::gallery::detail
