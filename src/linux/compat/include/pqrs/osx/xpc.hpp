#pragma once

// Linux Unix Domain Socket + SO_PEERCRED implementation of pqrs::osx::xpc
// Provides full-duplex framed request/reply/message IPC compatible with Karabiner-Elements.

#include <asio.hpp>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <nod/nod.hpp>
#include <optional>
#include <pqrs/dispatcher.hpp>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <system_error>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <vector>

namespace pqrs::osx::xpc {

using peer_id = uint64_t;

enum class errc : int {
  ok = 0,
  not_ready = 1,
  peer_closed = 2,
  message_too_large = 3,
  timeout = 4,
  invalid_configuration = 5,
  io_error = 6,
};

class error_category_impl final : public std::error_category {
public:
  const char* name() const noexcept override { return "pqrs::linux::ipc"; }
  std::string message(int ev) const override {
    switch (static_cast<errc>(ev)) {
      case errc::ok:
        return "ok";
      case errc::not_ready:
        return "not ready";
      case errc::peer_closed:
        return "peer closed";
      case errc::message_too_large:
        return "message too large";
      case errc::timeout:
        return "request timed out";
      case errc::invalid_configuration:
        return "invalid configuration";
      case errc::io_error:
        return "io error";
    }
    return "unknown ipc error";
  }
};

inline const std::error_category& ipc_error_category() noexcept {
  static error_category_impl instance;
  return instance;
}

inline std::error_code make_error_code(errc e) noexcept {
  return std::error_code(static_cast<int>(e), ipc_error_category());
}

class peer_identity final {
public:
  peer_identity(pid_t pid, uid_t euid, gid_t egid)
      : pid_(pid), euid_(euid), egid_(egid) {}

  [[nodiscard]] pid_t get_pid() const noexcept { return pid_; }
  [[nodiscard]] uid_t get_euid() const noexcept { return euid_; }
  [[nodiscard]] gid_t get_egid() const noexcept { return egid_; }

private:
  pid_t pid_;
  uid_t euid_;
  gid_t egid_;
};

struct peer_context final {
  peer_id id{0};
  std::optional<peer_identity> identity;
};

struct reply_token final {
  peer_id peer{0};
  uint64_t correlation_id{0};
};

struct request_context final {
  peer_context peer;
  reply_token reply;
};

enum class listener_recovery_action {
  recreate_listener,
  restart_process,
  correct_configuration,
};

struct listener_recovery_request final {
  std::error_code error;
  listener_recovery_action recommended_action{listener_recovery_action::recreate_listener};
};

enum class client_recovery_action {
  recreate_client,
  correct_configuration,
};

struct client_recovery_request final {
  std::error_code error;
  client_recovery_action recommended_action{client_recovery_action::recreate_client};
};

struct common_parameters_t final {
  std::optional<std::string> signing_requirement;
  size_t max_message_size{256 * 1024};
};

struct listener_parameters_t final {
  std::string service_name;
};

struct listener_options final {
  common_parameters_t common_parameters;
  listener_parameters_t listener_parameters;
};

struct client_parameters_t final {
  std::string service_name;
  bool privileged{false};
};

struct client_options final {
  common_parameters_t common_parameters;
  client_parameters_t client_parameters;
};

namespace detail {

enum class frame_type : uint8_t {
  message = 1,
  request = 2,
  reply = 3,
};

// Wire header: [uint32_t payload_len][uint8_t frame_type][uint64_t correlation_id] = 13 bytes
constexpr size_t frame_header_size = 13;

inline std::string resolve_socket_path(const std::string& service_name, bool privileged) {
  if (!service_name.empty() && service_name[0] == '/') {
    return service_name;
  }

  if (service_name == "org.pqrs.Karabiner-Core-Service.daemon" || privileged) {
    return "/run/karabiner/core_service.sock";
  }

  // Per-user service socket
  std::string runtime_dir;
  if (const char* xdg = std::getenv("XDG_RUNTIME_DIR"); xdg && xdg[0] != '\0') {
    runtime_dir = xdg;
  } else {
    runtime_dir = "/run/user/" + std::to_string(geteuid());
  }

  std::string safe_name = service_name;
  for (char& c : safe_name) {
    if (c == '/' || c == ' ') {
      c = '_';
    }
  }
  return runtime_dir + "/karabiner/" + safe_name + ".sock";
}

inline std::shared_ptr<std::vector<uint8_t>> encode_frame(frame_type type,
                                                          uint64_t correlation_id,
                                                          const std::vector<uint8_t>& payload) {
  auto buf = std::make_shared<std::vector<uint8_t>>(frame_header_size + payload.size());
  uint32_t len = static_cast<uint32_t>(payload.size());
  std::memcpy(buf->data(), &len, 4);
  (*buf)[4] = static_cast<uint8_t>(type);
  std::memcpy(buf->data() + 5, &correlation_id, 8);
  if (!payload.empty()) {
    std::memcpy(buf->data() + frame_header_size, payload.data(), payload.size());
  }
  return buf;
}

inline std::optional<peer_identity> get_socket_peer_identity(int fd) {
  struct ucred cred {};
  socklen_t len = sizeof(cred);
  if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) == 0) {
    return peer_identity(cred.pid, cred.uid, cred.gid);
  }
  return std::nullopt;
}

} // namespace detail

