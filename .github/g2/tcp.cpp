// TEMPORARY (ci_gate G2): a writer whose peer stopped reading stands still.
// How long after that does Windows still take more data from it?
#include <asio.hpp>
#include <chrono>
#include <cstdio>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>
using namespace std::chrono;
using tcp = asio::ip::tcp;
int main()
{
    // The peer reads one frame and answers it first, as in the tests; rcv: SO_RCVBUF of the peer, 0 = the default.
    for (const int rcv : {0}) {
        std::vector<std::thread> threads;
        std::mutex mutex;
        int moved = 0, total = 0;
        std::vector<long long> gaps;
        size_t low = SIZE_MAX, high = 0;
        for (int k = 0; k < 40; ++k) {
            threads.emplace_back([&, k] {
                std::this_thread::sleep_for(milliseconds(97 * k));
                for (int round = 0; round < 3; ++round) {
                    asio::io_context io;
                    tcp::acceptor acceptor(io, {asio::ip::address_v4::loopback(), 0});
                    if (rcv) { acceptor.set_option(asio::socket_base::receive_buffer_size(rcv)); }
                    tcp::socket client(io), server(io);
                    client.connect(acceptor.local_endpoint());
                    acceptor.accept(server);
                    client.set_option(tcp::no_delay(true));
                    server.set_option(tcp::no_delay(true));
                    std::vector<char> frame(271);
                    asio::write(client, asio::buffer(frame, 40));
                    asio::read(server, asio::buffer(frame, 40));
                    asio::write(server, asio::buffer(frame, 40));
                    asio::read(client, asio::buffer(frame, 40));
                    size_t frames = 0;
                    auto last = steady_clock::now();
                    std::vector<long long> late;
                    std::function<void()> write = [&] {
                        asio::async_write(client, asio::buffer(frame), [&](auto ec, size_t) {
                            if (ec) { return; }
                            ++frames;
                            const auto now = steady_clock::now();
                            const auto gap = duration_cast<milliseconds>(now - last).count();
                            if (gap >= 100) { late.push_back(gap); }
                            last = now;
                            write();
                        });
                    };
                    write();
                    io.run_for(seconds(12));
                    std::lock_guard lock(mutex);
                    ++total;
                    moved += !late.empty();
                    gaps.insert(gaps.end(), late.begin(), late.end());
                    low = std::min(low, frames);
                    high = std::max(high, frames);
                }
            });
        }
        for (auto &t : threads) { t.join(); }
        std::printf("RESULT blocked writer, receive buffer %d: %d of %d moved again after 100 ms or more; %zu..%zu frames; gaps ms:",
                    rcv, moved, total, low, high);
        for (const auto g : gaps) { std::printf(" %lld", g); }
        std::printf("\n");
        std::fflush(stdout);
    }
}
