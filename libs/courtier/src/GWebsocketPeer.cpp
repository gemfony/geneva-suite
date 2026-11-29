/********************************************************************************
 *
 * This file is part of the Geneva library collection. The following license
 * applies to this file:
 *
 * ------------------------------------------------------------------------------
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *    http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 * ------------------------------------------------------------------------------
 *
 * Note that other files in the Geneva library collection may use a different
 * license. Please see the licensing information in each file.
 *
 ********************************************************************************
 *
 * See the NOTICE file in the top-level directory of the Geneva library
 * collection for a list of contributors and copyright information.
 *
 ********************************************************************************/

#include "courtier/transport/GWebsocketPeer.hpp"

// Standard headers go here
#include <cstdint>
#include <tuple>
#include <utility>

// Boost headers go here
#include <boost/asio/buffer.hpp>
#include <boost/asio/dispatch.hpp>
#include <boost/asio/execution/outstanding_work.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/prefer.hpp>
#include <boost/asio/strand.hpp>

// Geneva headers go here
#include "common/GCommonEnums.hpp"
#include "common/GLogger.hpp"

namespace Gem::Common {
/** @brief The names of beast's control frames, for the log (see enum_names_v) */
template <>
inline constexpr auto enum_names_v<boost::beast::websocket::frame_type> =
    std::to_array<std::pair<boost::beast::websocket::frame_type, std::string_view>>(
        {{boost::beast::websocket::frame_type::close, "close"},
         {boost::beast::websocket::frame_type::ping, "ping"},
         {boost::beast::websocket::frame_type::pong, "pong"}}
    );
} /* namespace Gem::Common */