using request_result = std::expected<std::shared_ptr<const std::vector<uint8_t>>, std::error_code>;
using request_completion_t = std::function<void(request_result)>;

//
// listener (Unix domain socket server)
//
class listener final : public pqrs::dispatcher::extra::dispatcher_client {
  pqrs::dispatcher::extra::dispatcher_client_constructor_exception_guard dispatcher_client_constructor_guard_{*this};

public:
  struct async_request_parameters final {
    peer_id id{0};
    std::shared_ptr<const std::vector<uint8_t>> data;
    request_completion_t completion;
  };

  nod::signal<void()> listener_started;
  nod::signal<void(const listener_recovery_request&)> listener_recovery_required;
  nod::signal<void(const peer_context&)> peer_ready;
  nod::signal<void(const peer_context&)> peer_interrupted;
  nod::signal<void(const peer_context&, const std::error_code&)> peer_invalidated;
  nod::signal<void(const peer_context&, std::shared_ptr<const std::vector<uint8_t>>)> message_received;
  nod::signal<void(const request_context&, std::shared_ptr<const std::vector<uint8_t>>)> request_received;

  listener(const listener&) = delete;

  listener(std::weak_ptr<pqrs::dispatcher::dispatcher> weak_dispatcher,
           listener_options options)
      : dispatcher_client(std::move(weak_dispatcher)),
        options_(std::move(options)),
        socket_path_(detail::resolve_socket_path(options_.listener_parameters.service_name,
                                                 options_.listener_parameters.service_name == "org.pqrs.Karabiner-Core-Service.daemon")),
        work_guard_(asio::make_work_guard(io_context_)) {
    dispatcher_client_constructor_guard_.initialize();
  }

  ~listener() override {
    stop_io();
    detach_from_dispatcher();
  }

  void async_start() {
    if (started_.exchange(true)) {
      return;
    }

    io_thread_ = std::thread([this] {
      try {
        std::filesystem::path p(socket_path_);
        std::error_code ec;
        std::filesystem::create_directories(p.parent_path(), ec);
        std::filesystem::remove(p, ec);

        acceptor_ = std::make_unique<asio::local::stream_protocol::acceptor>(
            io_context_, asio::local::stream_protocol::endpoint(socket_path_));

        // Set socket permissions: world-connectable for root daemon (validated via SO_PEERCRED),
        // owner-only for per-user services.
        if (geteuid() == 0) {
          chmod(socket_path_.c_str(), 0666);
        } else {
          chmod(socket_path_.c_str(), 0600);
        }

        enqueue_to_dispatcher([this] {
          listener_started();
        });

        do_accept();
        io_context_.run();
      } catch (const std::exception&) {
        enqueue_to_dispatcher([this] {
          listener_recovery_required(listener_recovery_request{
              .error = make_error_code(errc::io_error),
              .recommended_action = listener_recovery_action::recreate_listener,
          });
        });
      }
    });
  }

  void async_stop() {
    stop_io();
  }

