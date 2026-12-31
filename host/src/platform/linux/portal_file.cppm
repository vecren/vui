module vui.host:platform.linux.portal_file;
import :desktop;
import :platform.linux.ffi;
import dbusto;
import rstd;
using namespace rstd::prelude;

namespace vui::host::detail::portal {
inline auto sealed_file(const char *name, slice<u8> bytes) -> Result<dbusto::UnixFd, DesktopPortalError> {
    const auto fd = ffi::create_shared_memory(name, true);
    if (fd < 0)
        return Err(DesktopPortalError::Failed);
    auto file = rstd::fs::File::from_raw_fd(fd);
    if (!file.write_all_at(bytes, u64(0)) || !ffi::seal_memory(fd))
        return Err(DesktopPortalError::Failed);
    return Ok(dbusto::UnixFd(rstd::move(file).into_owned_fd()));
}
}
