#pragma once
#include "doctest.h"
#include "drivelink/protocol/core_codec.hpp"
#include "drivelink/protocol/framing.hpp"
#include "drivelink/session.hpp"

#include <array>
#include <asio.hpp>
#include <exception>
#include <functional>
#include <stdexcept>
#include <string>
#include <thread>

// The device's side of a TCP connection to the SDK, scripted by a test.
namespace drivelink_test
{
using Socket = asio::ip::tcp::socket;

struct Packet
{
    uint8_t type;
    drivelink::Bytes payload;
};

inline Packet readPacket(Socket &socket)
{
    std::array<uint8_t, 7> header{};
    asio::read(socket, asio::buffer(header));
    const auto size = static_cast<size_t>(header[4]) + (static_cast<size_t>(header[5]) << 8);
    if (size > 1024) { throw std::runtime_error("bad test request"); }
    drivelink::Bytes payload(size + 2);
    asio::read(socket, asio::buffer(payload));
    payload.resize(size);
    return {header[3], std::move(payload)};
}

inline drivelink::Bytes readFrame(Socket &socket) { return readPacket(socket).payload; }

inline void sendFrame(Socket &socket, uint8_t type, const drivelink::Bytes &payload)
{
    drivelink::Bytes frame(drivelink::protocol::frameSize(payload.size()));
    drivelink::protocol::encodeFrame(frame.data(), frame.size(), type, payload.data(), payload.size());
    asio::write(socket, asio::buffer(frame));
}

// An Ok response to `request`.
inline void answer(Socket &socket, const drivelink::Bytes &request, const drivelink::Bytes &body = {})
{
    drivelink::Bytes data{drivelink::protocol::core_wire::kVersion, request[1], request[2], request[3], 0, 0};
    data.insert(data.end(), body.begin(), body.end());
    sendFrame(socket, drivelink::protocol::defs::msg::kCoreResponse, data);
}

// Accepts one connection and runs the script on it, on its own thread. `error`
// is what ended the script, once join() has returned.
struct Peer
{
    asio::io_context io;
    asio::ip::tcp::acceptor acceptor{io, {asio::ip::address_v4::loopback(), 0}};
    std::exception_ptr error;
    std::thread worker; // The worker writes error, so it starts last.

    explicit Peer(std::function<void(Socket &)> script)
        : worker(
              [this, script = std::move(script)]
              {
                  try
                  {
                      Socket socket(io);
                      acceptor.accept(socket);
                      socket.set_option(asio::ip::tcp::no_delay(true));
                      script(socket);
                  }
                  catch (...)
                  {
                      error = std::current_exception();
                  }
              })
    {
    }
    ~Peer() { join(); }
    Peer(const Peer &) = delete;
    Peer &operator=(const Peer &) = delete;

    void join()
    {
        if (worker.joinable()) { worker.join(); }
    }
    // Joins, then checks that only the SDK closing the connection ended the script.
    void joinClosed()
    {
        join();
        try
        {
            if (error) { std::rethrow_exception(error); }
        }
        catch (const asio::system_error &e)
        {
            CHECK((e.code() == asio::error::eof || e.code() == asio::error::connection_reset));
        }
        catch (const std::exception &e)
        {
            FAIL_CHECK(e.what());
        }
        catch (...)
        {
            FAIL_CHECK("the peer's script failed");
        }
    }
    std::string endpoint() const { return "tcp://127.0.0.1:" + std::to_string(acceptor.local_endpoint().port()); }
};
} // namespace drivelink_test