  void async_request(async_request_parameters params) {
    if (!params.data) {
      if (params.completion) {
        params.completion(std::unexpected(make_error_code(errc::invalid_configuration)));
      }
      return;
    }

    auto corr_id = ++next_correlation_id_;
    auto frame = detail::encode_frame(detail::frame_type::request, corr_id, *params.data);

    asio::post(io_context_, [this, peer = params.id, corr_id, frame = std::move(frame), completion = std::move(params.completion)]() mutable {
      auto it = peers_.find(peer);
      if (it == peers_.end()) {
        if (completion) {
          auto c = std::move(completion);
          enqueue_to_dispatcher([c = std::move(c)] {
            c(std::unexpected(make_error_code(errc::peer_closed)));
          });
        }
        return;
      }

      if (completion) {
        it->second->pending_requests[corr_id] = std::move(completion);
      }
      write_frame(it->second, std::move(frame));
    });
  }

  void async_reply(reply_token token, std::shared_ptr<const std::vector<uint8_t>> data) {
    if (!data) {
      return;
    }
    auto frame = detail::encode_frame(detail::frame_type::reply, token.correlation_id, *data);
    asio::post(io_context_, [this, peer = token.peer, frame = std::move(frame)]() mutable {
      auto it = peers_.find(peer);
      if (it != peers_.end()) {
        write_frame(it->second, std::move(frame));
      }
    });
  }

  void async_cancel_peer(peer_id id) {
    asio::post(io_context_, [this, id] {
      close_peer(id, make_error_code(errc::peer_closed));
    });
  }

private:
  struct peer_session final {
    peer_context context;
    asio::local::stream_protocol::socket socket;
    std::array<uint8_t, detail::frame_header_size> header_buf{};
    std::vector<uint8_t> body_buf;
    std::vector<std::shared_ptr<std::vector<uint8_t>>> write_queue;
    bool writing{false};
    std::unordered_map<uint64_t, request_completion_t> pending_requests;

    peer_session(peer_context ctx, asio::local::stream_protocol::socket sock)
        : context(std::move(ctx)), socket(std::move(sock)) {}
  };

  void stop_io() {
    if (!started_.exchange(false)) {
      return;
    }

    asio::post(io_context_, [this] {
      if (acceptor_) {
        asio::error_code ec;
        acceptor_->close(ec);
      }
      for (auto& [id, session] : peers_) {
        asio::error_code ec;
        session->socket.close(ec);
        fail_pending_requests(session, make_error_code(errc::peer_closed));
      }
      peers_.clear();
    });

    work_guard_.reset();
    io_context_.stop();

    if (io_thread_.joinable()) {
      io_thread_.join();
    }

    std::error_code ec;
    std::filesystem::remove(socket_path_, ec);
  }

  void do_accept() {
    if (!acceptor_ || !acceptor_->is_open()) {
      return;
    }

    acceptor_->async_accept([this](const asio::error_code& ec, asio::local::stream_protocol::socket socket) {
      if (ec) {
        if (ec != asio::error::operation_aborted) {
          do_accept();
        }
        return;
      }

      auto id = ++next_peer_id_;
      auto identity = detail::get_socket_peer_identity(socket.native_handle());
      peer_context ctx{.id = id, .identity = identity};
      auto session = std::make_shared<peer_session>(ctx, std::move(socket));
      peers_[id] = session;

      enqueue_to_dispatcher([this, ctx] {
        peer_ready(ctx);
      });

      read_header(session);
      do_accept();
    });
  }

  void read_header(std::shared_ptr<peer_session> session) {
    asio::async_read(
        session->socket,
        asio::buffer(session->header_buf),
        [this, session](const asio::error_code& ec, size_t) {
          if (ec) {
            close_peer(session->context.id, ec);
            return;
          }

          uint32_t payload_len = 0;
          std::memcpy(&payload_len, session->header_buf.data(), 4);
          auto type = static_cast<detail::frame_type>(session->header_buf[4]);
          uint64_t corr_id = 0;
          std::memcpy(&corr_id, session->header_buf.data() + 5, 8);

          if (payload_len > options_.common_parameters.max_message_size * 16) {
            close_peer(session->context.id, make_error_code(errc::message_too_large));
            return;
          }

          session->body_buf.resize(payload_len);
          if (payload_len == 0) {
            handle_frame(session, type, corr_id, std::make_shared<std::vector<uint8_t>>());
            read_header(session);
            return;
          }

          asio::async_read(
              session->socket,
              asio::buffer(session->body_buf),
              [this, session, type, corr_id](const asio::error_code& body_ec, size_t) {
                if (body_ec) {
                  close_peer(session->context.id, body_ec);
                  return;
                }
                auto data = std::make_shared<std::vector<uint8_t>>(session->body_buf);
                handle_frame(session, type, corr_id, std::move(data));
                read_header(session);
              });
        });
  }

