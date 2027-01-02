// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#include "../src/aap_requests.hpp"
#include "../src/adapter_quirks.hpp"
#include "../src/radio_hci.hpp"
#include "../src/radio_trace.hpp"

#include <cstdlib>
#include <iostream>

namespace {
void check(bool passed, const char* message) {
    if (!passed) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

void check_fragmented_signals() {
    using radio::Buffer;
    using namespace std::chrono_literals;
    const Buffer sizing{0x0e,11,1,5,0x10,0,0xfd,3,0,8,0,0,0};
    const Buffer connected{3,11,0,0x27,0,0xff,0xee,0xdd,0xcc,0xbb,0xaa,1,1};
    const Buffer lost{5,4,0,0x27,0,0x13};
    const Buffer reset{3,0x0c,0};
    const auto start = [&] {
        radio::HciMux mux;
        mux.controller_event(sizing);
        mux.controller_event(connected);
        check(mux.open(0xaabbccddeeff) == 0 && mux.next_to_controller() ==
              Buffer{0x27,0,12,0, 8,0,1,0, 2,0xe0,4,0, 1,0x10,0xf0,0xff}, "golden AAP open");
        return mux;
    };
    const Buffer config{0x27,0,16,0, 12,0,1,0, 4,0xe1,8,0, 0xe1,0,0,0,1,2,0x16,0x0a};
    const Buffer first{0x27,0x20,6,0, 6,0,1,0, 0x0a,9};
    const Buffer tail{0x27,0x10,4,0, 2,0,2,0};
    const auto submit = [](radio::HciMux& mux, const Buffer& frame, std::uint32_t capacity) {
        auto visible = radio::route_controller_transfer(mux, frame, false, capacity);
        usbip::Urb urb{};
        urb.command = usbip::command_submit;
        urb.read = true;
        urb.length = capacity;
        (void)usbip::urb_reply(urb, 0, static_cast<std::uint32_t>(visible.size()), visible);
        return visible;
    };
    {
        auto mux = start();
        check(submit(mux, first, 64).empty() && submit(mux, tail, 9) ==
              Buffer{0x27,0x20,5,0, 6,0,1,0,0x0a}, "Windows-only signal waits for completion and uses actual IN capacity");
        check(mux.drain_bulk(4) == Buffer{} && mux.drain_bulk(6) == Buffer{0x27,0x10,2,0,9,2} &&
              mux.drain_bulk(20) == Buffer{0x27,0x10,3,0,0,2,0} && !mux.drain_bulk(20) &&
              !mux.next_to_controller(), "Windows PB and bytes survive changing URB sizes and a short header buffer");
    }
    {
        auto mux = start();
        check(submit(mux, {0x27,0x20,7,0, 12,0,1,0,3,0xe0,8}, 11).empty() &&
              submit(mux, {0x27,0x10,9,0, 0,0xe1,0,0xf0,0xff,0,0,0,0}, 13).empty() &&
              !mux.drain_bulk(64) && mux.next_to_controller() == config && !mux.next_to_controller(),
              "private-only fragmented Connection Response produces one config and zero Windows bytes");
    }
    {
        auto mux = start();
        check(submit(mux, {0x27,0x20,8,0, 18,0,1,0, 3,0xe0,8,0}, 12).empty() &&
              submit(mux, {0x27,0x10,8,0, 0xe1,0,0xf0,0xff,0,0,0,0}, 12).empty() &&
              !mux.next_to_controller(), "do not commit even a complete private command before the compound SDU ends");
        check(submit(mux, {0x27,0x10,6,0, 0x0a,9,2,0,2,0}, 10) == first &&
              mux.drain_bulk(8) == tail && !mux.drain_bulk(64) && mux.next_to_controller() == config &&
              !mux.next_to_controller(), "three-fragment mixed SDU strips AAP, rewrites length and preserves Windows bytes");
    }
    {
        radio::HciMux mux;
        mux.controller_event(sizing);
        mux.controller_event(connected);
        const Buffer request{0x27,0,7,0, 8,0,1,0,2,1,4};
        const Buffer cid{0x27,0x10,5,0, 0,1,0,0xf0,0xff};
        check(mux.windows_acl(request) && mux.open(0xaabbccddeeff) == -11 &&
              mux.windows_acl(cid) && mux.tracked_windows_cids(0x27) == 1 && mux.open(0xaabbccddeeff) == 0,
              "do not allocate the private CID in the middle of a Windows connection request");
        const auto open = mux.next_to_controller();
        check(open && radio::little16(*open, 14) == 0xffef, "fragmented Windows CID is excluded from private allocation");
        const auto t = radio::HciMux::Clock::now();
        check(!mux.controller_acl(first, t) && !mux.controller_acl(tail, t + 2s),
              "expired signal cannot expose an orphan continuation");
        check(!mux.controller_acl(Buffer{0x27,0x20,4,0, 0xff,0xff,1,0}) && !mux.controller_acl(tail),
              "over-budget signal and its tails are dropped");
        check(!mux.controller_acl(first) && !mux.controller_acl(first) &&
              mux.controller_acl(tail) == Buffer{0x27,0x20,10,0, 6,0,1,0,0x0a,9,2,0,2,0},
              "new start replaces an incomplete signal");
        check(submit(mux, first, 10).empty() && !submit(mux, tail, 8).empty(), "stage pending signal for disconnect");
        mux.controller_event(lost);
        check(!mux.drain_bulk(64) && mux.tracked_windows_cids(0x27) == 0, "disconnect forgets queued tails and CIDs");
        check(mux.windows_acl(request) && submit(mux, first, 10).empty() && !submit(mux, tail, 8).empty(),
              "stage both directions for Reset");
        mux.windows_command(reset);
        check(!mux.drain_bulk(64) && mux.windows_acl(cid) && !mux.tracked_windows_cids(0x27),
              "Reset discards pending IN and OUT state");
    }
    {
        radio::HciMux mux;
        auto other = first;
        other[0] = 0x28;
        auto both = tail;
        both.insert(both.end(), {0x28,0x10,4,0,2,0,2,0});
        check(submit(mux, first, 10).empty() && submit(mux, other, 10).empty() &&
              submit(mux, both, 16) == Buffer{0x27,0x20,10,0, 6,0,1,0,0x0a,9,2,0,2,0} &&
              mux.drain_bulk(14) == Buffer{0x28,0x20,10,0, 6,0,1,0,0x0a,9,2,0,2,0} && !mux.drain_bulk(16),
              "two handles ending in one transfer preserve completion order without exceeding the URB");
    }
}

void check_usb_trace() {
    using adapter::Vendor;
    usbip::Urb control{};
    control.length = 9;
    control.setup = {0x21,0,0,0,1,0,9,0};
    const usbip::Buffer outgoing{0x05,0xfc,6,0xaa,0xbb,0xcc,0xdd,0xee,0xff};
    check(radio::format_control_trace(control, 9, 0, 0, outgoing) ==
              "CTRL OUT 21/00 val=0 idx=1 req=9 act=9 st=0 w32=0 op=0xfc05 len=6",
          "control log shows only the HCI command header, even with address bytes in the request");
    control.setup[0] = 0x20;
    check(radio::format_control_trace(control, 2, -5, 31, usbip::Bytes(outgoing).first(2)) ==
              "CTRL OUT 20/00 val=0 idx=1 req=9 act=2 st=-5 w32=31",
          "an incomplete HCI command header supplies no opcode or parameter length");
    control.setup = {0x80,6,3,3,9,4,9,0};
    control.read = true;
    check(radio::format_control_trace(control, 9, 0, 0, outgoing) ==
              "CTRL IN 80/06 val=303 idx=409 req=9 act=9 st=0 w32=0",
          "descriptor replies expose setup fields but no serial or response payload");

    const usbip::Buffer address_complete{0x0e,10,1,0x09,0x10,0,0xaa,0xbb,0xcc,0xdd,0xee,0xff};
    check(radio::format_pipe_trace(0x81, 12, 0, 0, address_complete, Vendor::intel) ==
              "PIPE ep=0x81 act=12 st=0 w32=0 evt=0x0e op=0x1009 rc=0x00",
          "Command Complete reports its opcode and status without the address");
    const usbip::Buffer command_status{0x0f,4,0x0c,1,0x03,0x0c};
    check(radio::format_pipe_trace(0x81, 6, 0, 0, command_status, Vendor::intel) ==
              "PIPE ep=0x81 act=6 st=0 w32=0 evt=0x0f op=0x0c03 rc=0x0c",
          "Command Status reads its different opcode and status offsets");
    check(radio::format_pipe_trace(0x81, 2, 0, 0, command_status, Vendor::intel) ==
              "PIPE ep=0x81 act=2 st=0 w32=0 evt=0x0f",
          "a short completion ignores bytes beyond its actual length");
    const usbip::Buffer credit_and_status{0x0e,3,1,0,0,0x0f,4,0,1,3,0x0c};
    check(radio::format_pipe_trace(0x81, 11, 0, 0, credit_and_status, Vendor::intel) ==
              "PIPE ep=0x81 act=11 st=0 w32=0 evt=0x0e",
          "the next HCI event does not supply the first event's return status");

    const usbip::Buffer intel_complete{0x0e,5,1,0x05,0xfc,0,0xab};
    check(radio::format_pipe_trace(0x81, 7, 0, 0, intel_complete, Vendor::intel) ==
              "PIPE ep=0x81 act=7 st=0 w32=0 evt=0x0e op=0xfc05 rc=0x00" &&
          radio::format_pipe_trace(0x81, 7, 0, 0, intel_complete, Vendor::other) ==
              "PIPE ep=0x81 act=7 st=0 w32=0 evt=0x0e op=0xfc05",
          "vendor-specific return data is decoded only for a known status layout");
    const usbip::Buffer vendor_event{0xff,3,0x06,0xab,0xcd};
    check(radio::format_pipe_trace(0x81, 5, 0, 0, vendor_event, Vendor::intel) ==
              "PIPE ep=0x81 act=5 st=0 w32=0 evt=0xff sub=0x06" &&
          radio::format_pipe_trace(0x81, 5, 0, 0, vendor_event, Vendor::other) ==
              "PIPE ep=0x81 act=5 st=0 w32=0 evt=0xff",
          "the Intel subevent is logged without its firmware response payload");
    check(radio::format_pipe_trace(0x02, 5, 0, 0, {}, Vendor::intel) == "PIPE ep=0x02 act=5 st=0 w32=0",
          "bulk completions have only transfer status metadata");
}
}  // namespace

int main() {
    check_usb_trace();
    check_fragmented_signals();
    check(adapter::winusb_interface_ready(false, true, false, 0, L"WinUSB.INF", L"WinUsb"),
          "accept a started physical WinUSB device regardless of property casing");
    check(!adapter::winusb_interface_ready(true, true, false, 0, L"winusb.inf", L"WINUSB"),
          "reject a WinUSB device under a USB/IP controller");
    check(!adapter::winusb_interface_ready(false, false, false, 0, L"winusb.inf", L"WINUSB") &&
          !adapter::winusb_interface_ready(false, true, true, 0, L"winusb.inf", L"WINUSB") &&
          !adapter::winusb_interface_ready(false, true, false, 10, L"winusb.inf", L"WINUSB"),
          "require a started PnP node with no restart or problem code");
    check(!adapter::winusb_interface_ready(false, true, false, 0, L"bth.inf", L"WINUSB") &&
          !adapter::winusb_interface_ready(false, true, false, 0, L"winusb.inf", L"BTHUSB") &&
          !adapter::winusb_interface_ready(false, true, false, 0, L"winusb.inf", L""),
          "require both the WinUSB INF and the WinUSB function service");
    check(!adapter::startup_port_reset_due(adapter::Vendor::intel, 0) &&
          !adapter::startup_port_reset_due(adapter::Vendor::intel, 1) &&
          adapter::startup_port_reset_due(adapter::Vendor::intel, 2) &&
          !adapter::startup_port_reset_due(adapter::Vendor::mediatek, 0) &&
          adapter::startup_port_reset_due(adapter::Vendor::mediatek, 1),
          "retry Intel enumeration before allowing the startup port reset");

    constexpr std::array<std::uint32_t, 5> expected_speeds{2, 2, 2, 3, 3};
    for (usbip::Byte speed = 0; speed < expected_speeds.size(); ++speed)
        check(usbip::wire_speed_from_winusb(speed) == expected_speeds[speed],
              "map WinUSB speed to full or high speed for the virtual Bluetooth device");

    usbip::Buffer iso_header(usbip::urb_header_size);
    iso_header[3] = 1;
    iso_header[15] = 1;
    iso_header[19] = 3;
    iso_header[27] = 64;
    iso_header[35] = 1;
    const auto iso = usbip::parse_urb(iso_header);
    check(iso && iso->iso_packets == 1, "parse the isochronous header as a separate transfer");
    usbip::Buffer iso_packet(usbip::iso_descriptor_size);
    iso_packet[7] = 64;
    const auto iso_reply = usbip::failed_iso_reply(*iso, -95, iso_packet);
    check(iso_reply.size() == usbip::urb_header_size + usbip::iso_descriptor_size && usbip::get32(iso_reply, 32) == 1 &&
              usbip::get32(iso_reply, 36) == 1 && usbip::get32(iso_reply, 60) == static_cast<std::uint32_t>(-95),
          "reject the unsupported microphone transfer without dropping the USB/IP connection");

    const usbip::Buffer composite{
        9,2,52,0,2,1,0,0x80,50, 9,4,0,0,3,0xe0,1,1,0,
        7,5,0x81,3,16,0,1, 7,5,0x82,2,0,2,0, 7,5,0x02,2,0,2,0,
        9,4,1,0,0,0xff,0,0,0, 4,0x24,0,0
    };
    const auto classic = usbip::classic_hci_configuration(composite, 0x81, 0x82, 0x02);
    check(classic && classic->size() == 39 && (*classic)[2] == 39 && (*classic)[4] == 1 &&
              (*classic)[13] == 3 && classic->back() == 0,
          "export only the three standard HCI endpoints of the composite controller");
    check(!usbip::classic_hci_configuration(composite, 0x85, 0x82, 0x02),
          "reject a controller whose selected endpoints are missing");
    auto extended_endpoint = composite;
    extended_endpoint[18] = 9;
    extended_endpoint.insert(extended_endpoint.begin() + 25, {1, 0x82});
    extended_endpoint[2] += 2;
    check(classic && usbip::classic_hci_configuration(extended_endpoint, 0x81, 0x82, 0x02) == classic,
          "normalize a nine-byte endpoint descriptor to the standard seven-byte export");
    auto classic_sco = composite;
    classic_sco.resize(48);
    classic_sco[44] = 0xe0;
    classic_sco[45] = 1;
    classic_sco[46] = 1;
    classic_sco.insert(classic_sco.end(), {
        9,4,1,1,2,0xe0,1,1,0, 9,5,0x83,1,16,0,1,0,0, 6,0x30,0,0,16,0, 7,5,0x03,1,16,0,1,
        9,4,1,2,2,0xe0,1,1,0, 7,5,0x83,1,24,0,1, 7,5,0x03,1,24,0,1});
    classic_sco[2] = static_cast<usbip::Byte>(classic_sco.size());
    classic_sco[7] |= 0x20;
    auto expected_sco = *classic;
    expected_sco[4] = 2;
    expected_sco.insert(expected_sco.end(), {
        9,4,1,0,0,0xe0,1,1,0,
        9,4,1,1,2,0xe0,1,1,0, 7,5,0x83,1,16,0,1, 7,5,0x03,1,16,0,1,
        9,4,1,2,2,0xe0,1,1,0, 7,5,0x83,1,24,0,1, 7,5,0x03,1,24,0,1});
    expected_sco[2] = static_cast<usbip::Byte>(expected_sco.size());
    const auto with_sco = usbip::classic_hci_configuration(classic_sco, 0x81, 0x82, 0x02, true);
    check(with_sco == expected_sco, "export all SCO settings with USB 2.0 endpoints and remote wakeup cleared");
    auto classic_with_dfu = classic_sco;
    classic_with_dfu[4] = 3;
    classic_with_dfu.insert(classic_with_dfu.end(), {9,4,2,0,0,0xfe,1,1,0});
    classic_with_dfu[2] = static_cast<usbip::Byte>(classic_with_dfu.size());
    check(usbip::classic_hci_configuration(classic_with_dfu, 0x81, 0x82, 0x02, true) == expected_sco,
          "keep the entire SCO interface and omit DFU in a three-interface configuration");
    check(usbip::classic_hci_configuration(composite, 0x81, 0x82, 0x02, true) == classic,
          "omit an unrelated second interface even when SCO export is requested");
    check(usbip::classic_hci_configuration(classic_sco, 0x81, 0x82, 0x02) == classic,
          "keep the one-interface export when SCO is not requested");
    constexpr std::size_t first_active_sco = 48;
    auto wrong_count = classic_sco;
    wrong_count[first_active_sco + 4] = 3;
    check(!usbip::classic_hci_configuration(wrong_count, 0x81, 0x82, 0x02, true),
          "reject a SCO alternate with too few isochronous endpoints even if the next alternate has endpoints");
    wrong_count[first_active_sco + 4] = 1;
    check(!usbip::classic_hci_configuration(wrong_count, 0x81, 0x82, 0x02, true),
          "reject a SCO alternate with more isochronous endpoints than it declares");
    auto wrong_endpoint_type = classic_sco;
    wrong_endpoint_type[first_active_sco + 9 + 3] = 2;
    check(!usbip::classic_hci_configuration(wrong_endpoint_type, 0x81, 0x82, 0x02, true),
          "reject a bulk endpoint in an advertised SCO alternate");

    // Intel AX201 (8087:0026) 200-byte configuration: Interface 1 Alt 0 declares 2 zero-bandwidth iso endpoints.
    usbip::Buffer ax201_config = *classic;
    ax201_config[4] = 2;
    ax201_config[7] |= 0x20;
    const std::array<std::uint8_t, 7> ax201_pkt{0, 9, 17, 25, 33, 49, 63};
    for (std::uint8_t alt = 0; alt < ax201_pkt.size(); ++alt) {
        ax201_config.insert(ax201_config.end(), {
            9, 4, 1, alt, 2, 0xe0, 1, 1, 0,
            7, 5, 0x83, 1, ax201_pkt[alt], 0, 1,
            7, 5, 0x03, 1, ax201_pkt[alt], 0, 1});
    }
    ax201_config[2] = static_cast<usbip::Byte>(ax201_config.size());
    ax201_config[3] = static_cast<usbip::Byte>(ax201_config.size() >> 8);
    auto expected_ax201 = ax201_config;
    expected_ax201[7] &= ~0x20;
    const auto ax201_exported = usbip::classic_hci_configuration(ax201_config, 0x81, 0x82, 0x02, true);
    check(ax201_config.size() == 200 && ax201_exported == expected_ax201,
          "preserve the full 200-byte Intel AX201 SCO table including Alt 0 zero-bandwidth iso endpoints");
    auto bad_alt0_bulk = ax201_config;
    bad_alt0_bulk[39 + 9 + 3] = 2;
    check(!usbip::classic_hci_configuration(bad_alt0_bulk, 0x81, 0x82, 0x02, true),
          "reject non-isochronous endpoints declared under SCO Alt 0");

    const std::array<usbip::Byte, 18> multi_config_device{18,1,0,2,0xe0,1,1,64,0x87,0x80,0x26,0,0,1,0,0,0,2};
    const auto sco_device = usbip::from_descriptors(multi_config_device, *with_sco, usbip::wire_speed_from_winusb(1));
    check(sco_device && sco_device->interfaces.size() == 2 && sco_device->interfaces[1].number == 1,
          "report two interfaces consistently in the USB/IP device identity");
    constexpr auto speed_offset = usbip::operation_size + 256 + usbip::bus_id_size + 8;
    const auto import_reply = usbip::device_reply(usbip::request_import, &*sco_device);
    check(usbip::get32(import_reply, speed_offset) == 2, "advertise the full-speed radio as full speed in OP_REP_IMPORT");
    if (classic) {
        const auto parsed = usbip::from_descriptors(multi_config_device, *classic, 2);
        check(parsed && parsed->configuration_count == 2, "parse a physical device with multiple configurations");
        auto invalid_device = multi_config_device;
        invalid_device[17] = 0;
        check(!usbip::from_descriptors(invalid_device, *classic, 2), "reject a zero configuration count");
    }
    usbip::Buffer mediatek(composite.begin(), composite.begin() + 39);
    mediatek[2] = 57;
    mediatek[4] = 3;
    mediatek[7] = 0xe0;
    mediatek.insert(mediatek.end(), {9,4,1,0,0,0xe0,1,1,0, 9,4,2,0,0,0xe0,1,1,0});
    const auto associated = usbip::mediatek_configuration(mediatek);
    const usbip::Buffer expected_mediatek{
        9,2,65,0,3,1,0,0xc0,50, 8,11,0,3,0xe0,1,1,0,
        9,4,0,0,3,0xe0,1,1,0, 7,5,0x81,3,16,0,1, 7,5,0x82,2,0,2,0, 7,5,0x02,2,0,2,0,
        9,4,1,0,0,0xe0,1,1,0, 9,4,2,0,0,0xe0,1,1,0
    };
    check(associated == expected_mediatek, "keep the established 0489:E111 export byte for byte");
    auto native_association = expected_mediatek;
    native_association[7] |= 0x20;
    native_association[16] = 5;
    auto expected_native = native_association;
    expected_native[7] &= ~0x20;
    check(usbip::mediatek_configuration(native_association) == expected_native,
          "preserve the native MediaTek association and clear the remote wake bit");
    native_association[12] = 2;
    check(!usbip::mediatek_configuration(native_association), "reject an association that omits a MediaTek interface");
    check(usbip::mediatek_control(std::array<std::uint8_t, 8>{0xc2,1,2,0x70,0x10,0x86,4,0}) ==
              usbip::MediatekControl::register_read &&
          usbip::mediatek_control(std::array<std::uint8_t, 8>{0x42,2,2,0x70,0x10,0x86,4,0}) ==
              usbip::MediatekControl::acknowledge,
          "route MediaTek register reads and keep OEM writes away from the live controller");

    constexpr std::uint16_t handle = 0x27;
    const std::array<std::uint8_t, 13> buffer_size{0x0e,11,1,5,0x10,0,0xfd,3,0,8,0,0,0};
    const std::array<std::uint8_t, 13> connected{3,11,0,0x27,0,0xff,0xee,0xdd,0xcc,0xbb,0xaa,1,1};
    const std::array<std::uint8_t, 7> completion{0x13,5,1,0x27,0,1,0};

    {
        radio::HciMux startup;
        const radio::Buffer secure_send{0x09,0xfc,4,0,0x11,0x22,0x33};
        radio::observe_windows_acl_transfer(startup, secure_send);
        auto padded = secure_send;
        padded.push_back(0);
        radio::observe_windows_acl_transfer(startup, padded);  // Also exercise an ACL-sized transfer.
        for (const auto& event : {radio::Buffer{0x0e,4,1,0x09,0xfc,0}, radio::Buffer{0xff,3,0x06,0,0}}) {
            const radio::Buffer header(event.begin(), event.begin() + 2);
            check(radio::route_controller_transfer(startup, header, false) == header &&
                  radio::route_controller_transfer(startup, event, false) == event,
                  "pass Intel firmware events and two-byte fragments unchanged on bulk IN");
        }
        check(startup.open(0xaabbccddeeff) == -11 && !startup.next_to_controller(),
              "firmware traffic leaves the ACL mux waiting for normal HCI startup");

        auto intel_connected = connected;
        auto intel_completion = completion;
        // Use the handle a mistaken ACL decoder would take from opcode 0xFC09.
        intel_connected[3] = intel_completion[3] = 0x09;
        intel_connected[4] = intel_completion[4] = 0x0c;
        const auto sizing = radio::route_controller_transfer(startup, buffer_size, true);
        check(sizing.size() == buffer_size.size() && radio::little16(sizing, 9) == 6,
              "reserve two ACL credits during normal Intel HCI startup");
        check(radio::route_controller_transfer(startup, intel_connected, true) ==
                  radio::Buffer(intel_connected.begin(), intel_connected.end()) &&
              startup.open(0xaabbccddeeff) == 0 && startup.next_to_controller() &&
              radio::route_controller_transfer(startup, intel_completion, true).empty(),
              "Secure Send does not account for a Windows ACL write before the private completion");

        startup.windows_command(std::array<std::uint8_t, 3>{0x03,0x0c,0});
        const radio::Buffer reset_complete{0x0e,4,1,0x03,0x0c,0};
        check(radio::route_controller_transfer(startup, reset_complete, true) == reset_complete &&
              !startup.active() && startup.open(0xaabbccddeeff) == -11 && !startup.next_to_controller(),
              "the Windows HCI Reset clears mux state and forwards the completion event");
    }

    for (std::uint8_t mtu = 0; mtu < 4; ++mtu) {
        radio::HciMux invalid_mux;
        auto invalid_size = buffer_size;
        invalid_size[6] = mtu;
        invalid_size[7] = 0;
        const auto visible_size = invalid_mux.controller_event(invalid_size);
        check(visible_size && radio::little16(*visible_size, 9) == 8 && invalid_mux.open(0xaabbccddeeff) == -11,
              "invalid ACL MTU reserves no buffers and cannot open AAP");
    }
    radio::HciMux mux;
    check(mux.open(0xaabbccddeeff) == -11, "wait for the controller buffer inquiry during automatic startup");
    const auto forwarded_size = mux.controller_event(buffer_size);
    check(forwarded_size && radio::little16(*forwarded_size, 9) == 6, "reserve two real ACL credits");
    check(mux.controller_event(connected).has_value(), "Windows still receives the connection event");
    check(mux.open(0xaabbccddeeff) == 0, "open a private channel on the paired Classic ACL link");

    const auto request = mux.next_to_controller();
    check(request.has_value(), "send a Connection Request");
    const auto req = radio::parse_acl(*request);
    check(req && req->handle == handle && req->body[4] == 2 && radio::little16(req->body, 8) == 0x1001,
          "connection targets AAP PSM on the selected link");
    const auto channel = radio::little16(req->body, 10);
    const auto connect_id = req->body[5];
    check(!mux.controller_event(completion), "private transmit credit stays out of Windows' completion event");

    radio::Buffer response;
    for (const auto value : {std::uint16_t(0xe1), channel, std::uint16_t(0), std::uint16_t(0)}) radio::add_le16(response, value);
    const auto peer_open = radio::signal(3, connect_id, response);
    const auto windows_signal = radio::signal(0x0a, 9, std::array<std::uint8_t, 2>{2,0});
    radio::Buffer mixed(peer_open.begin() + 4, peer_open.end());
    mixed.insert(mixed.end(), windows_signal.begin() + 4, windows_signal.end());
    const auto shared = radio::fragment(handle, radio::l2cap(1, mixed), 1021).front();
    const auto visible = mux.controller_acl(shared);
    check(visible && radio::parse_acl(*visible)->body.size() == windows_signal.size() &&
          (*visible)[8] == 0x0a, "mixed signaling retains Windows commands and hides only the private response");

    const auto configure = mux.next_to_controller();
    check(configure && (*configure)[8] == 4, "an accepted channel requests its incoming MTU");
    const auto config_id = (*configure)[9];
    response.clear();
    radio::add_le16(response, channel);
    response.insert(response.end(), {0,0,0,0});
    check(!mux.controller_acl(radio::fragment(handle, radio::signal(5, config_id, response), 1021).front()),
          "consume configuration response for the private CID");
    response.resize(4);
    response.insert(response.end(), {1,2,0xa0,2});
    check(!mux.controller_acl(radio::fragment(handle, radio::signal(4, 77, response), 1021).front()) && mux.ready(),
          "the peer and local configuration must both complete");
    const auto reply = mux.next_to_controller();
    check(reply && (*reply)[8] == 5 && radio::little16(*reply, 12) == 0xe1,
          "reply with the source CID as allocated by the peer");
    check(!mux.next_to_controller(), "no extra writes queued after negotiation");

    const auto data = std::array<std::uint8_t, 9>{1,2,3,4,5,6,7,8,9};
    const auto fragments = radio::fragment(handle, radio::l2cap(channel, data), 7);
    for (const auto& frame : radio::fragment(handle, radio::l2cap(channel, radio::Buffer(radio::preferred_mtu + 1)), 27))
        check(!mux.controller_acl(frame) && !mux.receive(), "oversize private PDU and its continuations stay hidden");
    const radio::Buffer maximum(radio::preferred_mtu, 42);
    for (const auto& frame : radio::fragment(handle, radio::l2cap(channel, maximum), 27))
        check(!mux.controller_acl(frame), "maximum negotiated private PDU stays hidden");
    check(mux.receive() == maximum, "new valid first fragment recovers after oversized input");
    check(fragments.size() == 2, "fixture has a fragmented AAP report");
    check(!mux.controller_acl(fragments.front()) && !mux.receive(), "incomplete AAP report remains private");
    check(!mux.controller_acl(fragments.back()) && mux.receive() == radio::Buffer(data.begin(), data.end()),
          "reassemble and deliver the private report");
    mux.windows_acl(radio::fragment(handle, radio::l2cap(0x4a, data), 1021).front());
    check(mux.transmit(data) && !mux.next_to_controller(), "a third local packet cannot consume Windows' credits");
    auto combined = completion;
    combined[5] = 3;
    const auto host_count = mux.controller_event(combined);
    check(host_count && (*host_count)[5] == 1 && mux.next_to_controller().has_value(),
          "remove two local completions and report the Windows packet");
    check(mux.transmit(data), "queue the last AAP request");
    mux.close();
    mux.close();
    const auto last_request = mux.next_to_controller();
    check(last_request && radio::little16(*last_request, 6) == 0xe1, "send the last request before disconnecting");
    auto local_completions = completion;
    local_completions[5] = 2;
    check(!mux.controller_event(local_completions), "both outstanding local requests completed");
    const auto disconnect = mux.next_to_controller();
    check(disconnect && (*disconnect)[8] == 6, "queue exactly one disconnect");
    check(mux.controller_event(std::array<std::uint8_t, 6>{5,4,0,0x27,0,0x13}).has_value() && !mux.active(),
          "link loss releases private channel state while Windows sees its event");

    usbip::Buffer unlink_nonzero_ep(usbip::urb_header_size, 0);
    unlink_nonzero_ep[3] = usbip::command_unlink;
    unlink_nonzero_ep[7] = 42;
    unlink_nonzero_ep[19] = 3;  // Non-zero endpoint must still be accepted per USB/IP spec.
    unlink_nonzero_ep[23] = 41;
    const auto parsed_unlink = usbip::parse_urb(unlink_nonzero_ep);
    check(parsed_unlink && parsed_unlink->command == usbip::command_unlink && parsed_unlink->unlink_sequence == 41,
          "accept CMD_UNLINK headers even when endpoint field is non-zero");

    bool starts_stream = false;
    check(aap::allowed_request(aap::hello, &starts_stream) && !starts_stream, "allow AAP hello handshake");
    check(aap::allowed_request(aap::features, &starts_stream) && !starts_stream, "allow AAP features request");
    check(aap::allowed_request(aap::notifications, &starts_stream) && !starts_stream, "allow AAP notifications request");
    check(aap::allowed_request(motion::service_request(16, 20'000, 1), &starts_stream) && starts_stream,
          "allow 50 Hz service 16 start request");
    check(aap::allowed_request(motion::service_request(14, 10'000, 9), &starts_stream) && starts_stream,
          "allow 100 Hz service 14 start request");
    check(aap::allowed_request(motion::service_request(6, 0, 2), &starts_stream) && !starts_stream,
          "allow stop request with zero interval");
    check(aap::allowed_request(motion::service_request(20, 20'000, 1), &starts_stream) && starts_stream,
          "allow SensorDataWX service probe IDs within 1..31");
    check(!aap::allowed_request(motion::service_request(0, 20'000, 1)) &&
          !aap::allowed_request(motion::service_request(32, 20'000, 1)),
          "reject out-of-range sensor service IDs");
    check(!aap::allowed_request(motion::service_request(16, 5'000, 1)), "reject excessively fast sensor interval");
    check(!aap::allowed_request(motion::service_request(16, 200'000, 1)), "reject excessively slow sensor interval");
    const std::array<std::uint8_t, 12> arbitrary_anc{4, 0, 4, 0, 0x09, 0, 0x0d, 0x02, 0, 0, 0, 0};
    check(!aap::allowed_request(arbitrary_anc), "reject arbitrary non-sensor AAP control commands");

    radio::HciMux cid_mux;
    cid_mux.controller_event(buffer_size);
    cid_mux.controller_event(connected);
    const std::array<std::uint8_t, 4> win_conn_req{0x01, 0x00, 0x44, 0x00};
    cid_mux.windows_acl(radio::fragment(handle, radio::signal(0x02, 1, win_conn_req), 1021).front());
    const std::array<std::uint8_t, 8> win_conn_rsp{0x45, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00};
    cid_mux.windows_acl(radio::fragment(handle, radio::signal(0x03, 2, win_conn_rsp), 1021).front());
    check(cid_mux.tracked_windows_cids(handle) == 2, "track both outbound and inbound Windows L2CAP CIDs");
    const std::array<std::uint8_t, 4> peer_disc_rsp{0x90, 0x00, 0x44, 0x00};
    cid_mux.controller_acl(radio::fragment(handle, radio::signal(0x07, 3, peer_disc_rsp), 1021).front());
    check(cid_mux.tracked_windows_cids(handle) == 1, "forget Windows CID when peer acknowledges disconnect");
    const std::array<std::uint8_t, 4> win_disc_rsp{0x45, 0x00, 0x80, 0x00};
    cid_mux.windows_acl(radio::fragment(handle, radio::signal(0x07, 4, win_disc_rsp), 1021).front());
    check(cid_mux.tracked_windows_cids(handle) == 0, "forget Windows CID when Windows acknowledges peer disconnect");

    // Small ACL MTU (27 bytes) outbound L2CAP fragmentation and per-fragment Credits accounting.
    {
        radio::HciMux small_mux;
        const std::array<std::uint8_t, 13> small_buffers{0x0e, 11, 1, 5, 0x10, 0, 27, 0, 0, 8, 0, 0, 0};
        const auto small_fwd = small_mux.controller_event(small_buffers);
        check(small_fwd && radio::little16(*small_fwd, 9) == 6, "reserve 2 credits on small-MTU controller");
        small_mux.controller_event(connected);
        check(small_mux.open(0xaabbccddeeff) == 0, "open AAP on small-MTU controller");

        const auto open_req = small_mux.next_to_controller();
        check(open_req.has_value(), "small-MTU connection request queued");
        const auto open_acl = radio::parse_acl(*open_req);
        const auto local_cid = radio::little16(open_acl->body, 10);
        const auto open_id = open_acl->body[5];
        check(!small_mux.controller_event(completion), "complete small-MTU connection request credit");

        radio::Buffer rsp;
        for (const auto v : {std::uint16_t(0x00e2), local_cid, std::uint16_t(0), std::uint16_t(0)}) radio::add_le16(rsp, v);
        small_mux.controller_acl(radio::fragment(handle, radio::signal(3, open_id, rsp), 1021).front());
        const auto cfg_req = small_mux.next_to_controller();
        check(cfg_req.has_value(), "small-MTU config request queued");
        const auto cfg_id = (*cfg_req)[9];
        check(!small_mux.controller_event(completion), "complete small-MTU config request credit");

        rsp.clear();
        radio::add_le16(rsp, local_cid);
        rsp.insert(rsp.end(), {0, 0, 0, 0});
        small_mux.controller_acl(radio::fragment(handle, radio::signal(5, cfg_id, rsp), 1021).front());
        rsp.resize(4);
        rsp.insert(rsp.end(), {1, 2, 0xa0, 2});
        small_mux.controller_acl(radio::fragment(handle, radio::signal(4, 55, rsp), 1021).front());
        check(small_mux.ready(), "small-MTU channel becomes ready");
        check(small_mux.next_to_controller().has_value(), "send small-MTU config response");
        check(!small_mux.controller_event(completion), "complete small-MTU config response credit");

        // A peer configuration flood can consume the Disconnect slot even
        // though normal data enqueues reserve it.
        auto full = small_mux;
        const auto configure_peer = radio::fragment(handle, radio::signal(4, 56, rsp), 27).front();
        for (int i = 0; i < 48; ++i) full.controller_acl(configure_peer);
        check(full.ready() && !full.control_fault(), "48 control responses fit exactly");
        auto failed_close = full;
        failed_close.close();
        check(failed_close.control_fault() && !failed_close.ready() && failed_close.open(0xaabbccddeeff) == -5,
              "Disconnect enqueue failure is observable, not perpetual busy");
        full.controller_acl(configure_peer);
        check(full.control_fault() && !full.ready() && !full.transmit(aap::hello) && !full.next_to_controller(),
              "failed configuration response stops private traffic");
        full.controller_event(std::array<std::uint8_t, 6>{5,4,0,0x27,0,0x13});
        check(!full.control_fault() && !full.active(), "physical disconnect clears the failed session");

        // 27-byte SensorDataWX request -> 31-byte L2CAP PDU -> 2 ACL fragments (27 + 4) at acl_mtu=27.
        const auto req_payload = motion::service_request(16, 20'000, 1);
        check(small_mux.transmit(req_payload), "enqueue 2-fragment SensorDataWX request on acl_mtu=27");
        const auto f1 = small_mux.next_to_controller();
        const auto f2 = small_mux.next_to_controller();
        check(f1 && f2 && !small_mux.next_to_controller(), "emit both fragments using the 2 reserved credits");
        const auto p1 = radio::parse_acl(*f1);
        const auto p2 = radio::parse_acl(*f2);
        check(p1 && p1->first && p1->body.size() == 27 && p2 && !p2->first && p2->body.size() == 4,
              "first fragment is PB=first (27B) and second is PB=continuing (4B)");
        radio::Reassembly reassembler;
        check(!reassembler.append(*p1).has_value(), "first fragment alone is incomplete");
        const auto full_pdu = reassembler.append(*p2);
        check(full_pdu && full_pdu->size() == 31 &&
                  std::equal(req_payload.begin(), req_payload.end(), full_pdu->begin() + 4, full_pdu->end()),
              "outbound multi-fragment L2CAP PDU reassembles identically to original SensorDataWX request");

        // Complete both fragments without leaking to Windows.
        auto two_done = completion;
        two_done[5] = 2;
        check(!small_mux.controller_event(two_done), "both private fragments accounted in Credits");

        // 60-byte payload -> 64-byte L2CAP PDU -> 3 ACL fragments (27 + 27 + 10), spanning credit exhaustion.
        radio::Buffer big_payload(60);
        for (std::size_t i = 0; i < big_payload.size(); ++i) big_payload[i] = static_cast<std::uint8_t>(i * 3 + 1);
        check(small_mux.transmit(big_payload), "enqueue 3-fragment payload on acl_mtu=27");
        const auto b1 = small_mux.next_to_controller();
        const auto b2 = small_mux.next_to_controller();
        check(b1 && b2 && !small_mux.next_to_controller(), "3rd fragment pauses until a reserved credit completes");
        check(!small_mux.controller_event(completion), "1 private credit returns");
        const auto b3 = small_mux.next_to_controller();
        check(b3 && !small_mux.next_to_controller(), "3rd fragment transmits once credit is freed");
        check(!reassembler.append(*radio::parse_acl(*b1)).has_value(), "3-frag part 1");
        check(!reassembler.append(*radio::parse_acl(*b2)).has_value(), "3-frag part 2");
        const auto big_pdu = reassembler.append(*radio::parse_acl(*b3));
        check(big_pdu && big_pdu->size() == 64 &&
                  std::equal(big_payload.begin(), big_payload.end(), big_pdu->begin() + 4, big_pdu->end()),
              "3-fragment outbound payload reassembles cleanly across credit pause");
        check(!small_mux.controller_event(two_done), "drain remaining 2 credits");

        for (const std::uint8_t total : {3, 4, 5, 6, 7, 8}) {
            auto budget = small_buffers;
            budget[9] = total;
            const auto visible_budget = small_mux.controller_event(budget);
            const std::uint16_t expected_host = total >= 8 ? total - 2 : total - 1;
            check(visible_budget && radio::little16(*visible_budget, 9) == expected_host,
                  "controllers with fewer than 8 ACL buffers reserve only 1 slot for AAP");
            const auto host = radio::fragment(handle, radio::l2cap(0x41, big_payload), 27);
            const auto other = radio::fragment(0x28, radio::l2cap(0x42, data), 27).front();
            auto mixed_urb = other;
            mixed_urb.insert(mixed_urb.end(), host.front().begin(), host.front().end());
            check(small_mux.transmit(big_payload), "private traffic can span a one-credit budget");
            const auto expected = radio::fragment(handle, radio::l2cap(0xe2, big_payload), 27);
            for (std::size_t i = 0; i < expected.size(); ++i) {
                check(small_mux.next_to_controller() == expected[i], "private PDU order survives Windows contention");
                if (i + 1 < expected.size()) {
                    check(!small_mux.windows_acl(host.front()) && !small_mux.windows_acl(mixed_urb),
                          "same-handle Windows first fragments defer the whole URB");
                    check(small_mux.windows_acl(other), "other handles remain independent");
                    if (total < 8) check(!small_mux.next_to_controller(), "cannot exceed one reserved credit");
                }
                check(!small_mux.controller_event(completion), "deferred host frames do not consume credits");
            }
            check(small_mux.windows_acl(host.front()) && small_mux.transmit(req_payload),
                  "Windows can start when the last private continuation is submitted");
            for (std::size_t i = 1; i < host.size(); ++i)
                check(!small_mux.next_to_controller() && small_mux.windows_acl(host[i]),
                      "private first fragments wait for all Windows continuations");
            check(small_mux.controller_event(combined) == radio::Buffer(combined.begin(), combined.end()),
                  "all three Windows completions remain visible");
            for (const auto& part : radio::fragment(handle, radio::l2cap(0xe2, req_payload), 27))
                check(small_mux.next_to_controller() == part && !small_mux.controller_event(completion),
                      "private fragments resume after the host finishes");
        }

        // Fill queue to boundary and verify multi-fragment transmit rejects atomically while preserving Disconnect slot.
        int queued = 0;
        while (small_mux.transmit(big_payload)) ++queued;
        check(queued == 15, "45 fragments fit within max_queue=48 leaving room for Disconnect");
        check(!small_mux.transmit(big_payload), "reject 3-fragment packet when fewer than 3+1 slots remain");
        small_mux.close();
        int drained = 0;
        std::optional<radio::Buffer> last_sent;
        while (true) {
            if (auto pkt = small_mux.next_to_controller()) {
                ++drained;
                last_sent = std::move(pkt);
                (void)small_mux.controller_event(completion);
            } else break;
        }
        check(drained == 46 && last_sent && (*last_sent)[8] == 6,
              "all 45 queued data fragments plus final Disconnect transmit in order");
    }

    std::cout << "USB Bluetooth ACL and private AAP channel checks passed.\n";
}
