#pragma once

/// The DriveLink end of the aux link for tests that drive a LinkSlave: it
/// builds the request transfers, decodes the replies and pumps the mailbox.
/// How a transfer reaches the slave is the derived master's (`run`): a direct
/// call or a FakeBus.

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

#include <doctest.h>

#include "drivelink/aux_common/link_slave.hpp"
#include "drivelink/protocol/aux_link/session.hpp"

namespace aux_test {

using namespace drivelink::aux_common;
namespace link = drivelink::protocol::aux_link;

inline std::vector<uint8_t> encoded(const link::ConfigureRequest &cfg)
{
    std::vector<uint8_t> bytes(link::kMaxConfigureBytes);
    bytes.resize(link::encodeConfigureRequest(cfg, bytes.data(), bytes.size()));
    REQUIRE_FALSE(bytes.empty());
    return bytes;
}

inline std::vector<uint8_t> encoded(const link::StartRequest &start)
{
    std::vector<uint8_t> bytes(8);
    bytes.resize(link::encodeStartRequest(start, bytes.data(), bytes.size()));
    REQUIRE_FALSE(bytes.empty());
    return bytes;
}

struct LinkMaster {
    link::Transport transport;
    uint8_t node_id;
    link::Layout layout;
    uint16_t epoch = 0;
    uint8_t cyc_seq = 0;
    uint8_t mbx_seq = 0;
    link::MailboxEndpoint mailbox;
    bool next_packed = false; ///< the last command announced a mailbox exchange
    uint32_t mbx_errors = 0;  ///< packed mailbox replies that failed to decode
    int request_limit = 250;  ///< transfers `request` runs before it gives up

    struct Reply {
        link::FrameHeader cyc_header;
        link::CyclicState state;
        link::Image image = link::Image::Configured;
        link::FrameError cyc_err = link::FrameError::Short;
        bool had_mbx = false;
        link::FrameHeader mbx_header;
        link::Fragment mbx_frag;
        link::FrameError mbx_err = link::FrameError::None;
    };

    /// One transfer with `cmd` (its epoch and mailbox flag filled in) and its reply.
    virtual Reply run(const link::CyclicCommand &cmd, bool announce_mbx) = 0;

    /// Send one mailbox request and run transfers, `base` on each, until the
    /// response arrived and its acknowledgement went out.
    bool request(uint8_t req_id, const uint8_t *body, size_t len, uint8_t &resp_id, std::vector<uint8_t> &resp_body,
                 const link::CyclicCommand &base = {})
    {
        REQUIRE(mailbox.send(req_id, body, len));
        bool got = false;
        for (int i = 0; i < request_limit; ++i) {
            const Reply r = run(base, mailbox.wantsExchange() || !got);
            if (messageArrived(r)) {
                resp_id = mailbox.messageId();
                resp_body.assign(mailbox.message(), mailbox.message() + mailbox.messageBytes());
                mailbox.release();
                got = true;
            }
            if (got && !mailbox.wantsExchange() && !next_packed && r.cyc_err == link::FrameError::None &&
                (r.state.status & link::status_flag::kMailboxPending) == 0U) {
                return true;
            }
        }
        return got;
    }

    /// `request`, which must get an answer: returns the response id, its body in `answer`.
    uint8_t ask(uint8_t req_id, std::span<const uint8_t> body, std::vector<uint8_t> &answer,
                const link::CyclicCommand &base = {})
    {
        uint8_t resp_id = 0;
        REQUIRE(request(req_id, body.data(), body.size(), resp_id, answer, base));
        return resp_id;
    }

    link::Hello hello()
    {
        std::vector<uint8_t> answer;
        REQUIRE(ask(link::msg::kHelloRequest, {}, answer) == link::msg::kHelloResponse);
        link::Hello hello;
        REQUIRE(link::decodeHello(answer.data(), answer.size(), hello));
        return hello;
    }

    /// CONFIGURE; returns the response id, its body in `answer`.
    uint8_t configure(const link::ConfigureRequest &cfg, std::vector<uint8_t> &answer,
                      const link::CyclicCommand &base = {})
    {
        return ask(link::msg::kConfigureRequest, encoded(cfg), answer, base);
    }

    /// CONFIGURE, which the slave must accept.
    void configureAccepted(const link::ConfigureRequest &cfg, const link::CyclicCommand &base = {})
    {
        std::vector<uint8_t> answer;
        REQUIRE(configure(cfg, answer, base) == link::msg::kConfigureResponse);
        link::ConfigureResponse response;
        REQUIRE(link::decodeConfigureResponse(answer.data(), answer.size(), response));
        REQUIRE(response.accepted());
    }