namespace Gem::Courtier::Consumers {

namespace {

using boost::beast::websocket::close_code;
using boost::beast::websocket::stream_base;
using boost::system::error_code;

/** @brief Beast's time limits for a ping interval: the idle limit and the limit on both handshakes
 *  are twice the interval, with keep-alive pings; an interval of zero leaves only the handshakes
 *  bounded. */
stream_base::timeout limitsFor(std::chrono::milliseconds ping_interval) {
    const bool keep_alive = ping_interval > std::chrono::milliseconds::zero();
    const stream_base::duration idle_limit = 2 * ping_interval;
    return stream_base::timeout{
        .handshake_timeout =
            keep_alive ? idle_limit : stream_base::duration{GWEBSOCKETHANDSHAKETIMEOUT},
        .idle_timeout = keep_alive ? idle_limit : stream_base::none(),
        .keep_alive_pings = keep_alive
    };
}

/** @brief The websocket close code of a close; the same at both ends.
 *  @param how What the close says @return The code that says it */
close_code codeFor(GPeerClose how) {
    switch(how) {
    case GPeerClose::NORMAL:
        return close_code::normal;
    case GPeerClose::ERROR:
        return close_code::internal_error;
    case GPeerClose::RUN_ENDED:
        return static_cast<close_code>(GCONSUMERCLOSECODERUNENDED);
    }
    return close_code::normal;
}

/** @brief @param code A received websocket close code @return What it says; no code at all, or a
 *  regular one, says NORMAL, a code of a failure (Beast's own closes among them) ERROR */
GPeerClose closeFor(std::uint16_t code) {
    if(code == GCONSUMERCLOSECODERUNENDED) {
        return GPeerClose::RUN_ENDED;
    }
    if(code == close_code::normal || code == close_code::none) {
        return GPeerClose::NORMAL;
    }
    return GPeerClose::ERROR;
}

} /* anonymous namespace */

/******************************************************************************/
/**
 * Takes over a connected TCP socket and configures the websocket stream on it.
 *
 * @param socket The connected socket; its executor must serialize the handlers it runs
 * @param options How this end is set up
 * @param handler_executor Where the role's handlers run (on a strand of it); empty: on the socket's
 *        executor
 * @param host The server's name for the websocket handshake on the client's end; empty on the
 *        server's end
 */
GWebsocketPeer::GWebsocketPeer(
    socket_type socket,
    GOptions options,
    const boost::asio::any_io_executor &handler_executor,
    std::string host
)
  : ws_(std::move(socket))
  , options_(std::move(options))
  , host_(std::move(host))
  , io_executor_(ws_.get_executor())
  , handler_strand_(
        handler_executor ? boost::asio::any_io_executor(boost::asio::make_strand(handler_executor))
                         : io_executor_
    )
  , owner_work_(
        boost::asio::prefer(handler_strand_, boost::asio::execution::outstanding_work_t::tracked)
    )
  , close_timer_(io_executor_) {
    this->configure_();
}

/******************************************************************************/
/**
 * Sets the stream options: fragmenting (so control frames are delivered in time), the write buffer,
 * Beast's time limits, no limit on the size of a message, the frame type, and what happens on a
 * control frame: its arrival is noted (for the log when the idle limit expires), and it is logged
 * if that was asked for. The callback runs inside the peer's read, on the socket's executor.
 */
void GWebsocketPeer::configure_() {
    ws_.auto_fragment(true);
    ws_.write_buffer_bytes(GWEBSOCKETWRITEBUFFERBYTES);
    ws_.set_option(limitsFor(options_.pingInterval));
    ws_.read_message_max(GWEBSOCKETMAXMESSAGEBYTES);
    ws_.binary(options_.mode == Gem::Common::serializationMode::GEM_BINARY);

    ws_.control_callback([this](
                             boost::beast::websocket::frame_type kind,
                             [[maybe_unused]] boost::beast::string_view payload
                         ) {
        last_inbound_ = std::chrono::steady_clock::now();
        if(kind == boost::beast::websocket::frame_type::close) {
            close_received_ = true;
        }
        if(options_.verboseControlFrames) {
            GEM_LOGGER << options_.name << " has received a " << Gem::Common::enumName(kind)
                       << " frame" << '\n'
                       << GEM_LOGGING;
        }
    });
}

/******************************************************************************/
/**
 * Installs the handlers and begins this end's websocket handshake on the socket's executor (the
 * server's end waits for the client's, the client's end performs it). Nagle's algorithm is
 * switched off first; the messages are small and wait for one another. A close() after this call
 * is ordered after the handshake's beginning (both are posted to the socket's executor).
 *
 * @param handlers What the role wants to be told
 */
void GWebsocketPeer::start(GPeerHandlers handlers) {
    handlers_ = std::move(handlers);
    boost::asio::post(io_executor_, [self = this->shared_from_this()] {
        if(self->finished_) {
            return;
        }
        error_code ignored;
        std::ignore =
            self->ws_.next_layer().set_option(boost::asio::ip::tcp::no_delay(true), ignored);
        if(self->host_.empty()) {
            self->ws_.async_accept([self](const error_code &ec) { self->handshakeDone_(ec); });
        }
        else {
            self->ws_.async_handshake(self->host_, "/", [self](const error_code &ec) {
                self->handshakeDone_(ec);
            });
        }
    });
}

/******************************************************************************/
/**
 * Called when either handshake has completed: the end opens here, on the socket's executor. Unless
 * the role has asked for the close by then, the read that stays outstanding for the rest of the
 * connection starts at once, and the role is told of the open on its strand -- at once if that is
 * the socket's executor, else as soon as the strand runs. Reading does not wait for the role: on a
 * server the strand is on the session pool, whose threads may all be busy (encoding a large item,
 * say) for longer than the idle limit, and an end that read nothing meanwhile would leave the other
 * end's pings unanswered until the other end gives up (GPeerI.hpp, rule 2). Since what is read is
 * delivered, the role is told of the open and of every message read before its close has gone out,
 * also when it asks for the close before onOpen has run (rule 6). A role that asked for the close
 * before the open is told nothing but the end (rule 1): no read is started, as what it read could
 * reach no role, and the close goes out (Beast's close operation reads what follows).
 *
 * @param ec The outcome of the handshake
 */
void GWebsocketPeer::handshakeDone_(const error_code &ec) {
    if(finished_) {
        return;
    }
    if(ec) {
        this->finish_(ec);
        return;
    }
    open_ = true;
    last_inbound_ = std::chrono::steady_clock::now();
    if(closing_) {
        // A close requested while the handshake was under way: the role is told nothing but the
        // end (rule 1), and nothing is read for it; Beast's close reads from here
        this->closeWhenSent_();
        return;
    }
    if(close_requested_.load()) {
        // close() was called before the open, and its beginClose_() is on its way here: as above,
        // nothing is read and the role is told nothing but the end (rule 1)
        return;
    }
    this->read_();
    // Posted from here, before any message: onOpen precedes every onMessage on the strand (rule 1)
    boost::asio::dispatch(handler_strand_, [self = this->shared_from_this()] {
        if(self->handlers_.onOpen) {
            self->handlers_.onOpen();
        }
    });
}

/******************************************************************************/
/** Starts the next read. Exactly one read is outstanding while the connection is open. */
void GWebsocketPeer::read_() {
    const auto self = this->shared_from_this();
    ws_.async_read(incoming_, [self](const error_code &ec, [[maybe_unused]] std::size_t n_bytes) {
        self->readDone_(ec);
    });
}

/******************************************************************************/
/**
 * Called when a read has completed: hands the message to the role's strand and reads on at once, so
 * that the keep-alive goes on while the role works on the message. Reading pauses only while the
 * role has GWEBSOCKETMAXUNHANDLEDMESSAGES messages still to handle, and ends once the close frame
 * has been sent (Beast reads the other end's close itself). An error ends the connection; this is
 * also where an expired idle limit and the other end's close arrive. A message that arrives after
 * close() was called is handed on as well (GPeerI.hpp, rule 6): the other end sent it before it
 * knew of the close. The role decides what a late message means.
 *
 * @param ec The outcome of the read
 */
void GWebsocketPeer::readDone_(const error_code &ec) {
    if(ec) {
        this->finish_(ec);
        return;
    }

    last_inbound_ = std::chrono::steady_clock::now();
    std::string message = boost::beast::buffers_to_string(incoming_.data());
    incoming_.consume(incoming_.size());
    if(unhandled_.fetch_add(1) + 1 >= GWEBSOCKETMAXUNHANDLEDMESSAGES) {
        read_paused_ = true;
    }
    boost::asio::post(
        handler_strand_,
        [self = this->shared_from_this(), message = std::move(message)] mutable {
            self->deliver_(message);
        }
    );

    if(not finished_ && not close_sent_ && not read_paused_) {
        this->read_();
    }
}

/******************************************************************************/
/**
 * On the handler strand: hands one message to the role (also after close(), see readDone_(); the
 * role has been told of the open before, handshakeDone_()), and lets reading go on if it waited for
 * the role.
 *
 * @param message The message, as it arrived
 */
void GWebsocketPeer::deliver_(std::string &message) {
    if(handlers_.onMessage) {
        handlers_.onMessage(std::move(message));
    }
    if(unhandled_.fetch_sub(1) == GWEBSOCKETMAXUNHANDLEDMESSAGES) {
        boost::asio::post(io_executor_, [self = this->shared_from_this()] {
            self->resumeReading_();
        });
    }
}

/******************************************************************************/
/** On the socket's executor: reads on after a pause, if the connection is still open. */
void GWebsocketPeer::resumeReading_() {
    if(read_paused_ && not finished_ && not close_sent_) {
        read_paused_ = false;
        this->read_();
    }
}

/******************************************************************************/
/**
 * Queues a message on the socket's executor and starts writing if no write is outstanding. A message
 * handed over after close() is dropped; one handed over before the handshake has completed is
 * dropped too.
 *
 * @param message The complete message to send
 */
void GWebsocketPeer::send(GMessage message) {
    if(close_requested_.load()) {
        return;
    }
    boost::asio::post(
        io_executor_,
        [self = this->shared_from_this(), message = std::move(message)] mutable {
            if(self->closing_ || not self->open_ || not message) {
                return;
            }
            self->write_queue_.push_back(std::move(message));
            self->pump_();
        }
    );
}

/******************************************************************************/
/** Writes the next queued message, unless a write is outstanding or the connection is over. When
 *  the queue has run empty during a close, the close frame goes out. */
void GWebsocketPeer::pump_() {
    if(writing_ || finished_ || close_sent_) {
        return;
    }
    if(write_queue_.empty()) {
        if(closing_) {
            this->closeWhenSent_();
        }
        return;
    }
    writing_ = true;
    outgoing_ = std::move(write_queue_.front());
    write_queue_.pop_front();

    const auto self = this->shared_from_this();
    ws_.async_write(
        boost::asio::buffer(*outgoing_),
        [self](const error_code &ec, [[maybe_unused]] std::size_t n_bytes) { self->writeDone_(ec); }
    );
}

/******************************************************************************/
/**
 * Called when a write has completed: continues with the next queued message (or the close frame).
 * An error ends the connection.
 *
 * @param ec The outcome of the write
 */
void GWebsocketPeer::writeDone_(const error_code &ec) {
    writing_ = false;
    outgoing_.reset();
    if(ec) {
        this->finish_(ec);
        return;
    }
    this->pump_();
}

/******************************************************************************/
/**
 * Closes the connection in the regular way. The work is posted to the socket's executor after the
 * messages handed to send() before, so this may be called from any thread, and from inside one of
 * the peer's handlers. From this call on no message is accepted any more; what the peer reads until
 * its close frame has gone out is still delivered (readDone_()).
 *
 * @param how What the other end is told
 */
void GWebsocketPeer::close(GPeerClose how) {
    if(close_requested_.exchange(true)) {
        return;
    }
    boost::asio::post(io_executor_, [self = this->shared_from_this(), how] {
        self->beginClose_(how);
    });
}

/******************************************************************************/
/**
 * Begins the close: nothing is queued any more, and the close frame goes out once what was queued
 * before has been written (closeWhenSent_()). The wait is bounded by the handshake limit: a peer
 * whose other end no longer reads is ended then, FAILED (finish_()). Without a connection to close (the handshake
 * failed, or the connection is over) the peer is ended at once. During the handshake the server's
 * end waits for it, so that the client still hears what the close says (the end of the run); the
 * client's end ends at once and reports FAILED (it never opened): nothing has been said on the
 * connection yet, and a client that halts while its server does not answer does not wait for the
 * handshake limit. A close asked for after the other end's close has been read changes nothing:
 * the connection ends as closed there.
 *
 * @param how What the other end is told
 */
void GWebsocketPeer::beginClose_(GPeerClose how) {
    if(closing_ || finished_) {
        return;
    }
    if(close_received_) {
        // The other end's close has been read (Beast answers it within the read in progress), and
        // that read ends the connection as CLOSED_THERE, with what that close said: the first
        // close decides, and this one adds nothing. Without this a close() that arrived between
        // Beast's answer and the read's end reported CLOSED_HERE and lost the other end's word
        // (GCourtierWebsocketPeerTests, "the other end's close is answered before the role is told
        // of the open", red under ThreadSanitizer once in many runs; the order of the posted close
        // and of Beast's completion cannot be forced from outside, so no test pins it every time).
        return;
    }
    closing_ = true;
    local_close_ = true;
    close_how_ = how;

    if(not open_ && not ws_.next_layer().is_open()) {
        this->finish_({});
        return;
    }
    if(not open_ && not host_.empty()) {
        this->finish_(boost::asio::error::operation_aborted); // the client's end, see above
        return;
    }

    close_timer_.expires_after(limitsFor(options_.pingInterval).handshake_timeout);
    close_timer_.async_wait([self = this->shared_from_this()](const error_code &ec) {
        if(not ec && not self->close_sent_) {
            // Open: what was queued could not be written in time (FAILED). Not open: the handshake
            // has not completed within its limit -- a handshake that ran out of time, as Beast
            // reports it.
            self->finish_(self->open_ ? error_code{} : error_code{boost::beast::error::timeout});
        }
    });

    if(open_) {
        this->pump_();
    }
}

/******************************************************************************/
/** Sends the close frame: the write queue is empty and no write is outstanding. Beast bounds the
 *  close handshake by the handshake limit. From here on Beast reads the connection itself, and
 *  discards the messages that arrive before the other end's close frame: the peer cannot hand
 *  them on (GPeerI.hpp, rule 6). How the close handshake ends decides nothing: this end began the
 *  close, and reports CLOSED_HERE (finish_()). */
void GWebsocketPeer::closeWhenSent_() {
    if(close_sent_ || finished_ || writing_ || not write_queue_.empty()) {
        return;
    }
    close_sent_ = true;
    close_timer_.cancel();
    const auto self = this->shared_from_this();
    ws_.async_close(codeFor(close_how_), [self](const error_code &ec) {
        // Beast's close operation reads the other end's close frame without the control callback:
        // a close handshake that completed has read it, and one that ended with an error may have
        // (its code is then known). What it said is reported either way (finish_()).
        if(not ec || self->ws_.reason().code != close_code::none) {
            self->close_received_ = true;
        }
        self->close_error_ = ec;
        self->finish_({});
    });
}

/******************************************************************************/
/**
 * Ends the connection at once, without a close handshake. For a caller on the socket's executor, or
 * one whose io context no longer runs -- but not from inside one of the peer's handlers: the
 * handlers are dropped here, and with them possibly the object the calling handler belongs to.
 * A handler that wants the connection gone calls close().
 */
void GWebsocketPeer::abort() {
    close_requested_.store(true);
    closing_ = true;
    local_close_ = true;
    this->finish_({}, /*report_inline=*/true);
}

/******************************************************************************/
/** @return The strand all handlers of this peer run on (to post work that came from elsewhere) */
boost::asio::any_io_executor GWebsocketPeer::executor() {
    return handler_strand_;
}

/******************************************************************************/
/**
 * Takes the ping interval the server named in its HELLO (GPeerI::setKeepAlive()): on the socket's
 * executor, Beast's time limits are set for it, and the interval is kept for this end's close
 * timer and log. Beast only stores the limits (it arms its timer when a read starts, and re-arms it
 * when it fires), so the new limits hold from its next timer event or the next read on; until then
 * the old ones do. An end that has finished keeps its limits off.
 *
 * @param interval The ping interval (0: no idle limit)
 */
void GWebsocketPeer::setKeepAlive(std::chrono::milliseconds interval) {
    boost::asio::post(io_executor_, [self = this->shared_from_this(), interval] {
        if(self->finished_) {
            return;
        }
        self->options_.pingInterval = interval;
        self->ws_.set_option(limitsFor(interval));
    });
}

/******************************************************************************/
/**
 * The end of the connection, whatever led to it. Runs its body once: switches Beast's time limits
 * off (Beast leaves its timer armed after a failed read, which would keep the io context busy),
 * closes the socket, and tells the role on its strand -- after the messages handed to it before,
 * which it may still handle. abort() has the role told at once instead: no handler runs then.
 *
 * Why it ended: CLOSED_HERE if this end began the close (and the connection had opened, or nothing
 * failed), however the close handshake ended (GPeerI.hpp, rule 6; abort() among them, see
 * GPeerI::abort()) -- unless its close frame had not gone out yet: then what was queued may not
 * have been written, and the end is FAILED (the close limit ran out, or a write failed) or SILENT
 * (the idle limit ran out); CLOSED_THERE if the other end's close frame arrived, whatever became of the
 * TCP connection after it; SILENT if a time limit expired on a connection that was open; FAILED
 * for any other error -- a handshake that failed or ran out of time among them, also when a close had been
 * asked for while it was under way (rule 1: a peer that cannot be opened reports FAILED).
 *
 * @param cause The error that ended it; none if this end began the close
 * @param report_inline Whether the role is told here and now (abort()) instead of on its strand
 */
// NOLINTNEXTLINE(readability-function-size) -- one decision of why the connection ended, in the order of the comment above
void GWebsocketPeer::finish_(const error_code &cause, bool report_inline) {
    if(finished_) {
        if(report_inline) {
            // a report posted before may never run: its context has stopped. It says what was
            // found then (report_() tells the role once).
            this->report_(end_, end_how_, end_detail_);
        }
        return;
    }
    finished_ = true;
    closing_ = true;
    close_timer_.cancel();
    write_queue_.clear();

    if(cause == boost::beast::error::timeout && open_ && not close_received_) {
        // Which end gave up, and after how much silence: the other end is either gone, or it could
        // not answer a ping in time because its executor was busy (with a large message, say).
        const auto silent_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - last_inbound_
        );
        GEM_LOGGER << options_.name << ": the idle limit of " << (2 * options_.pingInterval).count()
                   << " ms has expired; the last complete message or control frame of the other end"
                   << " arrived " << silent_ms.count() << " ms ago" << '\n'
                   << GEM_LOGGING;
    }

