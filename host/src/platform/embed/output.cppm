module vui.host:platform.embed.output;
import :embed_protocol;
import vui.render;
import rstd;

namespace vui::host::detail {
using namespace rstd::prelude;

// The socket shared by the UI thread, which reads embedder input, and the renderer thread,
// which publishes frames. Buffer ownership lives here so both sides agree on it.
class EmbedLink {
    struct State {
        VkExtent2D extent {};
        rstd::uint32_t generation {}, count {}, held {};
        bool closed {};
    };
    int fd_;
    mutable rstd::sync::Mutex<State> state_;
    mutable rstd::sync::Mutex<empty> sending_;

  public:
    explicit EmbedLink(int fd) : fd_(fd) {}
    EmbedLink(const EmbedLink &) = delete;
    ~EmbedLink();
    auto fd() const -> int { return fd_; }
    template <class T>
    auto send(const T &message, slice<int> fds = {}) const -> bool {
        return send_bytes(&message, usize(sizeof(T)), fds);
    }
    auto send_bytes(const void *data, usize size, slice<int> fds) const -> bool;
    void close() const;
    auto closed() const -> bool { return state_.lock().unwrap()->closed; }
    void set_extent(VkExtent2D extent) const { state_.lock().unwrap()->extent = extent; }
    auto extent() const -> VkExtent2D { return state_.lock().unwrap()->extent; }
    // Starts a buffer generation in which no buffer is held by the embedder.
    void reset(rstd::uint32_t generation, rstd::uint32_t count) const;
    auto free_slot() const -> Option<rstd::uint32_t>;
    void hold(rstd::uint32_t slot) const;
    void release(rstd::uint32_t generation, rstd::uint32_t slot) const;
};

auto make_embed_output(vrento::vulkan::DeviceSession session, rstd::sync::Arc<EmbedLink> link)
    -> vrento::ExSwapchainOwner;
} // namespace vui::host::detail
