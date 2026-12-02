#include "../src/aap_requests.hpp"
#include "../src/radio_hci.hpp"

#include <cstdlib>
#include <iostream>

namespace {
void check(bool passed, const char* message) {
    if (!passed) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}
}  // namespace

int main() {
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
    usbip::Buffer mediatek(composite.begin(), composite.begin() + 39);
    mediatek[2] = 57;
    mediatek[4] = 3;
    mediatek[7] = 0xe0;
    mediatek.insert(mediatek.end(), {9,4,1,0,0,0xe0,1,1,0, 9,4,2,0,0,0xe0,1,1,0});
    const auto associated = usbip::mediatek_configuration(mediatek);
    check(associated && associated->size() == 65 && (*associated)[2] == 65 && (*associated)[7] == 0xc0 &&
              (*associated)[10] == 11 && (*associated)[12] == 3,
          "export the MediaTek interfaces together without advertising remote wakeup");
    check(usbip::mediatek_control(std::array<std::uint8_t, 8>{0xc2,1,2,0x70,0x10,0x86,4,0}) ==
              usbip::MediatekControl::register_read &&
          usbip::mediatek_control(std::array<std::uint8_t, 8>{0x42,2,2,0x70,0x10,0x86,4,0}) ==
              usbip::MediatekControl::acknowledge,
          "route MediaTek register reads and keep OEM writes away from the live controller");

    constexpr std::uint16_t handle = 0x27;
    const std::array<std::uint8_t, 13> buffer_size{0x0e,11,1,5,0x10,0,0xfd,3,0,8,0,0,0};
    const std::array<std::uint8_t, 13> connected{3,11,0,0x27,0,0xff,0xee,0xdd,0xcc,0xbb,0xaa,1,1};
    const std::array<std::uint8_t, 7> completion{0x13,5,1,0x27,0,1,0};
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
    check(!aap::allowed_request(motion::service_request(15, 20'000, 1)), "reject unknown sensor service ID");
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
