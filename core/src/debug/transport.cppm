export module vui.debug:transport;
import :types;
import :protocol;
import :auth;
#if defined(__linux__) && !defined(__ANDROID__)
import :unix_socket;
#endif
import vui;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::debug {
export struct Options {
    const char *socket {};
    unsigned port {};
    bool write {}, inspect {};
    // Borrowed only during listen. Unset TCP keys come from the process environment.
    Option<ref<str>> token, inspect_token;
};

namespace local {
namespace async = rstd::async;
using rstd::sync::Arc;
using rstd::sync::atomic::Atomic;
using rstd::task::Context;

struct Signal {
    async::Notify wake;
    Atomic<bool> stopped { false };
    Atomic<bool> flush { false };

    explicit Signal(async::Notify wake) : wake(rstd::move(wake)) {}
    void notify() const { (void)wake.notifier().notify(); }
};

enum class Phase { Queued,
                   Dispatching,
                   Handled,
                   Cancelled };
struct Ticket {
    Instant deadline;
    Arc<Signal> signal;
    Atomic<Phase> phase { Phase::Queued };

    Ticket(Instant deadline, Arc<Signal> signal) : deadline(deadline), signal(rstd::move(signal)) {}
    auto cancel() const -> ref<str> {
        switch (phase.exchange(Phase::Cancelled)) {
        case Phase::Queued:
            return "not_started"_str;
        case Phase::Handled:
            return "handled"_str;
        default:
            return "unknown"_str;
        }
    }
};
}

struct Request {
    Serial peer;
    Command command;
    rstd::sync::Arc<local::Ticket> ticket;
    rstd::sync::mpmc::Sender<Reply> reply;

    auto alive() const -> bool {
        return !ticket->signal->stopped.load() && local::Instant::now() < ticket->deadline &&
               ticket->phase.load() != local::Phase::Cancelled;
    }
    auto begin() const -> bool {
        auto expected = local::Phase::Queued;
        return alive() && ticket->phase.compare_exchange_strong(expected, local::Phase::Dispatching);
    }
    void handled() const {
        auto expected = local::Phase::Dispatching;
        ticket->phase.compare_exchange_strong(expected, local::Phase::Handled);
    }
    void complete(Reply result) const {
        if (alive() && reply.try_send(rstd::move(result)).is_ok())
            ticket->signal->notify();
    }
};

namespace local {
struct Pending {
    String id;
    Arc<Ticket> ticket;
    rstd::sync::mpmc::Receiver<Reply> result;
};

struct TcpListener {
    using Stream = rstd::net::TcpStream;
    rstd::net::TcpListener socket;

    auto readable() { return socket.readable(); }
    auto accept(Option<Stream> &result) -> bool {
        auto incoming = socket.try_accept();
        if (!incoming) {
            const auto kind = incoming.unwrap_err().kind();
            return kind == rstd::io::ErrorKind { rstd::io::ErrorKind::WouldBlock } ||
                   kind == rstd::io::ErrorKind { rstd::io::ErrorKind::ConnectionAborted };
        }
        result = Some(rstd::move(incoming->get<0>()));
        (void)result->set_nodelay(true);
        return true;
    }
};

struct Packet {
    String id;
    Bytes data;
    bool started {};
};

struct Peer {
    Serial number;
    Instant auth_deadline { Instant::now() + handshake_timeout() };
    Challenge challenge;
    Secret proof {};
    unsigned received {};
    bool eof {}, retry_wake {};
    Option<Protocol> protocol;
    BytesMut input { BytesMut::with_capacity(usize(4096)) };
    Vec<u8> line;
    Option<Pending> pending[8];
    Vec<Packet> output;
    usize queued {};

    explicit Peer(Serial number) : number(number) {}

    void close(const UiSender<Serial> &disconnected) {
        for (auto &call : pending)
            if (call)
                call->ticket->cancel();
        if (protocol)
            (void)disconnected.try_send(number);
    }

    auto enqueue(String id, Bytes data) -> bool {
        queued += data.len();
        if (queued > usize(4 * 1024 * 1024) || output.len() >= usize(32))
            return false;
        output.push(Packet { rstd::move(id), rstd::move(data) });
        return true;
    }
    auto enqueue(String id, String text) -> bool {
        if (text.is_empty())
            return true;
        text.push_str("\n"_str);
        return enqueue(rstd::move(id), Bytes::from_vec(rstd::move(text).into_bytes()));
    }

    auto greet(const Credentials &keys) -> bool {
        return !keys.tcp || (rstd::random::fill_secure(challenge.server.as_mut_slice()) &&
                             enqueue({}, Bytes::copy_from_slice(challenge.server.as_slice())));
    }

    auto authenticate(u8 byte, const Credentials &keys) -> bool {
        if (keys.tcp && received < 32) {
            challenge.client[usize(received++)] = byte;
            return true;
        }
        proof[usize(received++ % 32)] = byte;
        if (received < (keys.tcp ? 64u : 32u))
            return true;
        auto matches = [&](const Secret &key, bool inspect) {
            if (keys.tcp)
                return challenge.verify(key, false, inspect, proof.as_slice());
            unsigned diff {};
            for (usize i {}; i < usize(32); ++i)
                diff |= (key[i] ^ proof[i]).to_primitive();
            return !diff;
        };
        const bool inspect = keys.inspector && matches(*keys.inspector, true);
        if (!inspect && !matches(keys.automation, false))
            return false;
        protocol = Some(Protocol { keys.write && !inspect, inspect });
        if (!keys.tcp)
            return enqueue({}, Bytes::copy_from_slice("+"_bytes));
        auto tag = challenge.sign(inspect ? *keys.inspector : keys.automation, true, inspect);
        return tag && enqueue({}, tag.unwrap());
    }

    void advance(usize sent) {
        auto &packet = output[usize()];
        packet.data.advance(sent);
        packet.started = true;
        queued -= sent;
        if (packet.data.is_empty())
            (void)output.remove(usize());
    }

    void cancel(const String &id) {
        for (auto &call : pending)
            if (call && call->id.as_str() == id.as_str()) {
                call->ticket->cancel();
                call = None();
                return;
            }
        for (usize i {}; i < output.len(); ++i)
            if (!output[i].started && output[i].id.as_str() == id.as_str()) {
                queued -= output[i].data.len();
                (void)output.remove(i);
                return;
            }
    }

    auto unfinished() const -> bool {
        for (const auto &call : pending)
            if (call)
                return true;
        return !output.is_empty();
    }

    auto dispatch(const UiSender<Request> &sender, const Arc<Signal> &signal) -> bool {
        auto message = protocol->parse(line.as_slice());
        line.clear();
        auto &id = message.id;
        if (message.cancel) {
            cancel(id);
            return true;
        }
        if (!message.command)
            return enqueue(rstd::move(id), rstd::move(message.response));

        Option<Pending> *slot {};
        for (auto &call : pending) {
            if (call && call->id.as_str() == id.as_str())
                return false;
            if (!call)
                slot = &call;
        }
        if (slot) {
            const unsigned ms = message.command->timeout_ms ? message.command->timeout_ms : 5000;
            auto deadline = Instant::now() + Duration::from_millis(u64(ms));
            auto ticket = Arc<Ticket>::make(deadline, signal.clone());
            auto [reply, response] = rstd::sync::mpmc::sync_channel<Reply>(usize(1));
            auto sent = sender.try_send(Request { number, message.command.take().unwrap(), ticket.clone(), rstd::move(reply) });
            if (sent) {
                *slot = Some(Pending { rstd::move(id), rstd::move(ticket), rstd::move(response) });
                // A failed wake does not return ownership of the queued command.
                retry_wake |= sent->wake == Some(FrameWakeResult::Failed);
                return true;
            }
            if (sent.unwrap_err().error != UiSendError::Full) {
                auto error = protocol->error(id.as_str(), "closed"_str, "not_started"_str);
                return enqueue(rstd::move(id), rstd::move(error));
            }
        }
        auto busy = protocol->error(id.as_str(), "busy"_str, "not_started"_str);
        return enqueue(rstd::move(id), rstd::move(busy));
    }

    auto collect(const UiSender<Request> &sender, bool closing = false) -> bool {
        if (retry_wake && !closing)
            retry_wake = sender.request_wake() == Some(FrameWakeResult::Failed);
        for (auto &call : pending) {
            if (!call)
                continue;
            auto received = call->result.try_recv();
            String text;
            if (received) {
                text = protocol->complete(call->id.as_str(), received.unwrap());
            } else {
                const bool expired = Instant::now() >= call->ticket->deadline;
                if (!closing && !expired && received.unwrap_err() == rstd::sync::mpmc::TryRecvError::Empty)
                    continue;
                auto state = call->ticket->cancel();
                text = protocol->error(call->id.as_str(), expired ? "timeout"_str : "closed"_str, state);
            }
            if (!enqueue(rstd::move(call->id), rstd::move(text)))
                return false;
            call = None();
        }
        return !eof || unfinished();
    }

    void deadline(Option<Instant> &next, Instant now) const {
        auto limit = [&](Instant when) {
            if (!next || when < *next)
                next = Some(when);
        };
        if (!protocol)
            limit(auth_deadline);
        if (retry_wake)
            limit(now + Duration::from_millis(u64(10)));
        for (const auto &call : pending)
            if (call)
                limit(call->ticket->deadline);
    }

    auto poll(auto &stream, Context &cx, const Credentials &keys, const UiSender<Request> &sender, const Arc<Signal> &signal) -> bool {
        if (!protocol && Instant::now() >= auth_deadline)
            return false;
        if (!eof) {
            auto read = async::io::poll_read(stream, cx, input);
            if (read.is_ready()) {
                auto n = rstd::move(read).take();
                if (!n)
                    return false;
                eof = *n == usize();
                for (auto byte : input.as_slice()) {
                    if (!protocol) {
                        if (!authenticate(byte, keys))
                            return false;
                    } else if (byte == u8('\n')) {
                        if (!line.is_empty() && !dispatch(sender, signal))
                            return false;
                    } else {
                        if (line.len() >= usize(65536))
                            return false;
                        line.push(u8(byte));
                    }
                }
                input.clear();
                if (!eof)
                    cx.waker().wake_by_ref();
            }
        }
        if (protocol && !collect(sender))
            return false;
        if (!output.is_empty()) {
            auto write = async::io::poll_write(stream, cx, output[usize()].data);
            if (write.is_ready()) {
                auto n = rstd::move(write).take();
                if (!n || *n == usize())
                    return false;
                advance(*n);
                if (!output.is_empty())
                    cx.waker().wake_by_ref();
            }
        }
        return !eof || (protocol && unfinished());
    }

    void finish(auto &stream, const UiSender<Request> &sender) {
        if (!protocol)
            return;
        (void)collect(sender, true);
        // Never wait on a slow reader during UI shutdown.
        for (const auto &packet : output) {
            auto n = stream.try_write(packet.data);
            if (!n || *n != packet.data.len())
                break;
        }
    }
};

template <class Listener>
struct Server {
    using Stream = typename Listener::Stream;
    struct Connection {
        Stream stream;
        Peer peer;
    };

    Listener listener;
    Credentials keys;
    UiSender<Request> sender;
    UiSender<Serial> disconnected;
    Arc<Signal> signal;
    Serial client {};
    Option<Connection> peers[8];
    Option<async::ReadinessFuture> incoming;
    Option<async::NotifyFuture> wake;
    Option<async::Sleep> timer;
    Option<Instant> deadline;

    auto accept(Context &cx) -> bool {
        if (!incoming)
            incoming = Some(listener.readable());
        auto ready = rstd::future::poll(*incoming, cx);
        if (ready.is_pending())
            return true;
        incoming = None();
        Option<Stream> stream;
        if (!rstd::move(ready).take() || !listener.accept(stream))
            return false;
        cx.waker().wake_by_ref();
        if (stream) {
            for (auto &slot : peers)
                if (!slot) {
                    slot = Some(Connection { stream.unwrap(), Peer { ++client } });
                    if (!slot->peer.greet(keys))
                        slot = None();
                    break;
                }
        }
        return true;
    }

    auto drive(Context &cx) -> bool {
        if (!wake)
            wake = Some(signal->wake.notified());
        if (rstd::future::poll(*wake, cx).is_ready()) {
            wake = None();
            cx.waker().wake_by_ref();
        }
        if (signal->stopped.load() || !accept(cx))
            return false;
        Option<Instant> next;
        const auto now = Instant::now();
        for (auto &slot : peers) {
            if (!slot)
                continue;
            if (!slot->peer.poll(slot->stream, cx, keys, sender, signal)) {
                slot->peer.close(disconnected);
                slot = None();
            } else
                slot->peer.deadline(next, now);
        }
        if (next != deadline) {
            timer = None();
            deadline = next;
            if (next)
                timer = Some(async::sleep(*next > now ? *next - now : Duration {}));
        }
        if (timer && rstd::future::poll(*timer, cx).is_ready()) {
            deadline = None();
            timer = None();
            cx.waker().wake_by_ref();
        }
        return true;
    }

    using Output = void;
    auto poll(mut_ref<Server> self, Context &cx) -> rstd::task::Poll<void> {
        if (self->drive(cx))
            return rstd::task::Poll<void>::Pending();
        self->signal->stopped.store(true);
        for (auto &slot : self->peers)
            if (slot) {
                if (self->signal->flush.load())
                    slot->peer.finish(slot->stream, self->sender);
                slot->peer.close(self->disconnected);
            }
        return rstd::task::Poll<void>::Ready();
    }
};
}

class Transport {
#if defined(__linux__) && !defined(__ANDROID__)
    local::UnixFiles files_;
#endif
    Option<rstd::sync::Arc<local::Signal>> signal_;
    Option<rstd::thread::JoinHandle<void>> worker_;

    template <class Listener>
    auto launch(Listener listener, local::Credentials keys, UiSender<Request> sender, UiSender<Serial> disconnected)
        -> Result<empty, String> {
        auto runtime = rstd::async::RuntimeBuilder::current_thread().enable_all().build();
        auto wake = rstd::async::Notify::make();
        if (!runtime || !wake)
            return Err("could not initialize the async runtime"_Str);
        signal_ = Some(rstd::sync::Arc<local::Signal>::make(wake.unwrap()));
        auto spawned = rstd::thread::spawn([runtime = runtime.unwrap(), listener = rstd::move(listener), keys = rstd::move(keys), sender = rstd::move(sender), disconnected = rstd::move(disconnected), signal = signal_->clone()]() mutable {
            runtime.block_on(local::Server<Listener> { rstd::move(listener), rstd::move(keys), rstd::move(sender), rstd::move(disconnected), rstd::move(signal) });
        });
        if (spawned.is_err())
            return Err("could not start the Vui I/O thread"_Str);
        worker_ = Some(spawned.unwrap());
        return Ok(empty {});
    }

  public:
    Transport() = default;
    Transport(const Transport &) = delete;
    auto operator=(const Transport &) -> Transport & = delete;
    ~Transport() { stop(); }

    auto start(const Options &options, UiSender<Request> sender, UiSender<Serial> disconnected)
        -> Result<empty, String> {
        if (worker_)
            return Err("already listening"_Str);
        if (bool(options.socket) == bool(options.port) || options.port > 65535)
            return Err("expected one socket path or a TCP port from 1 to 65535"_Str);
        if ((!options.port && (options.token || options.inspect_token)) || (!options.inspect && options.inspect_token))
            return Err("TCP keys require the corresponding TCP endpoint permission"_Str);
        local::Credentials keys { .write = options.write };
        if (options.port) {
            auto loaded = keys.load_tcp(options.inspect, options.token, options.inspect_token);
            if (!loaded)
                return Err(loaded.unwrap_err());
            auto listener = rstd::net::TcpListener::bind(rstd::net::SocketAddr::ipv4_loopback(u16(options.port)));
            if (!listener)
                return Err(rstd::format("could not listen on 127.0.0.1:{}", options.port));
            return launch(local::TcpListener { listener.unwrap() }, rstd::move(keys), rstd::move(sender), rstd::move(disconnected));
        }
#if defined(__linux__) && !defined(__ANDROID__)
        auto listener = local::UnixListener::bind(options.socket, files_, keys, options.inspect);
        if (!listener)
            return Err(listener.unwrap_err());
        return launch(listener.unwrap(), rstd::move(keys), rstd::move(sender), rstd::move(disconnected));
#else
        return Err("use a TCP port on this platform"_Str);
#endif
    }

    void stop(bool flush = false) {
        if (worker_) {
            (*signal_)->flush.store(flush);
            (*signal_)->stopped.store(true);
            (*signal_)->notify();
            (void)rstd::move(*worker_).join();
            worker_ = None();
        }
        signal_ = None();
#if defined(__linux__) && !defined(__ANDROID__)
        files_.remove();
#endif
    }
};
} // namespace vui::debug
