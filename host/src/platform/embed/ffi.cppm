module;
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace vui_embed_native {
inline auto connect_socket(const char *path) -> int {
    sockaddr_un address {};
    address.sun_family = AF_UNIX;
    const auto length = strlen(path);
    if (!length || length >= sizeof(address.sun_path))
        return -1;
    memcpy(address.sun_path, path, length);
    int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;
    int result;
    do {
        result = connect(fd, reinterpret_cast<const sockaddr *>(&address), sizeof(address));
    } while (result < 0 && errno == EINTR);
    if (result < 0 || fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}
// Returns the sent size, or -1. Descriptors travel as one SCM_RIGHTS message.
inline auto send_packet(int fd, const void *data, unsigned long size, const int *fds, unsigned count) -> long {
    iovec vector { const_cast<void *>(data), size };
    msghdr message {};
    message.msg_iov = &vector;
    message.msg_iovlen = 1;
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int) * 8)] {};
    if (count) {
        if (count > 8)
            return -1;
        message.msg_control = control;
        message.msg_controllen = CMSG_SPACE(sizeof(int) * count);
        auto *header = CMSG_FIRSTHDR(&message);
        header->cmsg_level = SOL_SOCKET;
        header->cmsg_type = SCM_RIGHTS;
        header->cmsg_len = CMSG_LEN(sizeof(int) * count);
        memcpy(CMSG_DATA(header), fds, sizeof(int) * count);
    }
    long sent;
    do {
        sent = sendmsg(fd, &message, MSG_NOSIGNAL);
    } while (sent < 0 && errno == EINTR);
    return sent;
}
// Returns the packet size, 0 at end of stream, -1 on error and -2 when no packet is queued.
// Received descriptors are closed: the embedder never sends any.
inline auto receive_packet(int fd, void *data, unsigned long size) -> long {
    iovec vector { data, size };
    msghdr message {};
    message.msg_iov = &vector;
    message.msg_iovlen = 1;
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int) * 8)] {};
    message.msg_control = control;
    message.msg_controllen = sizeof(control);
    long received;
    do {
        received = recvmsg(fd, &message, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
    } while (received < 0 && errno == EINTR);
    if (received < 0)
        return errno == EAGAIN || errno == EWOULDBLOCK ? -2 : -1;
    for (auto *header = CMSG_FIRSTHDR(&message); header; header = CMSG_NXTHDR(&message, header))
        if (header->cmsg_level == SOL_SOCKET && header->cmsg_type == SCM_RIGHTS) {
            const auto count = (header->cmsg_len - CMSG_LEN(0)) / sizeof(int);
            for (unsigned long i {}; i < count; ++i) {
                int descriptor;
                memcpy(&descriptor, CMSG_DATA(header) + i * sizeof(int), sizeof(int));
                close(descriptor);
            }
        }
    // A longer packet from a newer embedder keeps its known prefix.
    return received;
}
} // namespace vui_embed_native

module vui.host:platform.embed.ffi;

namespace embed_ffi {
using ::vui_embed_native::connect_socket;
using ::vui_embed_native::receive_packet;
using ::vui_embed_native::send_packet;
} // namespace embed_ffi
