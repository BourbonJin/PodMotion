// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#include "../src/aap_requests.hpp"
#include "../src/adapter_quirks.hpp"
#include "../src/radio_link.hpp"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <future>
#include <iostream>
#include <thread>

namespace {
using namespace std::chrono_literals;
using Result = radio::Link::OpenResult;
constexpr std::uint16_t kHandle = 0x27;
constexpr std::uint16_t kPeerCid = 0x0052;
constexpr std::uint64_t kAddress = 0xaabbccddeeffULL;

constexpr auto mediatek = adapter::usb_product(L"USB\\VID_0489&PID_E111&MI_00\\FIXTURE");
constexpr auto intel = adapter::usb_product(L"USB\\VID_8087&PID_0033\\FIXTURE");
static_assert(mediatek && *mediatek == adapter::tested_mediatek);
static_assert(intel && adapter::vendor(*intel) == adapter::Vendor::intel);
static_assert(adapter::vendor({0x0bda, 1}) == adapter::Vendor::realtek);
static_assert(adapter::vendor({0x0489, 0xe0cd}) == adapter::Vendor::mediatek);
static_assert(adapter::vendor({0x0e8d, 0x0616}) == adapter::Vendor::mediatek);
static_assert(adapter::vendor({0x13d3, 0x3563}) == adapter::Vendor::mediatek);
static_assert(adapter::vendor({0x13d3, 0x3585}) == adapter::Vendor::mediatek);
static_assert(adapter::vendor({0x13d3, 0x3588}) == adapter::Vendor::mediatek);
static_assert(adapter::vendor({0x13d3, 0x3570}) == adapter::Vendor::realtek);
static_assert(adapter::vendor({0x13d3, 0x3617}) == adapter::Vendor::realtek);
static_assert(adapter::vendor({0x04ca, 0x3802}) == adapter::Vendor::mediatek);
static_assert(adapter::is_mediatek_bluetooth_instance(L"USB\\VID_13D3&PID_3563&MI_00\\FIXTURE"));
static_assert(!adapter::is_mediatek_bluetooth_instance(L"USB\\VID_13D3&PID_3570&MI_00\\FIXTURE"));
constexpr std::array<std::uint8_t, 14> kMtkVersionEvt{0x0e, 0x0c, 0x01, 0x01, 0x10, 0x00, 0x0b, 0x00, 0x00, 0x0b, 0x46, 0x00, 0x00, 0x00};
constexpr std::array<std::uint8_t, 14> kIntelVersionEvt{0x0e, 0x0c, 0x01, 0x01, 0x10, 0x00, 0x0b, 0x00, 0x00, 0x0b, 0x02, 0x00, 0x00, 0x00};
constexpr std::array<std::uint8_t, 14> kFailedVersionEvt{0x0e, 0x0c, 0x01, 0x01, 0x10, 0x01, 0x0b, 0x00, 0x00, 0x0b, 0x46, 0x00, 0x00, 0x00};
static_assert(adapter::hci_local_version_manufacturer(kMtkVersionEvt) == adapter::mediatek_hci_company_id);
static_assert(adapter::hci_local_version_manufacturer(kIntelVersionEvt) == std::uint16_t{0x0002});
static_assert(!adapter::hci_local_version_manufacturer(kFailedVersionEvt).has_value());
static_assert(adapter::is_classic_hci(0xe0, 1, 1) && !adapter::is_classic_hci(0xff, 1, 1));
static_assert(!adapter::usb_product(L"USB\\VID_0489&PID_E111&MI_G0\\FIXTURE"));
static_assert(!adapter::usb_product(L"USB\\VID_0489&PID_E111\\"));

constexpr std::array<std::wstring_view, 1> kClassicHciCompat{L"USB\\Class_E0&SubClass_01&Prot_01"};
constexpr std::array<std::wstring_view, 1> kHidMouseCompat{L"USB\\Class_03&SubClass_01&Prot_02"};
constexpr std::array<std::wstring_view, 1> kUsbHubCompat{L"USB\\Class_09&SubClass_00&Prot_00"};
constexpr std::array<std::wstring_view, 0> kEmptyCompat{};
static_assert(adapter::can_bind_winusb(L"USB\\VID_0489&PID_E111&MI_00\\FIXTURE", false, kEmptyCompat, false));
static_assert(!adapter::can_bind_winusb(L"USB\\VID_0489&PID_E111&MI_01\\FIXTURE", false, kEmptyCompat, false));
static_assert(adapter::is_mediatek_bluetooth_instance(L"USB\\VID_0489&PID_E0CD&MI_00\\FIXTURE"));
static_assert(adapter::is_mediatek_bluetooth_instance(L"USB\\VID_0E8D&PID_0616&MI_00\\FIXTURE"));
static_assert(!adapter::is_mediatek_bluetooth_instance(L"USB\\VID_0E8D&PID_0616&MI_01\\FIXTURE"));
static_assert(adapter::can_bind_winusb(L"USB\\VID_0E8D&PID_0616&MI_00\\FIXTURE", true, kEmptyCompat, false));
static_assert(!adapter::can_bind_winusb(L"USB\\VID_0E8D&PID_0616&MI_00\\FIXTURE", false, kEmptyCompat, false));
static_assert(!adapter::can_bind_winusb(L"USB\\VID_0489&PID_E0CD&MI_00\\FIXTURE", true, kHidMouseCompat, false));
static_assert(adapter::can_bind_winusb(L"USB\\VID_8087&PID_0033\\FIXTURE", false, kClassicHciCompat, false));
static_assert(!adapter::can_bind_winusb(L"USB\\VID_8087&PID_0033\\FIXTURE", true, kClassicHciCompat, true));
static_assert(!adapter::can_bind_winusb(L"USB\\VID_046D&PID_C52B\\FIXTURE", false, kHidMouseCompat, false));
static_assert(!adapter::can_bind_winusb(L"USB\\VID_046D&PID_C52B\\FIXTURE", true, kHidMouseCompat, false));
static_assert(!adapter::can_bind_winusb(L"USB\\VID_05E3&PID_0608\\FIXTURE", false, kUsbHubCompat, false));

void check(bool pass, const char* message) {
    if (!pass) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

radio::Buffer next_packet(radio::Link& link) {
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    while (std::chrono::steady_clock::now() < deadline) {
        if (auto packet = link.next_to_controller()) return std::move(*packet);
        std::this_thread::yield();
    }
    check(false, "controller timed out waiting for the next packet");
    return {};
}

constexpr std::array<std::uint8_t, 7> completed{0x13, 5, 1, 0x27, 0, 1, 0};

void open_small_channel(radio::Link& link) {
    link.controller_event(std::array<std::uint8_t, 13>{0x0e, 11, 1, 5, 0x10, 0, 27, 0, 0, 3, 0, 0, 0});
    link.controller_event(std::array<std::uint8_t, 13>{3, 11, 0, 0x27, 0, 0xff, 0xee, 0xdd, 0xcc, 0xbb, 0xaa, 1, 1});
    std::jthread opener([&](std::stop_token stop) {
        check(link.open(kAddress, stop) == Result::ready, "one-credit handshake");
    });
    const auto connect = next_packet(link);
    const auto cid = radio::little16(connect, 14);
    const auto reply = [&](std::uint8_t code, std::uint8_t id, radio::Buffer body) {
        check(!link.controller_acl(radio::fragment(kHandle, radio::signal(code, id, body), 27).front()),
              "private handshake stays hidden");
    };
    radio::Buffer params;
    for (const auto value : {kPeerCid, cid, std::uint16_t(0), std::uint16_t(0)}) radio::add_le16(params, value);
    link.controller_event(completed);
    reply(3, connect[9], params);
    const auto config = next_packet(link);
    link.controller_event(completed);
    params.clear();
    radio::add_le16(params, cid);
    params.insert(params.end(), {0, 0, 0, 0});
    reply(5, config[9], params);
    params.resize(4);
    reply(4, 17, params);
    check(next_packet(link)[8] == 5, "configuration response");
    link.controller_event(completed);
}
}  // namespace

int main() {
    {
        // Model the WinUSB worker's thread-local event handle. The requester
        // runs the callback, but must signal the handle from the worker.
        thread_local int cancelled = 0;
        cancelled = 9;
        std::promise<void> armed, release;
        int signalled = 0;
        std::jthread worker([&](std::stop_token stop) {
            cancelled = 7;
            const std::stop_callback on_stop(stop, [event = cancelled, &signalled] { signalled = event; });
            armed.set_value();
            release.get_future().wait();
        });
        armed.get_future().wait();
        check(worker.request_stop() && signalled == 7 && cancelled == 9,
              "cross-thread stop signals the worker's event, not the requester's TLS");
        release.set_value();
        worker.join();
    }
    {
        const auto added = adapter::with_interface_guid({}, adapter::podmotion_winusb_interface_guid);
        const auto parsed = adapter::parse_multi_sz(added);
        check(parsed.size() == 1 && parsed[0] == adapter::podmotion_winusb_interface_guid,
              "empty DeviceInterfaceGUIDs receives PodMotion GUID");
        check(added.size() >= 2 && added[added.size() - 1] == L'\0' && added[added.size() - 2] == L'\0',
              "REG_MULTI_SZ output is double-null-terminated");

        const auto dedup = adapter::with_interface_guid(added, L"{6a2f9b41-4c7e-48d3-9a56-1e8c3f20b7d4}");
        check(adapter::parse_multi_sz(dedup).size() == 1, "GUID append deduplicates case-insensitively");

        constexpr wchar_t third_party[] = L"{7b3c9a52-6e1d-4f0b-9c2a-5d8e1f4a6b37}\0";
        const auto merged = adapter::with_interface_guid(third_party, adapter::podmotion_winusb_interface_guid);
        const auto merged_entries = adapter::parse_multi_sz(merged);
        check(merged_entries.size() == 2 &&
              merged_entries[0] == L"{7b3c9a52-6e1d-4f0b-9c2a-5d8e1f4a6b37}" &&
              merged_entries[1] == adapter::podmotion_winusb_interface_guid,
              "pre-existing third-party GUID is preserved when appending PodMotion GUID");

        const auto restored = adapter::without_interface_guid(merged, adapter::podmotion_winusb_interface_guid);
        const auto restored_entries = adapter::parse_multi_sz(restored);
        check(restored_entries.size() == 1 &&
              restored_entries[0] == L"{7b3c9a52-6e1d-4f0b-9c2a-5d8e1f4a6b37}",
              "removing PodMotion GUID leaves pre-existing third-party GUID intact");

        const auto cleared = adapter::without_interface_guid(added, adapter::podmotion_winusb_interface_guid);
        check(cleared.empty(), "removing sole PodMotion GUID yields empty buffer for value deletion");
    }

    constexpr std::array<std::uint8_t, 13> buffers{0x0e, 11, 1, 5, 0x10, 0, 0xfd, 3, 0, 8, 0, 0, 0};
    constexpr std::array<std::uint8_t, 13> connected{3, 11, 0, 0x27, 0, 0xff, 0xee, 0xdd, 0xcc, 0xbb, 0xaa, 1, 1};

    {
        radio::Link link;
        check(link.open(kAddress, {}) == Result::retry, "initial state waits for the buffer inquiry");
        check(link.controller_event(buffers).has_value(), "buffer inquiry forwarded");
        check(link.controller_event(connected).has_value(), "connection forwarded");

        Result first = Result::io_error;
        std::jthread opener([&](std::stop_token stop) { first = link.open(kAddress, stop); });
        const auto deadline = std::chrono::steady_clock::now() + 3s;
        while (!link.next_to_controller()) {
            check(std::chrono::steady_clock::now() < deadline, "open queues a request from the worker");
            std::this_thread::yield();
        }
        check(link.open(kAddress, {}) == Result::busy, "concurrent open preserves the current session");
        opener.request_stop();
        opener.join();
        check(first == Result::timeout && !link.ready(), "cancellation wakes a pending open");

        const auto revision = link.revision();
        std::jthread waiter([&](std::stop_token stop) { link.wait_change(revision, stop); });
        link.reset();
        waiter.join();
        check(link.revision() != revision && !link.receive(), "reset publishes a revision and clears queued data");
        std::jthread stopped([&](std::stop_token stop) { link.wait_change(link.revision(), stop); });
        stopped.request_stop();
        stopped.join();
    }

    {
        radio::Link link;
        open_small_channel(link);
        std::mutex writer;
        const radio::Buffer payload(60, 0x5a);
        const auto parts = radio::fragment(kHandle, radio::l2cap(kPeerCid, payload), 27);
        const auto host = radio::fragment(kHandle, radio::l2cap(0x41, aap::hello), 27).front();
        for (int round = 0; round < 64; ++round) {
            check(link.transmit(payload) && next_packet(link) == parts[0], "start three-part AAP PDU");
            std::promise<void> entered;
            std::atomic_bool submitted{false};
            std::jthread windows([&](std::stop_token stop) {
                std::unique_lock lock(writer);
                entered.set_value();
                submitted = link.acquire_windows_acl(host, lock, stop);
            });
            entered.get_future().wait();
            { // The host writer must release the physical mutex to let the injector run.
                const std::lock_guard lock(writer);
                check(!submitted && !link.next_to_controller(), "blocked host cannot steal a credit");
                if (round % 2) windows.request_stop();
                for (std::size_t i = 1; i < parts.size(); ++i) {
                    check(!link.controller_event(completed) && next_packet(link) == parts[i] && !submitted,
                          "only the matching continuation is physically submitted");
                }
            }
            windows.join();
            check(submitted == (round % 2 == 0), "deferred Windows URB resumes or cancels exactly once");
            check(!link.controller_event(completed), "last private completion stays hidden");
            if (submitted) check(link.controller_event(completed).has_value(), "Windows completion stays visible");
        }
        check(link.transmit(payload) && next_packet(link) == parts[0], "start one last private PDU before Reset");
        std::promise<void> entered;
        bool submitted = false;
        std::jthread windows([&](std::stop_token stop) {
            std::unique_lock lock(writer);
            entered.set_value();
            submitted = link.acquire_windows_acl(host, lock, stop);
        });
        entered.get_future().wait();
        {
            const std::lock_guard lock(writer);
            link.windows_command(std::array<std::uint8_t, 3>{3, 0x0c, 0});
        }
        windows.join();
        check(!submitted && !link.active() && !link.next_to_controller(),
              "a controller Reset invalidates both the deferred URB and the private continuation");
    }

    {
        radio::Link link;
        open_small_channel(link);
        const auto deadline = std::chrono::steady_clock::now() + 50ms;
        link.close(deadline);
        link.close(); // Must not extend the deadline.
        const auto disconnect = next_packet(link);
        check(disconnect[8] == 6 && link.active() && !link.ready(), "await Disconnect Response");
        link.wait_change(link.revision(), {});
        const auto now = std::chrono::steady_clock::now();
        check(now >= deadline && now < deadline + 1s && link.control_fault() &&
              link.open(kAddress, {}) == Result::io_error, "silent close wakes injector and exposes an I/O fault");
        check(!link.controller_event(completed), "timeout cannot refund an outstanding private credit");
        link.reset();
        open_small_channel(link);
        check(link.ready(), "new relay generation can open after timeout");
    }
    {
        radio::Link link;
        link.controller_event(buffers);
        link.controller_event(connected);
        auto opener = std::async(std::launch::async, [&] { return link.open(kAddress, {}); });
        const auto request = next_packet(link);
        const auto cid = radio::little16(request, 14);
        radio::Buffer reply;
        for (const auto v : {kPeerCid, cid, std::uint16_t(0), std::uint16_t(0)}) radio::add_le16(reply, v);
        link.controller_acl(radio::fragment(kHandle, radio::signal(3, request[9], reply), 256).front());
        radio::Buffer params;
        radio::add_le16(params, cid);
        radio::add_le16(params, 0);
        const auto config = radio::fragment(kHandle, radio::signal(4, 13, params), 256).front();
        for (int i = 0; i < 48; ++i) link.controller_acl(config);
        check(opener.wait_for(1s) == std::future_status::ready && opener.get() == Result::io_error,
              "control queue overflow wakes an in-progress open without waiting six seconds");
    }

    // Multi-threaded handshake, fragmented reassembly, listener callback, and Windows ACL interleaving stress check.
    {
        radio::Link link;
        std::atomic_size_t listener_wakeups{0};
        link.set_listener([&] { listener_wakeups.fetch_add(1, std::memory_order_relaxed); });
        link.controller_event(buffers);
        link.controller_event(connected);

        std::atomic_bool done{false};
        std::atomic_size_t frames_delivered{0};

        std::jthread controller([&](std::stop_token stop) {
            std::uint16_t client_cid = 0;
            bool open = false;
            while (!stop.stop_requested() && !done.load(std::memory_order_relaxed)) {
                const auto rev = link.revision();
                while (const auto packet = link.next_to_controller()) {
                    const auto acl = radio::parse_acl(*packet);
                    check(acl && acl->body.size() >= 4, "valid outbound ACL packet from Link");
                    const auto cid = radio::little16(acl->body, 2);
                    const auto body = acl->body.subspan(4);
                    link.controller_event(std::array<std::uint8_t, 7>{0x13, 5, 1, 0x27, 0, 1, 0});

                    if (cid == radio::signaling_cid && body.size() >= 4) {
                        const auto code = body[0];
                        const auto id = body[1];
                        if (code == 0x02 && body.size() == 8) {
                            client_cid = radio::little16(body, 6);
                            radio::Buffer params;
                            for (const auto v : {kPeerCid, client_cid, std::uint16_t(0), std::uint16_t(0)})
                                radio::add_le16(params, v);
                            for (const auto& frag : radio::fragment(kHandle, radio::signal(0x03, id, params), 256))
                                (void)link.controller_acl(frag);

                            params.clear();
                            radio::add_le16(params, client_cid);
                            params.insert(params.end(), {0, 0, 1, 2, 0x9b, 0x06});
                            for (const auto& frag : radio::fragment(kHandle, radio::signal(0x04, 17, params), 256))
                                (void)link.controller_acl(frag);
                        } else if (code == 0x04 && body.size() >= 8) {
                            radio::Buffer params;
                            radio::add_le16(params, client_cid);
                            params.insert(params.end(), {0, 0, 0, 0});
                            for (const auto& frag : radio::fragment(kHandle, radio::signal(0x05, id, params), 256))
                                (void)link.controller_acl(frag);
                            open = true;
                        } else if (code == 0x06 && body.size() == 8) {
                            open = false;
                            for (const auto& frag : radio::fragment(kHandle, radio::signal(0x07, id, body.subspan(4)), 256))
                                (void)link.controller_acl(frag);
                        }
                    } else if (cid == kPeerCid && open) {
                        for (int k = 0; k < 2; ++k) {
                            const std::array<std::uint8_t, 12> sample{4, 0, 4, 0, 4, 0, 1, 2, 1, 88, 2, 1};
                            for (const auto& frag : radio::fragment(kHandle, radio::l2cap(client_cid, sample), 9))
                                check(!link.controller_acl(frag).has_value(), "private AAP fragments stay hidden from Windows");
                            frames_delivered.fetch_add(1, std::memory_order_relaxed);
                        }
                    }
                }
                if (!done.load(std::memory_order_relaxed)) link.wait_change(rev, stop);
            }
        });

        std::jthread windows_traffic([&] {
            const std::array<std::uint8_t, 8> a2dp{0x80, 0x60, 0x00, 0x01, 0, 0, 0, 0};
            for (int i = 0; i < 60 && !done.load(std::memory_order_relaxed); ++i) {
                link.windows_acl(radio::fragment(kHandle, radio::l2cap(0x0041, a2dp), 1021).front());
                (void)link.controller_event(std::array<std::uint8_t, 7>{0x13, 5, 1, 0x27, 0, 1, 0});
                if (i % 15 == 0) {
                    link.set_listener([&] { listener_wakeups.fetch_add(1, std::memory_order_relaxed); });
                }
                std::this_thread::sleep_for(1ms);
            }
        });

        std::stop_source stop_source;
        for (int session = 0; session < 3; ++session) {
            check(link.open(kAddress, stop_source.get_token()) == Result::ready && link.ready(),
                  "concurrent Link::open handshake succeeds");
            check(link.transmit(aap::hello), "transmit AAP hello");
            check(link.transmit(motion::service_request(16, 20'000, 1)), "transmit service_request");

            std::size_t received = 0;
            const auto deadline = std::chrono::steady_clock::now() + 2s;
            while (received < 4 && std::chrono::steady_clock::now() < deadline) {
                if (const auto frame = link.receive()) {
                    check(frame->size() == 12, "reassembled inbound frame matches payload length");
                    ++received;
                } else {
                    std::this_thread::sleep_for(1ms);
                }
            }
            check(received == 4, "received all fragmented inbound frames across threads");
            link.close();
            const auto close_deadline = std::chrono::steady_clock::now() + 2s;
            while (link.active() && std::chrono::steady_clock::now() < close_deadline) {
                std::this_thread::sleep_for(1ms);
            }
            check(!link.active() && !link.control_fault(), "Disconnect Response releases the channel");
        }

        done.store(true, std::memory_order_relaxed);
        link.reset();
        link.set_listener({});
        controller.request_stop();
        controller.join();
        windows_traffic.join();

        check(listener_wakeups.load(std::memory_order_relaxed) > 0 &&
                  frames_delivered.load(std::memory_order_relaxed) == 12,
              "listener callbacks and frame counters match expected totals");
    }

    {
        check(adapter::is_native_bluetooth_driver(L"oem287.inf", L"BTHUSB", true),
              "accept upgraded Windows Update OEM Bluetooth driver during recovery");
        check(adapter::is_native_bluetooth_driver(L"bth.inf", L"bthusb", true),
              "accept inbox Windows Bluetooth driver during recovery");
        check(!adapter::is_native_bluetooth_driver(L"winusb.inf", L"WINUSB", false),
              "reject WinUSB as native Bluetooth driver");
        check(!adapter::is_native_bluetooth_driver(L"oem287.inf", L"WINUSB", true),
              "reject non-BTHUSB service even with OEM INF");
        check(!adapter::is_native_bluetooth_driver(L"oem287.inf", L"BTHUSB", false),
              "reject non-Bluetooth class GUID");
        check(!adapter::is_native_bluetooth_driver(L"oem.inf", L"BTHUSB", true),
              "reject malformed OEM INF without numeric suffix");
    }

    std::cout << "Concurrent Link and adapter policy checks passed.\n";
}