  void handle_frame(const std::shared_ptr<peer_session>& session,
                    detail::frame_type type,
                    uint64_t corr_id,
                    std::shared_ptr<const std::vector<uint8_t>> data) {
    if (type == detail::frame_type::reply) {
      auto it = session->pending_requests.find(corr_id);
      if (it != session->pending_requests.end()) {
        auto completion = std::move(it->second);
        session->pending_requests.erase(it);
        enqueue_to_dispatcher([completion = std::move(completion), data = std::move(data)] {
          completion(data);
        });
      }
    } else if (type == detail::frame_type::request) {
      request_context req_ctx{
          .peer = session->context,
          .reply = reply_token{.peer = session->context.id, .correlation_id = corr_id},
      };
      enqueue_to_dispatcher([this, req_ctx, data = std::move(data)] {
        request_received(req_ctx, data);
      });
    } else {
      auto ctx = session->context;
      enqueue_to_dispatcher([this, ctx, data = std::move(data)] {
        message_received(ctx, data);
      });
    }
  }

  void write_frame(std::shared_ptr<peer_session> session, std::shared_ptr<std::vector<uint8_t>> frame) {
    session->write_queue.push_back(std::move(frame));
    if (session->writing) {
      return;
    }
    flush_write(std::move(session));
  }

  void flush_write(std::shared_ptr<peer_session> session) {
    if (session->write_queue.empty()) {
      session->writing = false;
      return;
    }
    session->writing = true;
    auto front = session->write_queue.front();
    asio::async_write(
        session->socket,
        asio::buffer(*front),
        [this, session, front](const asio::error_code& ec, size_t) {
          if (ec) {
            close_peer(session->context.id, ec);
            return;
          }
          if (!session->write_queue.empty()) {
            session->write_queue.erase(session->write_queue.begin());
          }
          flush_write(session);
        });
  }

  void fail_pending_requests(const std::shared_ptr<peer_session>& session, const std::error_code& ec) {
    for (auto& [cid, completion] : session->pending_requests) {
      auto c = std::move(completion);
      enqueue_to_dispatcher([c = std::move(c), ec] {
        c(std::unexpected(ec));
      });
    }
    session->pending_requests.clear();
  }

  void close_peer(peer_id id, const std::error_code& ec) {
    auto it = peers_.find(id);
    if (it == peers_.end()) {
      return;
    }
    auto session = it->second;
    peers_.erase(it);
    asio::error_code close_ec;
    session->socket.close(close_ec);
    fail_pending_requests(session, ec);
    auto ctx = session->context;
    enqueue_to_dispatcher([this, ctx, ec] {
      peer_invalidated(ctx, ec);
    });
  }

  listener_options options_;
  std::string socket_path_;
  asio::io_context io_context_;
  asio::executor_work_guard<asio::io_context::executor_type> work_guard_;
  std::unique_ptr<asio::local::stream_protocol::acceptor> acceptor_;
  std::thread io_thread_;
  std::atomic<bool> started_{false};
  std::atomic<peer_id> next_peer_id_{0};
  std::atomic<uint64_t> next_correlation_id_{0};
  std::unordered_map<peer_id, std::shared_ptr<peer_session>> peers_;
};

//
// client (Unix domain socket client)
//
class client final : public pqrs::dispatcher::extra::dispatcher_client {
  pqrs::dispatcher::extra::dispatcher_client_constructor_exception_guard dispatcher_client_constructor_guard_{*this};

public:
  struct async_request_parameters final {
    peer_id id{0};
    std::shared_ptr<const std::vector<uint8_t>> data;
    request_completion_t completion;
  };

  nod::signal<void(const peer_context&)> peer_ready;
  nod::signal<void(const std::error_code&)> connection_retry_scheduled;
  nod::signal<void(const peer_context&)> peer_interrupted;
  nod::signal<void(const peer_context&, const std::error_code&)> peer_invalidated;
  nod::signal<void(const client_recovery_request&)> client_recovery_required;
  nod::signal<void(const peer_context&, std::shared_ptr<const std::vector<uint8_t>>)> message_received;
  nod::signal<void(const request_context&, std::shared_ptr<const std::vector<uint8_t>>)> request_received;

