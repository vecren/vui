export module vui.debug:bridge;
import :auth;
#if defined(__linux__) && !defined(__ANDROID__)
import :unix_socket;
#endif
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::debug {
namespace local {
namespace async = rstd::async;

auto read_exact(const auto &stream, mut_ref<u8[]> buffer) -> async::coro<bool> {
    usize offset {};
    while (offset < buffer.len()) {
        auto data = co_await stream.recv(buffer.len() - offset);
        if (!data || data->is_empty())
            co_return false;
        for (auto byte : data->as_slice())
            buffer[offset++] = byte;
    }
    co_return true;
}

auto connect_tcp(u16 port, Secret key, bool inspect) -> async::coro<Option<rstd::net::TcpStream>> {
    auto stream = co_await rstd::net::TcpStream::connect(rstd::net::SocketAddr::ipv4_loopback(port));
    if (!stream)
        co_return None();
    (void)stream->set_nodelay(true);
    Challenge challenge;
    if (!rstd::random::fill_secure(challenge.client.as_mut_slice()) ||
        !(co_await read_exact(*stream, challenge.server.as_mut_slice())))
        co_return None();
    auto tag = challenge.sign(key, false, inspect);
    if (!tag)
        co_return None();
    auto proof = BytesMut::with_capacity(usize(64));
    proof.extend_from_slice(challenge.client.as_slice());
    proof.extend_from_slice(tag->as_slice());
    Secret reply {};
    if (!(co_await stream->send_all(proof.freeze())) || !(co_await read_exact(*stream, reply.as_mut_slice())) ||
        !challenge.verify(key, true, inspect, reply.as_slice()))
        co_return None();
    co_return Some(stream.unwrap());
}

#if defined(__linux__) && !defined(__ANDROID__)
auto authenticate_unix(const char *path, bool inspect) -> async::coro<Option<rstd::net::UnixStream>> {
    Secret key {};
    auto stream = connect_unix(path, inspect, key);
    if (!stream || !(co_await stream->send_all(Bytes::copy_from_slice(key.as_slice()))))
        co_return None();
    auto reply = co_await stream->recv(usize(1));
    if (!reply || reply->as_slice() != "+"_bytes)
        co_return None();
    co_return stream;
}
#endif

auto upload(const auto &stream, async::pipe::Receiver input) -> async::coro<bool> {
    for (;;) {
        auto data = co_await input.read(usize(4096));
        if (!data)
            co_return false;
        if (data->is_empty())
            co_return stream.shutdown().is_ok();
        if (!(co_await stream.send_all(data.unwrap())))
            co_return false;
    }
}

auto download(const auto &stream, async::pipe::Sender output) -> async::coro<bool> {
    for (;;) {
        auto data = co_await stream.recv(usize(4096));
        if (!data)
            co_return false;
        if (data->is_empty())
            co_return true;
        if (!(co_await output.write_all(data.unwrap())))
            co_return false;
    }
}

auto relay(auto connection) -> async::coro<int> {
    auto result = co_await async::timeout(async::into_future(rstd::move(connection)), handshake_timeout());
    if (!result || !*result) {
        rstd::io::eprintln("Cannot connect to or authenticate the local Vui endpoint");
        co_return 1;
    }
    auto stream = result.unwrap().unwrap();
    auto input = async::pipe::Receiver::stdin();
    auto output = async::pipe::Sender::stdout();
    if (!input || !output) {
        rstd::io::eprintln("Expected MCP input and output pipes");
        co_return 1;
    }
    auto replies = async::into_future(download(stream, output.unwrap()));
    auto first = co_await async::select(async::into_future(upload(stream, input.unwrap())), rstd::future::by_ref(replies));
    if (first.is_right())
        co_return rstd::move(first).unwrap_right() ? 0 : 1;
    // EOF on stdin closes only the request direction. Keep draining pending replies.
    if (!rstd::move(first).unwrap_left())
        co_return 1;
    co_return (co_await rstd::move(replies)) ? 0 : 1;
}

auto bridge(auto connection) -> int {
    auto runtime = async::RuntimeBuilder::current_thread().enable_all().build();
    if (!runtime) {
        rstd::io::eprintln("Cannot initialize the async runtime");
        return 1;
    }
    return runtime->block_on(relay(rstd::move(connection)));
}
}

export auto mcp_stdio(u16 port, bool inspect = false) -> int {
    auto key = local::tcp_key(inspect);
    if (!key) {
        rstd::io::eprintln("{}", key.unwrap_err().as_str());
        return 1;
    }
    return local::bridge(local::connect_tcp(port, key.unwrap(), inspect));
}

#if defined(__linux__) && !defined(__ANDROID__)
export auto mcp_stdio(const char *path, bool inspect = false) -> int {
    return local::bridge(local::authenticate_unix(path, inspect));
}
#endif
}