    ws_.set_option(
        stream_base::timeout{
            .handshake_timeout = stream_base::none(),
            .idle_timeout = stream_base::none(),
            .keep_alive_pings = false
        }
    );

    if(ws_.next_layer().is_open()) {
        error_code ignored; // the other end may be gone already
        std::ignore = ws_.next_layer().shutdown(socket_type::shutdown_both, ignored);
        std::ignore = ws_.next_layer().close(ignored);
    }

    // The other end's close is its close, also if the end of the TCP connection then failed or
    // timed out: it did say that it closes. This end's close is a regular one only if its close
    // frame went out: before, what was queued may not have been written (GPeerI.hpp, rule 6).
    const bool unsent =
        local_close_ && open_ && not close_sent_ && not close_received_ && not report_inline;
    GPeerEnd end = GPeerEnd::FAILED;
    if(local_close_ && (open_ || not cause) && not unsent) {
        end = GPeerEnd::CLOSED_HERE;
    }
    else if(close_received_) {
        end = GPeerEnd::CLOSED_THERE;
    }
    else if(cause == boost::beast::error::timeout && open_) {
        end = GPeerEnd::SILENT; // a handshake that ran out of time stays FAILED
    }
    const GPeerClose how = close_received_ ? closeFor(ws_.reason().code) : GPeerClose::NORMAL;
    std::string detail = cause.message();
    if(end == GPeerEnd::CLOSED_HERE) {
        detail = "closed by this end";
        if(report_inline) {
            detail += " (aborted)";
        }
        else if(close_error_) {
            detail += " (" + close_error_.message() + ")";
        }
    }
    else if(unsent && not cause) {
        detail = "closed by this end (what was queued could not be written in time)";
    }
    else if(end == GPeerEnd::CLOSED_THERE) {
        detail = "closed by the other end";
    }
    end_ = end;
    end_how_ = how;
    end_detail_ = detail;
    if(report_inline) {
        this->report_(end, how, detail);
    }
    else {
        boost::asio::post(
            handler_strand_,
            [self = this->shared_from_this(), end, how, detail = std::move(detail)] {
                self->report_(end, how, detail);
            }
        );
    }
}

/******************************************************************************/
/**
 * On the handler strand (or, from abort(), where no handler runs): tells the role that the
 * connection is over, once, drops the handlers and with them this peer's hold on the role, and
 * lets go of the handler context.
 *
 * @param end Why the connection ended
 * @param how What the other end's close said
 * @param detail Words about it, for the log
 */
void GWebsocketPeer::report_(GPeerEnd end, GPeerClose how, const std::string &detail) {
    GPeerHandlers handlers = std::move(handlers_);
    handlers_ = GPeerHandlers{};
    if(handlers.onClosed) {
        handlers.onClosed(end, how, detail);
    }
    owner_work_ = {};
}

/******************************************************************************/

} /* namespace Gem::Courtier::Consumers */