  client(const client&) = delete;

  client(std::weak_ptr<pqrs::dispatcher::dispatcher> weak_dispatcher,
         client_options options)
      : dispatcher_client(std::move(weak_dispatcher)),
        options_(std::move(options)),
        socket_path_(detail::resolve_socket_path(options_.client_parameters.service_name,
                                                 options_.client_parameters.privileged)),
        work_guard_(asio::make_work_guard(io_context_)),
        socket_(io_context_),
        retry_timer_(io_context_) {
    dispatcher_client_constructor_guard_.initialize();
  }

  ~client() override {
    stop_io();
    detach_from_dispatcher();
  }

  void async_start() {
    if (started_.exchange(true)) {
      return;
    }

    io_thread_ = std::thread([this] {
      do_connect();
      io_context_.run();
    });
  }

  void async_stop() {
    stop_io();
  }

  void async_request(async_request_parameters params) {
    if (!params.data) {
      if (params.completion) {
        params.completion(std::unexpected(make_error_code(errc::invalid_configuration)));
      }
      return;
    }

    auto corr_id = ++next_correlation_id_;
    auto frame = detail::encode_frame(detail::frame_type::request, corr_id, *params.data);

    asio::post(io_context_, [this, corr_id, frame = std::move(frame), completion = std::move(params.completion)]() mutable {
      if (!connected_) {
        if (completion) {
          auto c = std::move(completion);
          enqueue_to_dispatcher([c = std::move(c)] {
            c(std::unexpected(make_error_code(errc::not_ready)));
          });
        }
        return;
      }

      if (completion) {
        pending_requests_[corr_id] = std::move(completion);
      }
      write_frame(std::move(frame));
    });
  }

  void async_reply(reply_token token, std::shared_ptr<const std::vector<uint8_t>> data) {
    if (!data) {
      return;
    }
    auto frame = detail::encode_frame(detail::frame_type::reply, token.correlation_id, *data);
    asio::post(io_context_, [this, frame = std::move(frame)]() mutable {
      if (connected_) {
        write_frame(std::move(frame));
      }
    });
  }

private:
  void stop_io() {
    if (!started_.exchange(false)) {
      return;
    }

    asio::post(io_context_, [this] {
      retry_timer_.cancel();
      asio::error_code ec;
      socket_.close(ec);
      connected_ = false;
      fail_pending_requests(make_error_code(errc::peer_closed));
    });

    work_guard_.reset();
    io_context_.stop();

    if (io_thread_.joinable()) {
      io_thread_.join();
    }
  }

  void do_connect() {
    if (!started_.load()) {
      return;
    }

    asio::error_code ec;
    socket_.close(ec);
    socket_ = asio::local::stream_protocol::socket(io_context_);
    socket_.async_connect(
        asio::local::stream_protocol::endpoint(socket_path_),
        [this](const asio::error_code& connect_ec) {
          if (!started_.load()) {
            return;
          }

          if (connect_ec) {
            enqueue_to_dispatcher([this, connect_ec] {
              connection_retry_scheduled(connect_ec);
            });
            schedule_reconnect();
            return;
          }

          connected_ = true;
          peer_context_.id = ++peer_id_gen_;
          peer_context_.identity = detail::get_socket_peer_identity(socket_.native_handle());
          auto ctx = peer_context_;

          enqueue_to_dispatcher([this, ctx] {
            peer_ready(ctx);
          });

          read_header();
        });
  }

  void schedule_reconnect() {
    if (!started_.load()) {
      return;
    }
    retry_timer_.expires_after(std::chrono::milliseconds(1000));
    retry_timer_.async_wait([this](const asio::error_code& ec) {
      if (!ec && started_.load()) {
        do_connect();
      }
    });
  }

  void handle_disconnect(const std::error_code& ec) {
    if (!connected_) {
      return;
    }
    connected_ = false;
    asio::error_code close_ec;
    socket_.close(close_ec);
    write_queue_.clear();
    writing_ = false;
    fail_pending_requests(ec);

    auto ctx = peer_context_;
    enqueue_to_dispatcher([this, ctx, ec] {
      peer_invalidated(ctx, ec);
    });

    schedule_reconnect();
  }

