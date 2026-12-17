module;
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
export module vui.debug:unix_socket;
import :auth;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::debug::local {
auto address(const char *path, sockaddr_un &addr) -> bool {
    if (!path || *path != '/' || ::strlen(path) >= sizeof(addr.sun_path))
        return false;
    const auto *name = ::strrchr(path, '/');
    if (!name[1] || name == path)
        return false;
    char directory[sizeof(addr.sun_path)] {};
    ::memcpy(directory, path, name - path);
    struct stat info {};
    if (::lstat(directory, &info) != 0 || !S_ISDIR(info.st_mode) || (info.st_mode & 077) || info.st_uid != ::geteuid())
        return false;
    addr.sun_family = AF_UNIX;
    ::memcpy(addr.sun_path, path, ::strlen(path) + 1);
    return true;
}

auto local_user(int fd) -> bool {
    ucred peer {};
    socklen_t size = sizeof(peer);
    return ::getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) == 0 && peer.uid == ::geteuid();
}

struct OwnedPath {
    char path[sizeof(sockaddr_un::sun_path) + sizeof(".inspect-key")] {};
    struct stat created {};
    bool owned {};

    void set(const char *socket, const char *suffix = "") {
        ::memcpy(path, socket, ::strlen(socket));
        ::memcpy(path + ::strlen(socket), suffix, ::strlen(suffix) + 1);
    }
    void remove() {
        struct stat now {};
        if (owned && ::lstat(path, &now) == 0 && created.st_ino == now.st_ino && created.st_dev == now.st_dev)
            ::unlink(path);
        owned = false;
    }
};

struct Credential {
    OwnedPath file;

    auto create(const char *socket, bool inspect, Secret &key) -> bool {
        if (!rstd::random::fill_secure(key.as_mut_slice()))
            return false;
        file.set(socket, inspect ? ".inspect-key" : ".key");
        const int fd = ::open(file.path, O_WRONLY | O_CLOEXEC | O_NOFOLLOW | O_CREAT | O_EXCL, 0600);
        if (fd < 0)
            return false;
        file.owned = ::fstat(fd, &file.created) == 0;
        bool ok = file.owned && ::write(fd, key.as_mut_slice().as_raw_ptr(), 32) == 32;
        return ::close(fd) == 0 && ok;
    }

    auto read(const char *socket, bool inspect, Secret &key) -> bool {
        file.set(socket, inspect ? ".inspect-key" : ".key");
        const int fd = ::open(file.path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
        if (fd < 0)
            return false;
        struct stat info {};
        bool ok = ::fstat(fd, &info) == 0 && S_ISREG(info.st_mode) && !(info.st_mode & 077) &&
                  info.st_uid == ::geteuid() && info.st_nlink == 1 && info.st_size == 32 &&
                  ::read(fd, key.as_mut_slice().as_raw_ptr(), 32) == 32;
        ::close(fd);
        return ok;
    }
};

struct UnixFiles {
    OwnedPath socket;
    Credential automation, inspector;

    ~UnixFiles() { remove(); }
    void remove() {
        inspector.file.remove();
        automation.file.remove();
        socket.remove();
    }
};

struct UnixListener {
    using Stream = rstd::net::UnixStream;
    int fd;
    rstd::async::Registration registration;

    static auto bind(const char *path, UnixFiles &files, Credentials &keys, bool inspect) -> Result<UnixListener, String> {
        sockaddr_un addr {};
        if (!address(path, addr))
            return Err("expected an absolute socket path in a private directory"_Str);
        const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (fd < 0)
            return Err("could not open a local socket"_Str);
        auto registration = rstd::async::Registration::register_owned_fd(rstd::os::fd::OwnedFd::from_raw_fd(fd));
        if (!registration || ::bind(fd, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)) != 0)
            return Err("could not bind a new local socket"_Str);
        files.socket.set(path);
        files.socket.owned = ::lstat(path, &files.socket.created) == 0 && S_ISSOCK(files.socket.created.st_mode);
        if (inspect)
            keys.inspector = Some(Secret {});
        if (!files.socket.owned || ::chmod(path, 0600) != 0 || ::listen(fd, 8) != 0 ||
            !files.automation.create(path, false, keys.automation) ||
            (inspect && !files.inspector.create(path, true, *keys.inspector)))
            return Err("could not initialize the Vui socket or its credentials"_Str);
        return Ok(UnixListener { fd, registration.unwrap() });
    }

    auto readable() -> rstd::async::ReadinessFuture {
        return { registration, rstd::async::Interest::readable() };
    }
    auto accept(Option<Stream> &result) -> bool {
        const int peer = ::accept4(fd, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (peer < 0) {
            if (errno != EAGAIN && errno != EINTR && errno != ECONNABORTED)
                return false;
            registration.clear_readiness(rstd::async::Ready::readable());
        } else {
            auto owned = rstd::os::fd::OwnedFd::from_raw_fd(peer);
            if (local_user(peer))
                result = Stream::from_owned_fd(rstd::move(owned)).ok();
        }
        return true;
    }
};

auto connect_unix(const char *path, bool inspect, Secret &key) -> Option<rstd::net::UnixStream> {
    sockaddr_un addr {};
    Credential file;
    if (!address(path, addr) || !file.read(path, inspect, key))
        return None();
    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return None();
    auto owned = rstd::os::fd::OwnedFd::from_raw_fd(fd);
    if (::connect(fd, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)) != 0 || !local_user(fd))
        return None();
    return rstd::net::UnixStream::from_owned_fd(rstd::move(owned)).ok();
}
}