    /// START; returns its result.
    link::StartResult start(uint16_t start_epoch, const link::CyclicCommand &base = {})
    {
        std::vector<uint8_t> answer;
        REQUIRE(ask(link::msg::kStartRequest, encoded(link::StartRequest{start_epoch}), answer, base) ==
                link::msg::kStartResponse);
        link::StartResponse response;
        REQUIRE(link::decodeStartResponse(answer.data(), answer.size(), response));
        CHECK(response.epoch == start_epoch);
        return response.result;
    }

    /// Run transfers with a mailbox exchange each until a whole message has
    /// arrived; the caller reads and releases it. `before(i)` runs ahead of
    /// transfer `i`.
    bool awaitMessage(const link::CyclicCommand &base = {}, int max_ticks = 40,
                      const std::function<void(int)> &before = {})
    {
        for (int i = 0; i < max_ticks; ++i) {
            if (before) {
                before(i);
            }
            if (messageArrived(run(base, true))) {
                return true;
            }
        }
        return false;
    }

    /// The body of the message that arrived, which must be `id`; releases it.
    std::vector<uint8_t> takeMessage(uint8_t id)
    {
        REQUIRE(mailbox.hasMessage());
        CHECK(mailbox.messageId() == id);
        std::vector<uint8_t> body(mailbox.message(), mailbox.message() + mailbox.messageBytes());
        mailbox.release();
        return body;
    }

    /// The same, decoded.
    template <class T>
    T takeMessage(uint8_t id, bool (*decode)(const uint8_t *, size_t, T &))
    {
        const std::vector<uint8_t> body = takeMessage(id);
        T out;
        REQUIRE(decode(body.data(), body.size(), out));
        return out;
    }

    /// `ticks` transfers with a mailbox exchange only where the endpoint still
    /// has something to send, such as the last acknowledgement.
    void flushMailbox(int ticks, const link::CyclicCommand &base = {})
    {
        for (int i = 0; i < ticks; ++i) {
            (void)run(base, mailbox.wantsExchange());
        }
    }

protected:
    LinkMaster(link::Transport t, uint8_t id) : transport(t), node_id(id) {}
    ~LinkMaster() = default;

    struct Transfer {
        std::array<uint8_t, kMaxTransferBytes> bytes{};
        size_t len = 0;
        bool packed = false;    ///< it carries a mailbox frame
        size_t reply_bytes = 0; ///< what the master clocks or reads back
        std::span<const uint8_t> tx() const { return {bytes.data(), len}; }
    };

    /// The transfer for `cmd_in`, with the next mailbox frame if the previous
    /// command announced one.
    Transfer nextTransfer(const link::CyclicCommand &cmd_in, bool announce_mbx)
    {
        Transfer t;
        t.packed = next_packed;
        next_packed = announce_mbx;
        link::CyclicCommand cmd = cmd_in;
        cmd.epoch = epoch;
        if (announce_mbx) {
            cmd.flags = static_cast<uint8_t>(cmd.flags | link::command_flag::kMailboxFollows);
        }
        std::array<uint8_t, link::kMaxCommandFrameBytes> cyc{};
        const size_t cyc_len = link::encodeCommand(layout, node_id, ++cyc_seq, cmd, cyc.data(), cyc.size());
        REQUIRE(cyc_len == layout.commandFrameBytes());

        std::array<uint8_t, link::kMailboxFrameBytes> mbx{};
        std::span<const uint8_t> mbx_span;
        if (t.packed) {
            REQUIRE(link::encodeMailbox(mbx.data(), mbx.size(), {link::Kind::MailboxRequest, node_id, ++mbx_seq},
                                        mailbox.outgoing()) == link::kMailboxFrameBytes);
            mbx_span = mbx;
        }
        t.len = packRequest(transport, layout, {cyc.data(), cyc_len}, mbx_span, t.bytes.data(), t.bytes.size());
        REQUIRE(t.len > 0U);
        t.reply_bytes = transferGeometry(transport, layout).txBytes(t.packed);
        return t;
    }

    /// Decode the reply to a transfer into `out` and pass its fragment to the mailbox.
    void decodeReply(std::span<const uint8_t> rx, bool packed, Reply &out)
    {
        out.cyc_err = link::decodeReply(layout, node_id, rx.data(), rx.size(), out.cyc_header, out.state, out.image);
        if (!packed) {
            return;
        }
        out.had_mbx = true;
        const TransferGeometry geom = transferGeometry(transport, layout);
        out.mbx_err = rx.size() < geom.txBytes(true)
                          ? link::FrameError::Short
                          : link::decodeMailbox(rx.data() + geom.tx_mailbox_offset, link::kMailboxFrameBytes,
                                                link::Kind::MailboxReply, node_id, out.mbx_header, out.mbx_frag);
        if (out.mbx_err == link::FrameError::None) {
            mailbox.incoming(out.mbx_frag);
        } else {
            ++mbx_errors;
        }
    }

private:
    bool messageArrived(const Reply &r) const
    {
        return r.had_mbx && r.mbx_err == link::FrameError::None && mailbox.hasMessage();
    }
};

} // namespace aux_test
