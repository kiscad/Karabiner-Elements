#pragma once

// Linux inotify implementation of pqrs::osx::file_monitor

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <nod/nod.hpp>
#include <optional>
#include <poll.h>
#include <pqrs/dispatcher.hpp>
#include <string>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <vector>

namespace pqrs::osx {
class file_monitor final : public pqrs::dispatcher::extra::dispatcher_client {
  pqrs::dispatcher::extra::dispatcher_client_constructor_exception_guard dispatcher_client_constructor_guard_{*this};

public:
  struct parameters final {
    std::vector<std::string> files;
    std::optional<size_t> max_file_size;
  };

  nod::signal<void(const std::string&, std::shared_ptr<std::vector<uint8_t>>)> file_changed;

  file_monitor(const file_monitor&) = delete;

  file_monitor(std::weak_ptr<pqrs::dispatcher::dispatcher> weak_dispatcher,
               const std::vector<std::string>& files)
      : file_monitor(std::move(weak_dispatcher), parameters{.files = files}) {}

  file_monitor(std::weak_ptr<pqrs::dispatcher::dispatcher> weak_dispatcher,
               parameters params)
      : dispatcher_client(std::move(weak_dispatcher)),
        params_(std::move(params)) {
    dispatcher_client_constructor_guard_.initialize();
  }

  ~file_monitor() override {
    stop_thread();
    detach_from_dispatcher();
  }

  void async_start() {
    if (running_.exchange(true)) {
      return;
    }

    wakeup_fd_ = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    inotify_fd_ = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);

    // Emit initial state for all watched files
    for (const auto& f : params_.files) {
      check_and_emit(f, true);
    }

    worker_ = std::thread([this] {
      watch_loop();
    });
  }

private:
  void stop_thread() {
    if (!running_.exchange(false)) {
      return;
    }
    if (wakeup_fd_ >= 0) {
      uint64_t val = 1;
      static_cast<void>(write(wakeup_fd_, &val, sizeof(val)));
    }
    if (worker_.joinable()) {
      worker_.join();
    }
    if (inotify_fd_ >= 0) {
      close(inotify_fd_);
      inotify_fd_ = -1;
    }
    if (wakeup_fd_ >= 0) {
      close(wakeup_fd_);
      wakeup_fd_ = -1;
    }
  }

  void register_watches() {
    if (inotify_fd_ < 0) {
      return;
    }
    for (const auto& file_str : params_.files) {
      std::filesystem::path p(file_str);
      auto parent = p.parent_path();
      if (parent.empty()) {
        parent = ".";
      }
      if (watched_dirs_.contains(parent.string())) {
        continue;
      }
      std::error_code ec;
      if (std::filesystem::exists(parent, ec)) {
        int wd = inotify_add_watch(
            inotify_fd_,
            parent.c_str(),
            IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_ATTRIB | IN_MODIFY);
        if (wd >= 0) {
          watched_dirs_[parent.string()] = wd;
        }
      }
    }
  }

  void watch_loop() {
    register_watches();

    std::vector<char> buffer(4096);
    while (running_.load()) {
      struct pollfd fds[2];
      fds[0].fd = inotify_fd_;
      fds[0].events = POLLIN;
      fds[1].fd = wakeup_fd_;
      fds[1].events = POLLIN;

      int ret = poll(fds, 2, 1000);
      if (!running_.load()) {
        break;
      }

      // Periodically register watches for parent directories created later
      register_watches();

      if (ret > 0 && (fds[0].revents & POLLIN)) {
        ssize_t len = read(inotify_fd_, buffer.data(), buffer.size());
        if (len > 0) {
          for (const auto& f : params_.files) {
            check_and_emit(f, false);
          }
        }
      } else if (ret == 0) {
        // Periodic fallback check for newly created parent dirs or symlink target edits
        for (const auto& f : params_.files) {
          check_and_emit(f, false);
        }
      }
    }
  }

  std::shared_ptr<std::vector<uint8_t>> read_file_body(const std::string& path) const {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
      return nullptr;
    }

    auto size = std::filesystem::file_size(path, ec);
    if (ec) {
      return nullptr;
    }

    if (params_.max_file_size && size > *params_.max_file_size) {
      return nullptr;
    }

    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
      return nullptr;
    }

    auto body = std::make_shared<std::vector<uint8_t>>(size);
    if (size > 0) {
      ifs.read(reinterpret_cast<char*>(body->data()), static_cast<std::streamsize>(size));
      if (!ifs) {
        return nullptr;
      }
    }
    return body;
  }

  void check_and_emit(const std::string& path, bool force) {
    auto body = read_file_body(path);

    bool changed = force;
    if (!changed) {
      auto it = last_bodies_.find(path);
      if (it == last_bodies_.end()) {
        changed = true;
      } else if ((it->second == nullptr) != (body == nullptr)) {
        changed = true;
      } else if (body != nullptr && *(it->second) != *body) {
        changed = true;
      }
    }

    if (changed) {
      last_bodies_[path] = body;
      enqueue_to_dispatcher([this, path, body] {
        file_changed(path, body);
      });
    }
  }

  parameters params_;
  std::atomic<bool> running_{false};
  int inotify_fd_{-1};
  int wakeup_fd_{-1};
  std::thread worker_;
  std::unordered_map<std::string, int> watched_dirs_;
  std::unordered_map<std::string, std::shared_ptr<std::vector<uint8_t>>> last_bodies_;
};
} // namespace pqrs::osx
