#include "dispatcher_utility.hpp"
#include "linux/hid/evdev_hid_mapping.hpp"
#include "linux/hid/uinput_virtual_hid_device.hpp"
#include <boost/ut.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <pqrs/osx/file_monitor.hpp>
#include <pqrs/osx/xpc.hpp>
#include <pqrs/thread_wait.hpp>
#include <unistd.h>

int main() {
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

  return 0;
}