  void read_header() {
    asio::async_read(
        socket_,
        asio::buffer(header_buf_),
        [this](const asio::error_code& ec, size_t) {
          if (ec) {
            handle_disconnect(ec);
            return;
          }

          uint32_t payload_len = 0;
          std::memcpy(&payload_len, header_buf_.data(), 4);
          auto type = static_cast<detail::frame_type>(header_buf_[4]);
          uint64_t corr_id = 0;
          std::memcpy(&corr_id, header_buf_.data() + 5, 8);

          if (payload_len > options_.common_parameters.max_message_size * 16) {
            handle_disconnect(make_error_code(errc::message_too_large));
            return;
          }

          body_buf_.resize(payload_len);
          if (payload_len == 0) {
            handle_frame(type, corr_id, std::make_shared<std::vector<uint8_t>>());
            read_header();
            return;
          }

          asio::async_read(
              socket_,
              asio::buffer(body_buf_),
              [this, type, corr_id](const asio::error_code& body_ec, size_t) {
                if (body_ec) {
                  handle_disconnect(body_ec);
                  return;
                }
                auto data = std::make_shared<std::vector<uint8_t>>(body_buf_);
                handle_frame(type, corr_id, std::move(data));
                read_header();
              });
        });
  }

  void handle_frame(detail::frame_type type,
                    uint64_t corr_id,
                    std::shared_ptr<const std::vector<uint8_t>> data) {
    if (type == detail::frame_type::reply) {
      auto it = pending_requests_.find(corr_id);
      if (it != pending_requests_.end()) {
        auto completion = std::move(it->second);
        pending_requests_.erase(it);
        enqueue_to_dispatcher([completion = std::move(completion), data = std::move(data)] {
          completion(data);
        });
      }
    } else if (type == detail::frame_type::request) {
      request_context req_ctx{
          .peer = peer_context_,
          .reply = reply_token{.peer = peer_context_.id, .correlation_id = corr_id},
      };
      enqueue_to_dispatcher([this, req_ctx, data = std::move(data)] {
        request_received(req_ctx, data);
      });
    } else {
      auto ctx = peer_context_;
      enqueue_to_dispatcher([this, ctx, data = std::move(data)] {
        message_received(ctx, data);
      });
    }
  }

  void write_frame(std::shared_ptr<std::vector<uint8_t>> frame) {
    write_queue_.push_back(std::move(frame));
    if (writing_) {
      return;
    }
    flush_write();
  }

  void flush_write() {
    if (write_queue_.empty()) {
      writing_ = false;
      return;
    }
    writing_ = true;
    auto front = write_queue_.front();
    asio::async_write(
        socket_,
        asio::buffer(*front),
        [this, front](const asio::error_code& ec, size_t) {
          if (ec) {
            handle_disconnect(ec);
            return;
          }
          if (!write_queue_.empty()) {
            write_queue_.erase(write_queue_.begin());
          }
          flush_write();
        });
  }

  void fail_pending_requests(const std::error_code& ec) {
    for (auto& [cid, completion] : pending_requests_) {
      auto c = std::move(completion);
      enqueue_to_dispatcher([c = std::move(c), ec] {
        c(std::unexpected(ec));
      });
    }
    pending_requests_.clear();
  }

  client_options options_;
  std::string socket_path_;
  asio::io_context io_context_;
  asio::executor_work_guard<asio::io_context::executor_type> work_guard_;
  asio::local::stream_protocol::socket socket_;
  asio::steady_timer retry_timer_;
  std::thread io_thread_;
  std::atomic<bool> started_{false};
  bool connected_{false};
  std::atomic<peer_id> peer_id_gen_{0};
  std::atomic<uint64_t> next_correlation_id_{0};
  peer_context peer_context_;
  std::array<uint8_t, detail::frame_header_size> header_buf_{};
  std::vector<uint8_t> body_buf_;
  std::vector<std::shared_ptr<std::vector<uint8_t>>> write_queue_;
  bool writing_{false};
  std::unordered_map<uint64_t, request_completion_t> pending_requests_;
};

} // namespace pqrs::osx::xpc
