module vui.host:platform.linux.portal_task;
import :desktop;
import dbusto;
import rstd;
import vui;
using namespace rstd::prelude;

namespace vui::host::detail::portal {
namespace async = rstd::async;
using Error = DesktopPortalError;
struct Mailbox {
    String owner = String::make(), session = String::make(), pending = String::make();
    bool expecting {}, finished {}, overflow {};
    Vec<dbusto::Message> signals;
    Vec<DesktopEvent> updates;
};
struct Task {
    Serial id;
    FrameWaker wake;
    String seed;
    rstd::sync::Mutex<Mailbox> inbox { Mailbox {} };
    async::Notify changed = async::Notify::make().unwrap();
    bool tracks_session;
    Task(Serial id, FrameWaker wake, String seed, bool tracks_session)
        : id(id), wake(rstd::move(wake)), seed(rstd::move(seed)), tracks_session(tracks_session) {}
    void receive(const dbusto::Message &) const;
    auto finish(DesktopResult result) const -> bool;
    auto take(Vec<DesktopEvent> &events) const -> bool;
    auto close_messages() const -> Vec<dbusto::Message>;
};
struct Context {
    String parent;
    Serial id;
    dbusto::Connection connection;
    rstd::sync::Arc<Task> task;
    unsigned counter {};
    auto token() -> String;
    auto call(dbusto::Message message) -> async::coro<Result<dbusto::Message, Error>>;
    auto request(dbusto::Message message) -> async::coro<Result<dbusto::PropertyMap, Error>>;
    void publish(PortalUpdate update);
    auto hold_request(String path) -> async::coro<DesktopResult>;
    void set_session(String path);
    auto next_signal() -> async::coro<Result<dbusto::Message, Error>>;
    auto supports_unix_fd() const -> bool { return connection.supports_unix_fd(); }
};
auto method(ref<str> interface, ref<str> member, dbusto::Body body = dbusto::Body::make()) -> dbusto::Message;
auto run(Context ctx, PortalAction options) -> async::coro<empty>;
}
