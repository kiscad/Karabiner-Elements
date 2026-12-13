#include "dispatcher_utility.hpp"
#include "linux/desktop/desktop_backend.hpp"
#include "linux/hid/evdev_hid_mapping.hpp"
#include "linux/hid/uinput_virtual_hid_device.hpp"
#include <boost/ut.hpp>
#include <chrono>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <pqrs/osx/file_monitor.hpp>
#include <pqrs/osx/xpc.hpp>
#include <pqrs/thread_wait.hpp>
#include <unistd.h>

int main() {
  std::signal(SIGPIPE, SIG_IGN);
  using namespace boost::ut;
  using namespace boost::ut::literals;

  auto scoped_dispatcher = krbn::dispatcher_utility::initialize_dispatchers();

  "evdev_hid_mapping bidirectional"_test = [] {
    auto pair = krbn::linux_hid::evdev_hid_mapping::evdev_to_hid(KEY_CAPSLOCK);
    expect(pair.has_value());
    expect(pair->get_usage_page() == pqrs::hid::usage_page::keyboard_or_keypad);
    expect(pair->get_usage() == pqrs::hid::usage::keyboard_or_keypad::keyboard_caps_lock);

    auto code = krbn::linux_hid::evdev_hid_mapping::hid_to_evdev(
        pqrs::hid::usage_page::keyboard_or_keypad,
        pqrs::hid::usage::keyboard_or_keypad::keyboard_escape);
    expect(code.has_value());
    expect(*code == KEY_ESC);

    auto mouse_pair = krbn::linux_hid::evdev_hid_mapping::evdev_to_hid(BTN_LEFT);
    expect(mouse_pair.has_value());
    expect(mouse_pair->get_usage_page() == pqrs::hid::usage_page::button);
    expect(mouse_pair->get_usage() == pqrs::hid::usage::button::button_1);

    // Multi-button mouse support (buttons 9..16)
    auto btn9 = krbn::linux_hid::evdev_hid_mapping::evdev_to_hid(0x118);
    expect(btn9.has_value());
    expect(btn9->get_usage() == pqrs::hid::usage::button::button_9);
    auto btn16_code = krbn::linux_hid::evdev_hid_mapping::pointing_button_to_evdev(16);
    expect(btn16_code.has_value());
    expect(*btn16_code == 0x11f);
  };

  "uinput_report_differ keyboard & pointing"_test = [] {
    namespace hr = pqrs::karabiner::driverkit::virtual_hid_device_driver::hid_report;
    krbn::linux_hid::uinput_report_differ differ;

    hr::keyboard_input kb;
    kb.modifiers.insert(hr::modifier::left_control);
    kb.keys.insert(type_safe::get(pqrs::hid::usage::keyboard_or_keypad::keyboard_a));

    auto evs = differ.diff_keyboard(kb);
    expect(evs.size() == 2_ul);

    // Release 'a', keep left_control
    kb.keys.erase(type_safe::get(pqrs::hid::usage::keyboard_or_keypad::keyboard_a));
    auto evs2 = differ.diff_keyboard(kb);
    expect(evs2.size() == 1_ul);
    expect(evs2[0].code == KEY_A);
    expect(evs2[0].value == 0);

    // Release all
    auto rel = differ.release_all_keyboard();
    expect(rel.size() == 1_ul);
    expect(rel[0].code == KEY_LEFTCTRL);
    expect(rel[0].value == 0);

    // Pointing buttons
    hr::buttons btns;
    btns.insert(1);
    auto pevs = differ.diff_pointing_buttons(btns);
    expect(pevs.size() == 1_ul);
    expect(pevs[0].code == BTN_LEFT);
    expect(pevs[0].value == 1);
  };

  "unix_domain_socket xpc listener and client"_test = [] {
    namespace xpc = pqrs::osx::xpc;
    std::string sock_path = "/tmp/krbn_test_ipc_" + std::to_string(getpid()) + ".sock";

    auto listener_ready = pqrs::make_thread_wait();
    auto reply_wait = pqrs::make_thread_wait();
    std::string received_reply;
    uid_t server_seen_uid = static_cast<uid_t>(-1);

    xpc::listener server(
        pqrs::dispatcher::extra::get_shared_dispatcher(),
        xpc::listener_options{
            .common_parameters = {.max_message_size = 32 * 1024},
            .listener_parameters = {.service_name = sock_path},
        });

    server.listener_started.connect([listener_ready] {
      listener_ready->notify();
    });

    server.request_received.connect([&server, &server_seen_uid](const xpc::request_context& ctx,
                                                                std::shared_ptr<const std::vector<uint8_t>> data) {
      if (ctx.peer.identity) {
        server_seen_uid = ctx.peer.identity->get_euid();
      }
      auto j = nlohmann::json::from_msgpack(*data);
      nlohmann::json resp{{"echo", j.at("msg")}};
      server.async_reply(ctx.reply, std::make_shared<const std::vector<uint8_t>>(nlohmann::json::to_msgpack(resp)));
    });

    server.async_start();
    listener_ready->wait_notice();

    xpc::client cli(
        pqrs::dispatcher::extra::get_shared_dispatcher(),
        xpc::client_options{
            .common_parameters = {.max_message_size = 32 * 1024},
            .client_parameters = {.service_name = sock_path, .privileged = false},
        });

    cli.peer_ready.connect([&cli, reply_wait, &received_reply](const xpc::peer_context& ctx) {
      nlohmann::json req{{"msg", "hello_linux"}};
      cli.async_request(xpc::client::async_request_parameters{
          .id = ctx.id,
          .data = std::make_shared<const std::vector<uint8_t>>(nlohmann::json::to_msgpack(req)),
          .completion = [reply_wait, &received_reply](xpc::request_result res) {
            if (res) {
              auto j = nlohmann::json::from_msgpack(**res);
              received_reply = j.at("echo").get<std::string>();
            }
            reply_wait->notify();
          },
      });
    });

    cli.async_start();
    reply_wait->wait_notice();

    expect(received_reply == std::string("hello_linux"));
    expect(server_seen_uid == geteuid());

    cli.async_stop();
    server.async_stop();
  };

  "inotify file_monitor"_test = [] {
    std::string tmp_file = "/tmp/krbn_test_fm_" + std::to_string(getpid()) + ".json";
    {
      std::ofstream ofs(tmp_file);
      ofs << "{\"v\":1}";
    }

    auto initial_wait = pqrs::make_thread_wait();
    auto update_wait = pqrs::make_thread_wait();
    std::string last_body;
    int calls = 0;

    pqrs::osx::file_monitor fm(
        pqrs::dispatcher::extra::get_shared_dispatcher(),
        std::vector<std::string>{tmp_file});

    fm.file_changed.connect([&](const std::string&, std::shared_ptr<std::vector<uint8_t>> body) {
      ++calls;
      if (body) {
        last_body.assign(body->begin(), body->end());
      }
      if (calls == 1) {
        initial_wait->notify();
      } else if (last_body == "{\"v\":2}") {
        update_wait->notify();
      }
    });

    fm.async_start();
    initial_wait->wait_notice();
    expect(last_body == std::string("{\"v\":1}"));

    {
      std::ofstream ofs(tmp_file);
      ofs << "{\"v\":2}";
    }
    update_wait->wait_notice();
    expect(last_body == std::string("{\"v\":2}"));

    std::error_code ec;
    std::filesystem::remove(tmp_file, ec);
  };

  "hyprland_backend mock socket IPC"_test = [] {
    std::string tmp_xdg = "/tmp/krbn_test_hypr_" + std::to_string(getpid());
    std::string sig = "test_sig";
    std::string hypr_dir = tmp_xdg + "/hypr/" + sig;
    std::filesystem::create_directories(hypr_dir);
    std::string sock1 = hypr_dir + "/.socket.sock";
    std::string sock2 = hypr_dir + "/.socket2.sock";

    auto make_unix_listener = [](const std::string& path) -> int {
      int fd = socket(AF_UNIX, SOCK_STREAM, 0);
      struct sockaddr_un addr {};
      addr.sun_family = AF_UNIX;
      std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);
      unlink(path.c_str());
      bind(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr));
      listen(fd, 8);
      return fd;
    };

    int s1 = make_unix_listener(sock1);
    int s2 = make_unix_listener(sock2);
    expect(s1 >= 0);
    expect(s2 >= 0);

    std::atomic<bool> stop_mock{false};
    std::atomic<bool> saw_focus{false};
    std::atomic<bool> saw_cursor{false};

    std::thread mock_cmd([&] {
      while (!stop_mock.load()) {
        struct pollfd pfd {.fd = s1, .events = POLLIN, .revents = 0};
        if (poll(&pfd, 1, 100) <= 0) continue;
        int cfd = accept(s1, nullptr, nullptr);
        if (cfd < 0) continue;
        char buf[512]{};
        ssize_t n = read(cfd, buf, sizeof(buf) - 1);
        std::string req(buf, n > 0 ? static_cast<size_t>(n) : 0);
        std::string resp = "ok";
        if (req == "j/activewindow") {
          resp = R"json({"class":"Alacritty","title":"Omarchy","pid":)json" + std::to_string(getpid()) + R"json(,"at":[10,20],"size":[800,600]})json";
        } else if (req == "j/devices") {
          resp = R"json({"keyboards":[{"main":true,"active_keymap":"English (US)"}]})json";
        } else if (req.starts_with("dispatch focuswindow")) {
          saw_focus.store(true);
        } else if (req.starts_with("dispatch movecursor")) {
          saw_cursor.store(true);
        }
        static_cast<void>(send(cfd, resp.data(), resp.size(), MSG_NOSIGNAL));
        close(cfd);
      }
    });

    std::thread mock_ev([&] {
      struct pollfd pfd {.fd = s2, .events = POLLIN, .revents = 0};
      if (poll(&pfd, 1, 2000) > 0) {
        int cfd = accept(s2, nullptr, nullptr);
        if (cfd >= 0) {
          std::string ev = "activelayout>>at-translated-set-2-keyboard,English (Dvorak)\n";
          static_cast<void>(send(cfd, ev.data(), ev.size(), MSG_NOSIGNAL));
          while (!stop_mock.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
          }
          close(cfd);
        }
      }
    });

    // Save/set Hyprland env vars
    const char* old_xdg = std::getenv("XDG_RUNTIME_DIR");
    const char* old_sig = std::getenv("HYPRLAND_INSTANCE_SIGNATURE");
    std::string saved_xdg = old_xdg ? old_xdg : "";
    std::string saved_sig = old_sig ? old_sig : "";
    setenv("XDG_RUNTIME_DIR", tmp_xdg.c_str(), 1);
    setenv("HYPRLAND_INSTANCE_SIGNATURE", sig.c_str(), 1);

    {
      auto backend = krbn::linux_desktop::create_desktop_backend();
      expect(backend->name() == std::string("hyprland"));

      auto win = backend->get_active_window();
      expect(win.has_value());
      expect(win->wm_class == std::string("Alacritty"));
      expect(win->title == std::string("Omarchy"));
      expect(win->pid == getpid());

      expect(backend->activate_window_by_pid(1234));
      expect(backend->move_cursor(100, 200));
      expect(saw_focus.load());
      expect(saw_cursor.load());
    }

    stop_mock.store(true);
    mock_cmd.join();
    mock_ev.join();
    close(s1);
    close(s2);

    if (old_xdg) setenv("XDG_RUNTIME_DIR", saved_xdg.c_str(), 1); else unsetenv("XDG_RUNTIME_DIR");
    if (old_sig) setenv("HYPRLAND_INSTANCE_SIGNATURE", saved_sig.c_str(), 1); else unsetenv("HYPRLAND_INSTANCE_SIGNATURE");
    std::error_code ec;
    std::filesystem::remove_all(tmp_xdg, ec);
  };

  return 0;
}
