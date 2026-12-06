export module vui.process_memory;
import vui;
import rstd;

export namespace vui {
// Returns the current process's anonymous resident memory in bytes, when available.
auto process_anonymous_rss_bytes() -> rstd::Option<Serial>;
}
