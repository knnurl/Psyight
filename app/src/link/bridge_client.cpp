#include "link/bridge_client.h"

#include "link/decks.h"

#include <algorithm>
#include <cmath>
#include <variant>

namespace psyight {

namespace {

std::int64_t to_ns(double s) { return static_cast<std::int64_t>(std::llround(s * 1e9)); }

bool probe_type(std::uint8_t data_type) {
    return data_type != tcnet::kDataMetrics && data_type != tcnet::kDataMetadata;
}

} // namespace

void BridgeClient::prepare(const std::vector<std::string> &local_addresses, int listener_port,
                           const BridgeClientParams &params) {
    local_ = local_addresses;
    listener_port_ = listener_port;
    params_ = params;
    reset();
}

void BridgeClient::reset() {
    go_offline();
    started_ns_ = -1;
    sequence_ = 0;
}

void BridgeClient::go_offline() {
    status_ = BridgeStatus{};
    for (size_t i = 0; i < kBridgeDataTypes.size(); ++i) {
        status_.data[i].data_type = kBridgeDataTypes[i];
    }
    next_opt_in_ns_ = 0;
    layer_track_ = {};
    asks_ = {};
}

int BridgeClient::type_index(std::uint8_t data_type) const {
    for (size_t i = 0; i < kBridgeDataTypes.size(); ++i) {
        if (kBridgeDataTypes[i] == data_type) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

tcnet::Header BridgeClient::header(std::int64_t now_ns) {
    tcnet::Header h;
    h.node_id = params_.node_id;
    h.node_name = kTcnetNodeName;
    sequence_ = (sequence_ + 1) & 0xff;
    h.sequence = sequence_;
    h.node_type = tcnet::kNodeTypeSlave;
    h.timestamp_us = static_cast<std::uint32_t>((now_ns - started_ns_) / 1000);
    return h;
}

BridgeSend BridgeClient::packet_to(int port, std::vector<std::uint8_t> bytes) const {
    return BridgeSend{status_.address, port, std::move(bytes)};
}

void BridgeClient::on_packet(const LinkPacket &packet) {
    if (packet.sent) {
        return;
    }
    const std::optional<tcnet::Message> m = tcnet::decode(packet.bytes);
    if (!m) {
        return;
    }
    const tcnet::Header &h =
        std::visit([](const auto &x) -> const tcnet::Header & { return x.header; }, *m);
    if (h.node_name == kTcnetNodeName) {
        return; // Our own opt-in, looped back.
    }
    const bool local = std::find(local_.begin(), local_.end(), packet.src) != local_.end();
    const auto *opt_in = std::get_if<tcnet::OptIn>(&*m);
    const auto *st = std::get_if<tcnet::Status>(&*m);
    if ((opt_in != nullptr || st != nullptr) && h.node_type == tcnet::kNodeTypeMaster && local) {
        if (status_.online && status_.address != packet.src) {
            go_offline(); // Another Bridge: start again with it.
        }
        status_.online = true;
        status_.address = packet.src;
        status_.node_name = h.node_name;
        status_.heard_ns = packet.t_ns;
        const int port = opt_in != nullptr ? opt_in->listener_port : st->listener_port;
        if (port != 0) {
            status_.listener_port = port;
        }
        if (st != nullptr) {
            for (int l = 0; l < tcnet::kLayers; ++l) {
                const auto i = static_cast<size_t>(l);
                layer_track_[i] = tcnet::layer_used(*st, l) ? st->track_id[i] : 0;
            }
        }
        return;
    }
    if (!status_.online || packet.src != status_.address) {
        return;
    }
    status_.heard_ns = packet.t_ns;
    if (std::holds_alternative<tcnet::Time>(*m)) {
        status_.opted_in = status_.opt_ins_sent > 0;
        return;
    }
    std::uint8_t data_type = 0;
    int layer = 0;
    bool error = false;
    if (const auto *x = std::get_if<tcnet::Metrics>(&*m)) {
        data_type = tcnet::kDataMetrics;
        layer = x->layer;
    } else if (const auto *y = std::get_if<tcnet::Metadata>(&*m)) {
        data_type = tcnet::kDataMetadata;
        layer = y->layer;
    } else if (const auto *z = std::get_if<tcnet::OtherData>(&*m)) {
        data_type = z->data_type;
        layer = z->layer;
    } else if (const auto *e = std::get_if<tcnet::ErrorReply>(&*m)) {
        data_type = e->data_type;
        layer = e->layer;
        error = true;
        ++status_.errors;
    } else {
        return;
    }
    status_.opted_in = status_.opt_ins_sent > 0;
    const int ti = type_index(data_type);
    if (ti < 0) {
        return; // Mixer data: it comes unasked.
    }
    if (!error) {
        ++status_.data[static_cast<size_t>(ti)].answered;
    }
    if (layer >= 1 && layer <= tcnet::kLayers) {
        Ask &a = asks_[static_cast<size_t>(layer - 1)][static_cast<size_t>(ti)];
        if (a.track_id == layer_track_[static_cast<size_t>(layer - 1)]) {
            a.answered = true;
            a.answered_ns = packet.t_ns;
        }
    }
}

void BridgeClient::tick(std::int64_t now_ns, std::vector<BridgeSend> &out) {
    if (started_ns_ < 0) {
        started_ns_ = now_ns;
    }
    if (status_.online && now_ns - status_.heard_ns > to_ns(params_.offline_after_s)) {
        go_offline();
    }
    if (!status_.online) {
        return;
    }
    if (now_ns >= next_opt_in_ns_) {
        tcnet::OptIn o;
        o.header = header(now_ns);
        o.node_count = 1;
        o.listener_port = listener_port_;
        o.uptime_s = static_cast<int>(((now_ns - started_ns_) / 1'000'000'000) & 0xffff);
        o.vendor = kTcnetNodeName;
        o.device = kTcnetNodeName;
        o.version = {0, 1, 0};
        out.push_back(packet_to(tcnet::kManagementPort, tcnet::encode(o)));
        ++status_.opt_ins_sent;
        next_opt_in_ns_ = now_ns + to_ns(params_.opt_in_every_s);
    }
    if (!status_.opted_in || status_.listener_port == 0) {
        return;
    }
    for (int l = 0; l < tcnet::kLayers; ++l) {
        const std::uint32_t track = layer_track_[static_cast<size_t>(l)];
        if (track == 0) {
            continue;
        }
        for (size_t ti = 0; ti < kBridgeDataTypes.size(); ++ti) {
            const std::uint8_t type = kBridgeDataTypes[ti];
            BridgeDataStatus &ds = status_.data[ti];
            if ((probe_type(type) && !params_.probe) || ds.given_up) {
                continue;
            }
            Ask &a = asks_[static_cast<size_t>(l)][ti];
            const bool metrics = type == tcnet::kDataMetrics;
            if (a.track_id != track) {
                a = Ask{};
                a.track_id = track;
                // Metrics come unasked: ask only once they are late.
                a.next_ns = metrics ? now_ns + to_ns(params_.metrics_stale_s) : now_ns;
            }
            if (metrics && a.answered_ns != 0 &&
                now_ns - a.answered_ns <= to_ns(params_.metrics_stale_s)) {
                continue;
            }
            if ((!metrics && a.answered) || now_ns < a.next_ns) {
                continue;
            }
            tcnet::Request r;
            r.header = header(now_ns);
            r.data_type = type;
            r.layer = l + 1;
            out.push_back(packet_to(status_.listener_port, tcnet::encode(r)));
            ++a.asks;
            ++ds.asked;
            ++status_.requests_sent;
            const double wait_s = std::min(
                params_.ask_after_s * std::pow(params_.ask_backoff, a.asks - 1), params_.ask_max_s);
            a.next_ns = now_ns + to_ns(wait_s);
            if (probe_type(type) && ds.answered == 0 && ds.asked >= params_.probe_asks) {
                ds.given_up = true;
            }
        }
    }
}

} // namespace psyight
