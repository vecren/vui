module vui.debug;

#if LITO_FEAT_DEBUG && !defined(__wasm__)
import :types;
import :query;
import :transport;
import vui;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::debug {
namespace {
constexpr Serial reference_lifetime_ns = 30'000'000'000;
constexpr unsigned max_pages = 24;
constexpr unsigned max_nodes = 8192;
constexpr unsigned max_text_bytes = 512 * 1024;

auto now() -> Serial {
    return rstd::time::Instant::now().duration_since_epoch().as_nanos().to_primitive();
}

struct Pending {
    Request request;
    Serial barrier {};
    auto status() const -> Dispatch { return barrier ? Dispatch::Handled : Dispatch::NotStarted; }
};

auto within_budget(const SemanticsSnapshot &state) -> bool {
    if (state.nodes().len() > usize(max_nodes))
        return false;
    usize bytes {};
    for (const auto &node : state.nodes()) {
        const auto &properties = node.properties;
        bytes += properties.label.len() + properties.value.len() + properties.long_press_label.len();
        if (bytes > usize(max_text_bytes))
            return false;
    }
    return true;
}
}

struct Endpoint::Service {
    UiSession &session;
    Serial window, sample {}, sequence {};
    Option<FrameIdentity> frame;
    Option<LayoutInspector> inspection;
    Vec<Pending> pending;
    Vec<Page> pages;
    Transport transport;
    Option<UiReceiver<Request>> receiver;
    Option<UiReceiver<Serial>> disconnected;

    Service(UiSession &session, Serial id) : session(session), window(id) {}

    void close(bool failed) {
        receiver = None();
        disconnected = None();
        for (const auto &entry : pending)
            entry.request.complete(Reply { .error = failed ? "advance_failed"_Str : "closed"_Str,
                                           .barrier = entry.barrier,
                                           .dispatch = entry.status() });
        pending.clear();
        pages.clear();
        transport.stop(true);
    }

    void release(Serial peer) {
        pending.retain([&](const Pending &entry) {
            return entry.request.peer != peer;
        });
        pages.retain([&](const Page &page) {
            return page.peer != peer;
        });
    }

    void enqueue(Request request) {
        if (!request.alive())
            return;
        if (request.command.window && request.command.window != window)
            request.complete(Reply { .error = "stale_window"_Str });
        else if (pending.len() >= usize(64))
            request.complete(Reply { .error = "busy"_Str });
        else
            pending.push(Pending { rstd::move(request) });
    }

    auto lookup(Serial peer, Serial token, bool consume = false) -> Option<Reference> {
        for (auto &page : pages) {
            if (peer != page.peer)
                continue;
            auto target = page.lookup(token, consume);
            if (target)
                return target;
        }
        return None();
    }

    void resume(const Request &request) {
        for (auto &page : pages) {
            if (page.peer == request.peer && page.cursor == request.command.cursor &&
                page.inspection == (request.command.tool == Tool::Inspect)) {
                request.complete(page.issue(sequence));
                return;
            }
        }
        request.complete(Reply { .error = "stale_cursor"_Str });
    }

    auto dispatch(Pending entry) -> bool {
        auto &request = entry.request;
        const auto &command = request.command;
        auto reference = lookup(request.peer, command.ref);
        if (!reference) {
            request.complete(Reply { .error = "stale_ref"_Str });
            return false;
        }
        const auto id = reference->node.id;
        if (!(reference->node.properties.actions & semantics_action_mask(command.action))) {
            request.complete(Reply { .error = "unsupported_action"_Str });
            return false;
        }

        entry.barrier = sample;
        auto reason = "stale_ref"_str;
        bool started {};
        auto handled = session.semantics().perform_checked(id, command.action, command.position, [&](const SemanticsSnapshot &current, const SemanticsNode &node) {
            reason = "budget_exceeded"_str;
            if (!within_budget(current))
                return false;
            if (!session.input().input_availability(id.node).window_focused) {
                reason = "window_unfocused"_str;
                return false;
            }
            reason = "target_changed"_str;
            if (!reference->current(current, node) || !request.begin())
                return false;
            reason = "not_actionable"_str;
            started = true;
            (void)lookup(request.peer, command.ref, true);
            return true;
        });
        if (!handled || !*handled) {
            if (!started)
                request.complete(Reply { .error = String::make(reason) });
            else if (handled.is_err())
                request.complete(Reply { .error = "dispatch_failed"_Str, .barrier = entry.barrier, .dispatch = Dispatch::Unknown });
            else
                request.complete(Reply { .error = String::make(reason), .barrier = entry.barrier, .dispatch = Dispatch::Rejected });
            return false;
        }
        request.handled();
        pending.push(rstd::move(entry));
        return true;
    }

    auto observe(const SurfaceInfo &surface) -> bool {
        if (pending.is_empty())
            return false;
        const auto input = session.observation_input(surface);
        if (!input)
            return false;
        const auto time = now();
        pages.retain([&](const Page &page) {
            return time < page.expires;
        });
        const Sample observed { window, ++sample, input->revision(), surface.generation, surface.logical_size, frame };
        bool inspect {};
        for (const auto &entry : pending)
            inspect |= entry.request.command.tool == Tool::Inspect && !entry.request.command.cursor && entry.request.alive();

        Vec<SemanticsOmission> omissions;
        Option<SemanticsSnapshot> state;
        bool allowed {};
        Option<Pending> write;
        bool busy {};
        Vec<Pending> batch = rstd::move(pending);
        pending = {};
        for (auto &entry : batch) {
            const auto &request = entry.request;
            const auto &command = request.command;
            if (!request.alive())
                continue;
            if (command.cursor) {
                resume(request);
                continue;
            }
            if (command.tool == Tool::Act && !entry.barrier) {
                if (write)
                    request.complete(Reply { .error = "busy"_Str });
                else
                    write = Some(rstd::move(entry));
                continue;
            }
            if (!state) {
                state = Some(session.semantics().inspection_snapshot(inspect ? &omissions : nullptr));
                allowed = within_budget(*state);
            }
            if (!allowed || (command.tool == Tool::Inspect && input->visuals().len() > usize(max_nodes))) {
                request.complete(Reply { .error = "budget_exceeded"_Str, .barrier = entry.barrier, .dispatch = entry.status() });
                continue;
            }
            if (sample <= command.after || sample <= entry.barrier) {
                busy |= bool(entry.barrier);
                pending.push(rstd::move(entry));
                continue;
            }
            auto result = evaluate(*state, command, [&](Serial token) {
                return lookup(request.peer, token);
            });
            if (!result.error.is_empty()) {
                request.complete(Reply { .error = rstd::move(result.error), .barrier = entry.barrier, .dispatch = entry.status() });
                continue;
            }
            if (result.waiting) {
                busy |= bool(entry.barrier);
                pending.push(rstd::move(entry));
                continue;
            }
            Page page { .peer = request.peer, .expires = time + reference_lifetime_ns, .limit = command.limit, .sample = observed, .state = *state, .indices = rstd::move(result.indices), .inspection = command.tool == Tool::Inspect };
            if (page.inspection)
                page.inspect(*input, omissions.as_slice(), sequence, inspection);
            auto reply = page.issue(sequence);
            reply.barrier = entry.barrier;
            reply.dispatch = entry.status();
            request.complete(rstd::move(reply));
            if (page.cursor || !page.refs.is_empty()) {
                if (pages.len() == usize(max_pages))
                    (void)pages.remove(usize());
                pages.push(rstd::move(page));
            }
        }
        // Once a handler runs, this sample no longer describes the writable UI.
        if (!write)
            return false;
        if (busy) {
            write->request.complete(Reply { .error = "busy"_Str });
            return false;
        }
        return dispatch(write.take().unwrap());
    }
};

Endpoint::Endpoint() = default;
Endpoint::~Endpoint() = default;

auto Endpoint::listen(UiSession &session, Options options) -> Result<empty, String> {
    if (service_)
        return Err("already listening"_Str);
    auto id = rstd::random::random(rstd::random::Standard<u64> {});
    if (!id || *id == u64())
        return Err("could not allocate a window identity"_Str);
    auto service = Box<Service>::make(session, id->to_primitive());
    auto receiver = session.receiver<Request>([&owner = *service](Request request) {
        owner.enqueue(rstd::move(request));
    });
    if (!receiver)
        return Err("could not register the window command receiver"_Str);
    service->receiver = Some(receiver.unwrap());
    auto disconnected = session.receiver<Serial>([&owner = *service](Serial peer) {
        owner.release(peer);
    });
    if (!disconnected)
        return Err("could not register the disconnect receiver"_Str);
    service->disconnected = Some(disconnected.unwrap());
    auto started = service->transport.start(options, service->receiver->sender(), service->disconnected->sender());
    if (!started)
        return Err(started.unwrap_err());
    if (options.inspect)
        service->inspection = Some(session.document().inspect_layout());
    service_ = Some(rstd::move(service));
    return Ok(empty {});
}

auto Endpoint::after_advance(const SurfaceInfo &surface) -> bool {
    return service_ && (*service_)->observe(surface);
}

void Endpoint::completed(FrameIdentity frame) {
    if (service_)
        (*service_)->frame = Some(FrameIdentity(frame));
}

void Endpoint::close(bool failed) {
    if (service_) {
        (*service_)->close(failed);
        service_ = None();
    }
}
} // namespace vui::debug
#endif
