// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#include "../src/aap_requests.hpp"
#include "../src/battery.hpp"
#include "../src/motion.hpp"
#include "../src/radio_hci.hpp"

#include <cstddef>
#include <cstdint>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size > 4096) return 0;
    const usbip::Bytes bytes(data, size);
    bool starts_stream = false;
    (void)aap::allowed_request(bytes, &starts_stream);
    (void)usbip::operation(bytes);
    (void)usbip::parse_urb(bytes);
    (void)usbip::classic_hci_configuration(bytes, 0x81, 0x82, 0x02, true);
    (void)usbip::mediatek_configuration(bytes);
    (void)usbip::mediatek_control(bytes);
    if (size >= 18) (void)usbip::from_descriptors(bytes.first(18), bytes.subspan(18), 2);
    (void)motion::decode(bytes);
    airpods::BatteryLevels battery;
    (void)airpods::update_battery(bytes, battery);
    radio::HciMux mux;
    mux.windows_command(bytes);
    mux.windows_acl(bytes);
    (void)mux.controller_event(bytes);
    (void)mux.controller_acl(bytes);
    return 0;
}
