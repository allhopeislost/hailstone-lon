// The login, ping, collection sync and product messages (lon_messages.h). The byte vectors below are written out by
// hand from the rules checked in the game's library, so a wrong field order in the encoder and decoder cannot hide
// behind a round trip.
#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "lon_messages.h"

using namespace lon::msg;
using lon::wire::InstanceId;

namespace {

std::vector<std::byte> bytes(std::initializer_list<int> values) {
    std::vector<std::byte> out;
    for (int v : values) out.push_back(static_cast<std::byte>(v));
    return out;
}

std::vector<std::byte> concat(std::vector<std::byte> a, const std::vector<std::byte>& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

std::vector<std::byte> repeat(const std::vector<std::byte>& part, std::size_t times) {
    std::vector<std::byte> out;
    for (std::size_t i = 0; i < times; ++i) out = concat(out, part);
    return out;
}

// Three identical header levels, as every command here but the ping writes them.
std::vector<std::byte> command_headers(std::initializer_list<int> header) { return repeat(bytes(header), 3); }

// `decode` must accept `full`, refuse every shorter prefix, and refuse `full` with one more byte.
template <typename Decode> void check_every_truncation(const std::vector<std::byte>& full, Decode decode) {
    for (std::size_t n = 0; n < full.size(); ++n) {
        INFO("prefix of " << n << " of " << full.size() << " bytes");
        const auto r = decode(std::span<const std::byte>(full.data(), n));
        CHECK_FALSE(r.value.has_value());
        CHECK_FALSE(r.error.empty());
    }
    CHECK(decode(std::span<const std::byte>(full)).value.has_value());
    const auto longer = concat(full, bytes({0x00}));
    CHECK_FALSE(decode(std::span<const std::byte>(longer)).value.has_value());
}

// encode, peek, decode back to the same value, and every truncation.
template <typename T, typename Decode> void check_round_trip(const T& m, std::int32_t class_id, Decode decode) {
    INFO("class " << class_id << " version " << m.version);
    const std::optional<std::vector<std::byte>> encoded = encode(m);
    REQUIRE(encoded.has_value());
    const auto envelope = peek(*encoded);
    REQUIRE(envelope.value.has_value());
    CHECK(*envelope.value == Envelope{class_id, m.version});
    const auto decoded = decode(std::span<const std::byte>(*encoded));
    REQUIRE_MESSAGE(decoded.value.has_value(), decoded.error);
    CHECK(*decoded.value == m);
    check_every_truncation(*encoded, decode);
}

// A message must decode to `expected` from exactly `vector`, and encode back to it.
template <typename T, typename Decode>
void check_vector(const std::vector<std::byte>& vector, const T& expected, Decode decode) {
    const auto decoded = decode(std::span<const std::byte>(vector));
    REQUIRE_MESSAGE(decoded.value.has_value(), decoded.error);
    CHECK(*decoded.value == expected);
    const auto encoded = encode(expected);
    REQUIRE(encoded.has_value());
    CHECK(*encoded == vector);
}

template <typename Decode> void check_refused(const std::vector<std::byte>& data, Decode decode) {
    const auto r = decode(std::span<const std::byte>(data));
    CHECK_FALSE(r.value.has_value());
    CHECK_FALSE(r.error.empty());
}

const std::vector<InstanceId> kSomeInstances = {{1900001, 0, 7}, {-5, 2, 0x7fffffff}, {0, 0, 0}};
const std::vector<InstanceId> kOtherInstances = {{2300004, 1, 70000}};

// --- Sample values: every field a version has is set to something other than its default ---

GatewayConnectionServer sample_gateway() {
    GatewayConnectionServer m;
    m.session_id = "session";
    m.username = "player";
    m.host = "127.0.0.1";
    m.port = 15783;
    m.success = true;
    m.error_type = -3;
    return m;
}

LoginPassword sample_password(std::int32_t v) {
    LoginPassword m;
    m.version = v;
    m.username = "player";
    m.password = "secret";
    if (v >= 2) {
        m.unknown_3 = {{1, 1745}, {2, -1}, {4, 70000}};
        m.platform = "os";
    }
    if (v >= 3) m.match_challenge_key = "key";
    if (v >= 4) m.unknown_6 = true;
    if (v >= 5) {
        m.login_client = "client";
        m.locale = "en";
    }
    if (v >= 6) m.character_name = "name";
    if (v == 6) m.unknown_10 = 12345;
    if (v >= 7) {
        m.character_id = "id";
        m.ticket = "ticket";
    }
    return m;
}

LoginSessionId sample_session(std::int32_t v) {
    LoginSessionId m;
    m.version = v;
    m.session_id = "session";
    if (v >= 2) {
        m.unknown_2 = {{1, 1745}};
        m.platform = "os";
    }
    if (v >= 3) m.match_challenge_key = "key";
    if (v >= 4) m.is_parent_session_id = true;
    if (v >= 5) {
        m.login_client = "client";
        m.locale = "en";
    }
    if (v >= 6) m.character_name = "name";
    if (v == 6) m.unknown_9 = -7;
    if (v >= 7) {
        m.character_id = "id";
        m.ticket = "ticket";
    }
    return m;
}

LoginResults sample_results(std::int32_t v) {
    LoginResults m;
    m.version = v;
    m.succeeded = true;
    if (v < 3) {
        m.explanation_text = "because";
    } else {
        m.explanation = 17;
    }
    m.account_id = 123456;
    if (v >= 2) m.use_explanation = true;
    if (v >= 4) m.server_id = 3;
    if (v >= 5) m.session_id = "session";
    if (v >= 6) {
        m.restrictions_inflated_size = 64;
        m.restrictions_compressed = bytes({0x78, 0x9c, 0x00, 0xff, 0x10});
    }
    return m;
}

SyncComplete sample_complete(std::int32_t v) {
    SyncComplete m;
    m.version = v;
    if (v >= 2) m.delivery_id = 70000;
    return m;
}

SyncStart sample_start(std::int32_t v) {
    SyncStart m;
    m.version = v;
    if (v >= 2) {
        m.instance_count = 150000;
        m.collection_mod_id = 42;
        m.account_id = 123456;
    }
    if (v >= 3) m.unknown_4 = -1;
    return m;
}

SyncStartInstances sample_start_instances(std::int32_t v) {
    SyncStartInstances m;
    m.version = v;
    m.account_id = 123456;
    m.collection_type = 1;
    m.archetype_count = 900;
    if (v >= 2) m.collection_mod_id = 42;
    return m;
}

SyncSendInstances sample_send_instances(std::int32_t v) {
    SyncSendInstances m;
    m.version = v;
    m.base_archetype_id = 1000001;
    m.archetype_count = 3;
    m.instances = kSomeInstances;
    if (v >= 2) {
        m.non_tradable_instances = kOtherInstances;
        m.delivery_id = 9;
    }
    return m;
}

SyncStartDelivery sample_delivery(std::int32_t v) {
    SyncStartDelivery m;
    m.version = v;
    m.archetype_count = 15;
    if (v >= 2) m.collection_mod_id = 43;
    if (v >= 3) m.silent = true;
    if (v >= 4) {
        m.delivery_id = 9;
        m.transaction_id = -2;
        m.transaction_source = "Booster Pack";
        m.transaction_source_id = 1900001;
        m.transaction_source_id_2 = 4;
    }
    if (v >= 5) m.instances = kSomeInstances;
    if (v >= 6) m.non_tradable_instances = kOtherInstances;
    return m;
}

} // namespace

// --- Routing and envelope ---

TEST_CASE("Lon messages: routing prefix, hand-checked bytes") {
    const auto object = bytes({0x20, 0x07, 0x01, 0x05}); // a ping
    const auto routed = add_routing(Routing{}, object);
    // 1000000000 = 0x3b9aca00, then two zero values, all big-endian.
    CHECK(routed == concat(bytes({0x3b, 0x9a, 0xca, 0x00, 0, 0, 0, 0, 0, 0, 0, 0}), object));

    const auto split = split_routing(routed);
    REQUIRE(split.value.has_value());
    CHECK(split.value->routing == Routing{});
    CHECK(std::vector<std::byte>(split.value->object.begin(), split.value->object.end()) == object);

    const Routing other{0x3b9aca01, 0x01020304, 0xfffffffe};
    const auto routed_other = add_routing(other, {});
    CHECK(routed_other == bytes({0x3b, 0x9a, 0xca, 0x01, 0x01, 0x02, 0x03, 0x04, 0xff, 0xff, 0xff, 0xfe}));
    const auto split_other = split_routing(routed_other);
    REQUIRE(split_other.value.has_value());
    CHECK(split_other.value->routing == other);
    CHECK(split_other.value->object.empty());

    for (std::size_t n = 0; n < kRoutingBytes; ++n) {
        CHECK_FALSE(split_routing(std::span<const std::byte>(routed.data(), n)).value.has_value());
    }
}

TEST_CASE("Lon messages: peek reads only the first header") {
    const auto p = peek(bytes({0x2e, 0x19, 0x01, 0xff})); // 414 v1, then garbage peek does not look at
    REQUIRE(p.value.has_value());
    CHECK(*p.value == Envelope{414, 1});
    CHECK_FALSE(peek(bytes({})).value.has_value());
    CHECK_FALSE(peek(bytes({0x2e})).value.has_value());
    CHECK_FALSE(peek(bytes({0x2e, 0x19})).value.has_value());
    CHECK_FALSE(peek(bytes({0xe0})).value.has_value()); // seven extra bytes: not a compact integer
}

// --- Hand-checked byte vectors (one or more per message) ---

TEST_CASE("Lon messages: gateway connection server, hand-checked bytes") {
    GatewayConnectionServer m;
    m.session_id = "s";
    m.username = "u";
    m.host = "h";
    m.port = 15783; // 0x3da7: nibble 7, then 0xda 0x03
    m.success = true;
    m.error_type = 0;
    const auto v = concat(command_headers({0x2e, 0x19, 0x01}), // 414 = 0x19e, version 1
                          bytes({0x01, 's', 0x00, 0x01, 'u', 0x00, 0x01, 'h', 0x00, 0x47, 0xda, 0x03, 0x01, 0x00}));
    check_vector(v, m, decode_gateway_connection_server);
}

TEST_CASE("Lon messages: login with password, hand-checked bytes") {
    LoginPassword m;
    m.username = "u";
    m.password = "p";
    m.unknown_3 = {{1, 1745}}; // 1745 = 0x6d1: nibble 1, then 0x6d
    m.platform = "w";
    m.login_client = "c";
    m.locale = "l";
    m.ticket = "t";
    const auto v7 = concat(command_headers({0x2a, 0x19, 0x07}), // 410 = 0x19a, version 7
                           bytes({0x01, 'u', 0x00, 0x01, 'p', 0x00,   // username, password
                                  0x01, 0x01, 0x21, 0x6d,             // one pair (1, 1745)
                                  0x01, 'w', 0x00,                    // platform
                                  0x00, 0x00,                         // challenge key ""
                                  0x00,                               // flag false
                                  0x01, 'c', 0x00, 0x01, 'l', 0x00,   // login client, locale
                                  0x00, 0x00,                         // character name ""
                                  0x00, 0x00,                         // character ID ""
                                  0x01, 't', 0x00}));                 // ticket
    check_vector(v7, m, decode_login_password);

    // Version 6 has the extra integer after the character name, and no character ID or ticket.
    LoginPassword m6 = m;
    m6.version = 6;
    m6.ticket.clear();
    m6.unknown_10 = -1; // complemented 0
    const auto v6 = concat(command_headers({0x2a, 0x19, 0x06}),
                           bytes({0x01, 'u', 0x00, 0x01, 'p', 0x00, 0x01, 0x01, 0x21, 0x6d, 0x01, 'w', 0x00, 0x00,
                                  0x00, 0x00, 0x01, 'c', 0x00, 0x01, 'l', 0x00, 0x00, 0x00, 0x10}));
    check_vector(v6, m6, decode_login_password);

    // Version 1: just the two strings.
    LoginPassword m1;
    m1.version = 1;
    m1.username = "u";
    m1.password = "p";
    check_vector(concat(command_headers({0x2a, 0x19, 0x01}), bytes({0x01, 'u', 0x00, 0x01, 'p', 0x00})), m1,
                 decode_login_password);
}

TEST_CASE("Lon messages: login with session ID, hand-checked bytes") {
    LoginSessionId m;
    m.session_id = "s";
    m.is_parent_session_id = true;
    const auto v = concat(command_headers({0x2b, 0x19, 0x07}), // 411 = 0x19b, version 7
                          bytes({0x01, 's', 0x00,              // session ID
                                 0x00,                         // no pairs
                                 0x00, 0x00, 0x00, 0x00,       // platform, challenge key
                                 0x01,                         // is parent session ID
                                 0x00, 0x00, 0x00, 0x00,       // login client, locale
                                 0x00, 0x00,                   // character name
                                 0x00, 0x00, 0x00, 0x00}));    // character ID, ticket
    check_vector(v, m, decode_login_session_id);
}

TEST_CASE("Lon messages: login results, hand-checked bytes") {
    LoginResults m6;
    m6.succeeded = true;
    m6.account_id = 1000; // 0x3e8: nibble 8, then 0x3e
    m6.server_id = 2;
    m6.session_id = "s";
    m6.restrictions_inflated_size = 8;
    m6.restrictions_compressed = bytes({0xaa, 0xbb, 0xcc});
    const auto v6 = concat(command_headers({0x21, 0x05, 0x06}), // 81 = 0x51, version 6
                           bytes({0x01,                         // succeeded
                                  0x00,                         // explanation code 0
                                  0x28, 0x3e,                   // account ID 1000
                                  0x00,                         // use explanation false
                                  0x02,                         // server ID
                                  0x01, 's', 0x00,              // session ID
                                  0x08, 0x03,                   // inflated size, stream size
                                  0xaa, 0xbb, 0xcc}));          // the stream
    check_vector(v6, m6, decode_login_results);

    LoginResults m5 = m6;
    m5.version = 5;
    m5.restrictions_inflated_size = 0;
    m5.restrictions_compressed.clear();
    const auto v5 = concat(command_headers({0x21, 0x05, 0x05}),
                           bytes({0x01, 0x00, 0x28, 0x3e, 0x00, 0x02, 0x01, 's', 0x00}));
    check_vector(v5, m5, decode_login_results);

    // Version 1: the explanation is a string, and there is no flag, server ID or session ID.
    LoginResults m1;
    m1.version = 1;
    m1.explanation_text = "no";
    const auto v1 = concat(command_headers({0x21, 0x05, 0x01}), bytes({0x00, 0x02, 'n', 'o', 0x00, 0x00}));
    check_vector(v1, m1, decode_login_results);
}

TEST_CASE("Lon messages: ping, hand-checked bytes (one header)") {
    Ping m;
    m.spoof_value = 5;
    check_vector(bytes({0x20, 0x07, 0x01, 0x05}), m, decode_ping); // 112 = 0x70, version 1
}

TEST_CASE("Lon messages: sync update and complete, hand-checked bytes") {
    check_vector(command_headers({0x27, 0x05, 0x01}), SyncUpdate{}, decode_sync_update); // 87 = 0x57

    SyncComplete c2;
    c2.delivery_id = 70000; // 0x11170: nibble 0, then 0x17 0x11
    check_vector(concat(command_headers({0x26, 0x05, 0x02}), bytes({0x40, 0x17, 0x11})), c2,
                 decode_sync_complete); // 86 = 0x56
    SyncComplete c1;
    c1.version = 1;
    check_vector(command_headers({0x26, 0x05, 0x01}), c1, decode_sync_complete);
}

TEST_CASE("Lon messages: bulk fulfillment, hand-checked bytes") {
    SyncBulkFulfillment m;
    m.instances = {{1900001, 0, 7}}; // 1900001 = 0x1cfde1: nibble 1, then 0xde 0xcf 0x01
    const auto v = concat(command_headers({0x29, 0x13, 0x01}), // 313 = 0x139, version 1
                          bytes({0x01,                         // one instance
                                 0x2e, 0x15, 0x01,             // InstanceID 350 = 0x15e, version 1
                                 0x61, 0xde, 0xcf, 0x01, 0x00, 0x07}));
    check_vector(v, m, decode_sync_bulk_fulfillment);
}

TEST_CASE("Lon messages: sync start, start instances and send instances, hand-checked bytes") {
    SyncStart s;
    s.instance_count = 3;
    s.collection_mod_id = 4;
    s.account_id = 1000;
    check_vector(concat(command_headers({0x23, 0x05, 0x03}), bytes({0x03, 0x04, 0x28, 0x3e, 0x00})), s,
                 decode_sync_start); // 83 = 0x53
    SyncStart s1;
    s1.version = 1;
    check_vector(command_headers({0x23, 0x05, 0x01}), s1, decode_sync_start);

    SyncStartInstances si;
    si.account_id = 1000;
    si.collection_type = 1;
    si.archetype_count = 2;
    si.collection_mod_id = 4;
    check_vector(concat(command_headers({0x24, 0x05, 0x02}), bytes({0x28, 0x3e, 0x01, 0x02, 0x04})), si,
                 decode_sync_start_instances); // 84 = 0x54

    SyncSendInstances sn;
    sn.archetype_count = 1;
    sn.instances = {{1, 2, 3}};
    sn.delivery_id = 9;
    check_vector(concat(command_headers({0x25, 0x05, 0x02}), // 85 = 0x55
                        bytes({0x00, 0x01,                    // base archetype, archetype count
                               0x01, 0x2e, 0x15, 0x01, 0x01, 0x02, 0x03, // instances
                               0x00,                          // no non-tradable instances
                               0x09})),                       // delivery ID
                 sn, decode_sync_send_instances);
}

TEST_CASE("Lon messages: start delivery and remove instances, hand-checked bytes") {
    SyncStartDelivery d;
    d.archetype_count = 1;
    d.collection_mod_id = 5;
    d.delivery_id = 9;
    d.transaction_id = -2; // complemented 1
    d.transaction_source = "B";
    d.instances = {{1, 2, 3}};
    const auto v6 = concat(command_headers({0x2d, 0x08, 0x06}), // 141 = 0x8d, version 6
                           bytes({0x01,                         // archetype count
                                  0x05,                         // collection mod ID
                                  0x00,                         // not silent
                                  0x09, 0x11,                   // delivery ID, transaction ID
                                  0x01, 'B', 0x00,              // transaction source
                                  0x00, 0x00,                   // source IDs
                                  0x01, 0x2e, 0x15, 0x01, 0x01, 0x02, 0x03, // instances
                                  0x00}));                      // no non-tradable instances
    check_vector(v6, d, decode_sync_start_delivery);

    SyncStartDelivery d3;
    d3.version = 3;
    d3.archetype_count = 1;
    d3.collection_mod_id = 5;
    d3.silent = true;
    check_vector(concat(command_headers({0x2d, 0x08, 0x03}), bytes({0x01, 0x05, 0x01})), d3,
                 decode_sync_start_delivery);

    SyncRemoveInstances r;
    r.instances = {{4, 5, 6}};
    check_vector(concat(command_headers({0x2f, 0x08, 0x01}), bytes({0x01, 0x2e, 0x15, 0x01, 0x04, 0x05, 0x06})), r,
                 decode_sync_remove_instances); // 143 = 0x8f
}

// --- Round trips at every supported version, with every truncation ---

TEST_CASE("Lon messages: round trip, every message and version") {
    check_round_trip(sample_gateway(), kClassGatewayConnectionServer, decode_gateway_connection_server);
    for (std::int32_t v = kMinVersion; v <= kVersionLoginPassword; ++v) {
        check_round_trip(sample_password(v), kClassLoginPassword, decode_login_password);
    }
    for (std::int32_t v = kMinVersion; v <= kVersionLoginSessionId; ++v) {
        check_round_trip(sample_session(v), kClassLoginSessionId, decode_login_session_id);
    }
    for (std::int32_t v = kMinVersion; v <= kVersionLoginResults; ++v) {
        check_round_trip(sample_results(v), kClassLoginResults, decode_login_results);
    }
    Ping ping;
    ping.spoof_value = -123456;
    check_round_trip(ping, kClassPing, decode_ping);
    check_round_trip(SyncUpdate{}, kClassSyncUpdate, decode_sync_update);
    for (std::int32_t v = kMinVersion; v <= kVersionSyncComplete; ++v) {
        check_round_trip(sample_complete(v), kClassSyncComplete, decode_sync_complete);
    }
    for (std::int32_t v = kMinVersion; v <= kVersionSyncStart; ++v) {
        check_round_trip(sample_start(v), kClassSyncStart, decode_sync_start);
    }
    for (std::int32_t v = kMinVersion; v <= kVersionSyncStartInstances; ++v) {
        check_round_trip(sample_start_instances(v), kClassSyncStartInstances, decode_sync_start_instances);
    }
    for (std::int32_t v = kMinVersion; v <= kVersionSyncSendInstances; ++v) {
        check_round_trip(sample_send_instances(v), kClassSyncSendInstances, decode_sync_send_instances);
    }
    for (std::int32_t v = kMinVersion; v <= kVersionSyncStartDelivery; ++v) {
        check_round_trip(sample_delivery(v), kClassSyncStartDelivery, decode_sync_start_delivery);
    }
    SyncRemoveInstances remove;
    remove.instances = kSomeInstances;
    check_round_trip(remove, kClassSyncRemoveInstances, decode_sync_remove_instances);
    SyncBulkFulfillment bulk;
    bulk.instances = kSomeInstances;
    check_round_trip(bulk, kClassSyncBulkFulfillment, decode_sync_bulk_fulfillment);
    check_round_trip(SyncBulkFulfillment{}, kClassSyncBulkFulfillment, decode_sync_bulk_fulfillment);
}

// --- Versions, classes and headers ---

TEST_CASE("Lon messages: versions outside the checked range are refused") {
    GatewayConnectionServer g;
    g.version = kVersionGatewayConnectionServer + 1;
    CHECK_FALSE(encode(g).has_value());
    g.version = 0;
    CHECK_FALSE(encode(g).has_value());
    LoginResults lr;
    lr.version = kVersionLoginResults + 1;
    CHECK_FALSE(encode(lr).has_value());
    SyncStartDelivery d;
    d.version = kVersionSyncStartDelivery + 1;
    CHECK_FALSE(encode(d).has_value());

    // A newer header version is an error, not a guess, even when the bytes would fit.
    check_refused(concat(command_headers({0x21, 0x05, 0x07}), bytes({0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00})),
                  decode_login_results);
    check_refused(command_headers({0x27, 0x05, 0x02}), decode_sync_update);
    check_refused(bytes({0x20, 0x07, 0x02, 0x05}), decode_ping);
    check_refused(concat(command_headers({0x26, 0x05, 0x00}), bytes({})), decode_sync_complete); // version 0
    check_refused(concat(command_headers({0x26, 0x05, 0x10}), bytes({})), decode_sync_complete); // version -1
}

TEST_CASE("Lon messages: wrong class, missing or disagreeing header levels are refused") {
    check_refused(command_headers({0x26, 0x05, 0x01}), decode_sync_update); // a Complete is not an Update
    check_refused(repeat(bytes({0x27, 0x05, 0x01}), 2), decode_sync_update); // two levels instead of three
    check_refused(concat(bytes({0x27, 0x05, 0x01, 0x27, 0x05, 0x01}), bytes({0x26, 0x05, 0x01})), decode_sync_update);
    check_refused(concat(bytes({0x26, 0x05, 0x02, 0x26, 0x05, 0x01}), bytes({0x26, 0x05, 0x02, 0x00})),
                  decode_sync_complete); // levels disagree on the version
    check_refused(repeat(bytes({0x20, 0x07, 0x01}), 3), decode_ping);            // the ping has one header
}

// --- Hostile counts and sizes ---

TEST_CASE("Lon messages: hostile instance list counts are refused before allocating") {
    const auto headers = command_headers({0x29, 0x13, 0x01});
    check_refused(concat(headers, bytes({0x8f, 0xff, 0xff, 0xff, 0x07})), decode_sync_bulk_fulfillment); // INT32_MAX
    check_refused(concat(headers, bytes({0x40, 0x24, 0xf4})), decode_sync_bulk_fulfillment); // 1000000, no data
    check_refused(concat(headers, bytes({0x10})), decode_sync_bulk_fulfillment);             // -1
    check_refused(concat(headers, bytes({0x02, 0x2e, 0x15, 0x01, 0x01, 0x02, 0x03})),
                  decode_sync_bulk_fulfillment); // two announced, one present
    check_refused(concat(command_headers({0x2f, 0x08, 0x01}), bytes({0x8f, 0xff, 0xff, 0xff, 0x07})),
                  decode_sync_remove_instances);
    check_refused(concat(command_headers({0x25, 0x05, 0x02}), bytes({0x00, 0x00, 0x00, 0x8f, 0xff, 0xff, 0xff, 0x07,
                                                                     0x00})),
                  decode_sync_send_instances); // hostile non-tradable count
    check_refused(concat(command_headers({0x2d, 0x08, 0x05}),
                         bytes({0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0x24, 0xf4})),
                  decode_sync_start_delivery);
    // An element that is not an InstanceID.
    check_refused(concat(headers, bytes({0x01, 0x2f, 0x15, 0x01, 0x01, 0x02, 0x03})), decode_sync_bulk_fulfillment);
}

TEST_CASE("Lon messages: hostile pair counts and string lengths are refused") {
    const auto headers = command_headers({0x2a, 0x19, 0x02});
    const auto strings = bytes({0x00, 0x00, 0x00, 0x00});
    // 4097 pairs (over the cap), then nothing.
    check_refused(concat(concat(headers, strings), bytes({0x41, 0x00, 0x01, 0x00, 0x00})), decode_login_password);
    // 100 pairs announced, data for one.
    check_refused(concat(concat(headers, strings), bytes({0x24, 0x06, 0x01, 0x01, 0x00, 0x00})),
                  decode_login_password);
    check_refused(concat(concat(headers, strings), bytes({0x10, 0x00, 0x00})), decode_login_password); // -1 pairs
    // A string of INT32_MAX bytes, and a negative one.
    const auto gateway = command_headers({0x2e, 0x19, 0x01});
    check_refused(concat(gateway, bytes({0x8f, 0xff, 0xff, 0xff, 0x07, 0x00})), decode_gateway_connection_server);
    check_refused(concat(gateway, bytes({0x10, 0x00})), decode_gateway_connection_server);
    // A string without its NUL.
    check_refused(concat(gateway, bytes({0x01, 's', 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00})),
                  decode_gateway_connection_server);
}

TEST_CASE("Lon messages: hostile account restriction sizes are refused") {
    // Version 6 up to the restrictions: every field before them, one byte each except the empty string.
    const auto start = concat(command_headers({0x21, 0x05, 0x06}),
                              bytes({0x01,         // succeeded
                                     0x00,         // explanation code
                                     0x00,         // account ID
                                     0x00,         // use explanation
                                     0x00,         // server ID
                                     0x00, 0x00})); // session ID "" (length 0, NUL)
    // Control: inflated size 8, stream size 3, three stream bytes. This decodes, so `start` ends where the
    // restrictions begin and the cases below differ from it only in the announced stream size.
    const auto control = decode_login_results(concat(start, bytes({0x08, 0x03, 0xaa, 0xbb, 0xcc})));
    REQUIRE_MESSAGE(control.value.has_value(), control.error);
    CHECK(control.value->restrictions_inflated_size == 8);
    CHECK(control.value->restrictions_compressed == bytes({0xaa, 0xbb, 0xcc}));
    // Stream size 4 announced, only 3 bytes follow.
    check_refused(concat(start, bytes({0x08, 0x04, 0xaa, 0xbb, 0xcc})), decode_login_results);
    // Stream size 2 announced, 3 bytes follow: one byte left over after the stream.
    check_refused(concat(start, bytes({0x08, 0x02, 0xaa, 0xbb, 0xcc})), decode_login_results);
    check_refused(concat(start, bytes({0x08, 0x10})), decode_login_results);                   // size -1
    check_refused(concat(start, bytes({0x10, 0x00})), decode_login_results);                   // inflated -1
    check_refused(concat(start, bytes({0x08, 0x8f, 0xff, 0xff, 0xff, 0x07})), decode_login_results); // INT32_MAX

    const auto empty_stream = concat(start, bytes({0x00, 0x00}));
    const auto r = decode_login_results(empty_stream);
    REQUIRE(r.value.has_value());
    CHECK(r.value->restrictions_compressed.empty());

    LoginResults bad;
    bad.restrictions_inflated_size = -1;
    CHECK_FALSE(encode(bad).has_value());
}

TEST_CASE("Lon messages: booleans read any non-zero value as true") {
    const auto v = concat(command_headers({0x2d, 0x08, 0x03}), bytes({0x00, 0x00, 0x05}));
    const auto r = decode_sync_start_delivery(v);
    REQUIRE(r.value.has_value());
    CHECK(r.value->silent);
}

// --- Redeeming a loot card (441, two headers, the store's routing). Every ID below is made up. ---

namespace {

constexpr std::int32_t kMadeUpAccount = 12345;       // compact 49 03 03
constexpr std::int32_t kMadeUpLootCard = 123456789;  // compact 65 d1 bc 75

// The two headers (441 v3: compact 29 1b, 03), the account and the card, and a present empty property set
// (0, then header 23 v1: 27 01 01, then the count 0).
std::vector<std::byte> redeem_head(int version = 0x03) {
    return concat(repeat(bytes({0x29, 0x1b, version}), 2),
                  bytes({0x49, 0x03, 0x03, 0x65, 0xd1, 0xbc, 0x75, 0x00, 0x27, 0x01, 0x01, 0x00}));
}

RedeemItemGrant made_up_request() {
    RedeemItemGrant m;
    m.account_id = kMadeUpAccount;
    m.item_grant_archetype_id = kMadeUpLootCard;
    m.tradable_state = kTradableStateTradable;
    return m;
}

} // namespace

TEST_CASE("Lon messages: the redeem request, byte for byte") {
    // response 0, error 0, is_conversion 0, alternate 0, tradable_state 1
    const auto request = concat(redeem_head(), bytes({0x00, 0x00, 0x00, 0x00, 0x01}));
    const RedeemItemGrant m = made_up_request();
    check_vector(request, m, decode_redeem_item_grant);
    check_every_truncation(request, decode_redeem_item_grant);
    CHECK(m.version == kVersionRedeemItemGrant);
    CHECK(m.has_properties);
    CHECK_FALSE(m.response);
    CHECK_FALSE(m.is_conversion);

    // With the store's routing prefix, (1000000004, 0, 0) big-endian, and framed.
    const auto routed = add_routing(Routing{kRoutingECommService, 0, 0}, request);
    CHECK(routed == concat(bytes({0x3b, 0x9a, 0xca, 0x04, 0, 0, 0, 0, 0, 0, 0, 0}), request));
    const auto frame = lon::wire::encode_frame(routed);
    REQUIRE(frame.has_value());
    CHECK(*frame == concat(bytes({0x00, 0x00, 0x00, 0x23}), routed)); // 12 + 23 bytes

    // A non-tradable copy: tradable_state 0; the constructor's -1 is a compact 0x10.
    RedeemItemGrant non_tradable = m;
    non_tradable.tradable_state = kTradableStateNonTradable;
    check_vector(concat(redeem_head(), bytes({0x00, 0x00, 0x00, 0x00, 0x00})), non_tradable, decode_redeem_item_grant);
    RedeemItemGrant unset = m;
    unset.tradable_state = kTradableStateUnset;
    check_vector(concat(redeem_head(), bytes({0x00, 0x00, 0x00, 0x00, 0x10})), unset, decode_redeem_item_grant);
}

TEST_CASE("Lon messages: redeem answers") {
    // Success: response 1, error 0.
    const auto success = concat(redeem_head(), bytes({0x01, 0x00, 0x00, 0x00, 0x01}));
    RedeemItemGrant granted = made_up_request();
    granted.response = true;
    check_vector(success, granted, decode_redeem_item_grant);

    // Each error code the game names, response 0 (the codes as compact integers, written out).
    const std::vector<std::pair<std::int32_t, std::vector<std::byte>>> codes = {
        {kRedeemErrorUnknown, bytes({0x26, 0x06})},         {kRedeemErrorNotOwned, bytes({0x27, 0x06})},
        {kRedeemErrorRequirements, bytes({0x28, 0x06})},    {kRedeemErrorInvalidData, bytes({0x29, 0x06})},
        {kRedeemErrorTooManyUnclaimed, bytes({0x24, 0x07})}, {kRedeemErrorTimeout, bytes({0x26, 0x07})},
        {kRedeemErrorNoChoice, bytes({0x28, 0x07})},        {kRedeemErrorNotAvailableYet, bytes({0x2a, 0x07})},
        {kRedeemErrorBlocked, bytes({0x28, 0x09})},
    };
    for (const auto& [code, compact] : codes) {
        INFO("error code " << code);
        const auto answer =
            concat(concat(concat(redeem_head(), bytes({0x00})), compact), bytes({0x00, 0x00, 0x01}));
        RedeemItemGrant refused = made_up_request();
        refused.error_code = code;
        check_vector(answer, refused, decode_redeem_item_grant);
    }

    // No property set (a compact 1 where the set would be) is read too.
    const auto without_set = concat(repeat(bytes({0x29, 0x1b, 0x03}), 2),
                                    bytes({0x49, 0x03, 0x03, 0x65, 0xd1, 0xbc, 0x75, 0x01, 0x01, 0x00, 0x00, 0x00, 0x01}));
    RedeemItemGrant no_set = granted;
    no_set.has_properties = false;
    check_vector(without_set, no_set, decode_redeem_item_grant);
    check_every_truncation(without_set, decode_redeem_item_grant);

    // Version 1 has neither the alternate card nor tradable_state.
    const auto v1 = concat(redeem_head(0x01), bytes({0x01, 0x00, 0x00}));
    const auto r1 = decode_redeem_item_grant(v1);
    REQUIRE_MESSAGE(r1.value.has_value(), r1.error);
    CHECK(r1.value->version == 1);
    CHECK(r1.value->response);
    CHECK(r1.value->tradable_state == kTradableStateUnset);

    // An answer for another card decodes as such (the session keeps waiting for its own).
    RedeemItemGrant other = granted;
    other.item_grant_archetype_id = kMadeUpLootCard + 1;
    check_round_trip(other, kClassRedeemItemGrant, decode_redeem_item_grant);
}

TEST_CASE("Lon messages: redeem answers that are refused") {
    const auto success = concat(redeem_head(), bytes({0x01, 0x00, 0x00, 0x00, 0x01}));
    // Truncated anywhere, or one byte too many.
    check_every_truncation(success, decode_redeem_item_grant);
    // A property set with an entry (its value objects are not read).
    check_refused(concat(concat(repeat(bytes({0x29, 0x1b, 0x03}), 2),
                                bytes({0x49, 0x03, 0x03, 0x65, 0xd1, 0xbc, 0x75, 0x00, 0x27, 0x01, 0x01, 0x01})),
                         bytes({0x01, 0x00, 0x00, 0x00, 0x01})),
                  decode_redeem_item_grant);
    // A negative count, another class or another version where the set's header is.
    check_refused(concat(concat(repeat(bytes({0x29, 0x1b, 0x03}), 2),
                                bytes({0x49, 0x03, 0x03, 0x65, 0xd1, 0xbc, 0x75, 0x00, 0x27, 0x01, 0x01, 0x10})),
                         bytes({0x01, 0x00, 0x00, 0x00, 0x01})),
                  decode_redeem_item_grant);
    check_refused(concat(concat(repeat(bytes({0x29, 0x1b, 0x03}), 2),
                                bytes({0x49, 0x03, 0x03, 0x65, 0xd1, 0xbc, 0x75, 0x00, 0x28, 0x01, 0x01, 0x00})),
                         bytes({0x01, 0x00, 0x00, 0x00, 0x01})),
                  decode_redeem_item_grant);
    check_refused(concat(concat(repeat(bytes({0x29, 0x1b, 0x03}), 2),
                                bytes({0x49, 0x03, 0x03, 0x65, 0xd1, 0xbc, 0x75, 0x00, 0x27, 0x01, 0x02, 0x00})),
                         bytes({0x01, 0x00, 0x00, 0x00, 0x01})),
                  decode_redeem_item_grant);
    // A version past the newest checked, three header levels (the sync family's), a ping's single one.
    check_refused(concat(redeem_head(0x04), bytes({0x01, 0x00, 0x00, 0x00, 0x01})), decode_redeem_item_grant);
    check_refused(concat(bytes({0x29, 0x1b, 0x03}), success), decode_redeem_item_grant);
    check_refused(std::vector<std::byte>(success.begin() + 3, success.end()), decode_redeem_item_grant);
    // A huge answer: a megabyte after the last field.
    check_refused(concat(success, std::vector<std::byte>(1u << 20, std::byte{0})), decode_redeem_item_grant);
}
