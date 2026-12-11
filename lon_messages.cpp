#include "lon_messages.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

#include "hailstone_byte_io.h"

namespace lon::msg {

namespace {

using wire::Reader;
using wire::Writer;

constexpr std::size_t kIntPairMinBytes = 2 * wire::kCompactMinBytes;
constexpr std::int32_t kFalseValue = 0;
constexpr std::int32_t kTrueValue = 1;

std::string number(std::int64_t value) { return std::to_string(value); }

bool version_supported(std::int32_t version, std::int32_t newest) {
    return version >= kMinVersion && version <= newest;
}

// --- Field helpers ---

bool read_bool(Reader& r) { return r.compact() != kFalseValue; }

void write_bool(Writer& w, bool value) { w.compact(value ? kTrueValue : kFalseValue); }

std::vector<IntPair> read_int_pairs(Reader& r) {
    std::vector<IntPair> pairs;
    const std::size_t count = r.list_count(kIntPairMinBytes, kMaxIntPairs);
    if (!r.ok()) return pairs;
    pairs.reserve(count); // bounded by list_count against the remaining bytes
    for (std::size_t i = 0; i < count && r.ok(); ++i) {
        IntPair p;
        p.key = r.compact();
        p.value = r.compact();
        pairs.push_back(p);
    }
    if (!r.ok()) pairs.clear();
    return pairs;
}

bool write_int_pairs(Writer& w, const std::vector<IntPair>& pairs) {
    if (pairs.size() > static_cast<std::size_t>(kMaxIntPairs)) return false;
    w.compact(static_cast<std::int32_t>(pairs.size()));
    for (const IntPair& p : pairs) {
        w.compact(p.key);
        w.compact(p.value);
    }
    return true;
}

// --- Whole-message frames ---

// Reads the headers, checks the version, lets `fields` read the rest, and needs the data to end there, or, when
// `raw_tail` is given, exactly *raw_tail bytes (set by `fields`) before the end: raw bytes the caller cuts out.
template <typename T, typename Fields>
Result<T> decode_with(std::span<const std::byte> object, std::int32_t class_id, std::size_t levels,
                      std::int32_t newest, Fields fields, const std::size_t* raw_tail = nullptr) {
    Result<T> result;
    Reader r(object);
    const std::int32_t version = r.expect_headers(class_id, levels);
    if (!r.ok()) {
        result.error = r.error();
        return result;
    }
    if (!version_supported(version, newest)) {
        result.error = "class " + number(class_id) + " version " + number(version) + " unsupported (known " +
                       number(kMinVersion) + ".." + number(newest) + ")";
        return result;
    }
    T value;
    value.version = version;
    fields(r, value);
    const std::size_t expected_rest = raw_tail != nullptr ? *raw_tail : 0;
    if (r.ok() && r.remaining() != expected_rest) {
        r.fail("class " + number(class_id) + ": " + number(static_cast<std::int64_t>(r.remaining())) +
               " bytes after the last field");
    }
    if (!r.ok()) {
        result.error = r.error();
        return result;
    }
    result.value = std::move(value);
    return result;
}

// Writes the headers, then lets `fields` write the rest; `fields` returns false when something cannot be written.
template <typename Fields>
std::optional<std::vector<std::byte>> encode_with(std::int32_t class_id, std::size_t levels, std::int32_t version,
                                                  std::int32_t newest, Fields fields) {
    if (!version_supported(version, newest)) return std::nullopt;
    Writer w;
    if (!w.headers({class_id, version}, levels)) return std::nullopt;
    if (!fields(w)) return std::nullopt;
    return w.take();
}

// --- Per-message fields (the version is in the value) ---

void read_fields(Reader& r, GatewayConnectionServer& m) {
    m.session_id = r.string();
    m.username = r.string();
    m.host = r.string();
    m.port = r.compact();
    m.success = read_bool(r);
    m.error_type = r.compact();
}

bool write_fields(Writer& w, const GatewayConnectionServer& m) {
    if (!w.string(m.session_id) || !w.string(m.username) || !w.string(m.host)) return false;
    w.compact(m.port);
    write_bool(w, m.success);
    w.compact(m.error_type);
    return true;
}

// The version gates both login requests share (0x1015cd40 and 0x1015d830): the field order after the first one.
constexpr std::int32_t kLoginGatePlatform = 2;
constexpr std::int32_t kLoginGateChallenge = 3;
constexpr std::int32_t kLoginGateFlag = 4;
constexpr std::int32_t kLoginGateClient = 5;
constexpr std::int32_t kLoginGateCharacterName = 6;
constexpr std::int32_t kLoginOnlyUnknownInt = 6;
constexpr std::int32_t kLoginGateTicket = 7;

// The fields after the first string (the second string of the password request is read by the caller).
template <typename Login>
void read_login_tail(Reader& r, Login& m, std::vector<IntPair>& pairs, bool& flag, std::int32_t& only_v6) {
    const std::int32_t v = m.version;
    if (v >= kLoginGatePlatform) {
        pairs = read_int_pairs(r);
        m.platform = r.string();
    }
    if (v >= kLoginGateChallenge) m.match_challenge_key = r.string();
    if (v >= kLoginGateFlag) flag = read_bool(r);
    if (v >= kLoginGateClient) {
        m.login_client = r.string();
        m.locale = r.string();
    }
    if (v >= kLoginGateCharacterName) m.character_name = r.string();
    if (v == kLoginOnlyUnknownInt) only_v6 = r.compact();
    if (v >= kLoginGateTicket) {
        m.character_id = r.string();
        m.ticket = r.string();
    }
}

template <typename Login>
bool write_login_tail(Writer& w, const Login& m, const std::vector<IntPair>& pairs, bool flag, std::int32_t only_v6) {
    const std::int32_t v = m.version;
    if (v >= kLoginGatePlatform) {
        if (!write_int_pairs(w, pairs) || !w.string(m.platform)) return false;
    }
    if (v >= kLoginGateChallenge && !w.string(m.match_challenge_key)) return false;
    if (v >= kLoginGateFlag) write_bool(w, flag);
    if (v >= kLoginGateClient && (!w.string(m.login_client) || !w.string(m.locale))) return false;
    if (v >= kLoginGateCharacterName && !w.string(m.character_name)) return false;
    if (v == kLoginOnlyUnknownInt) w.compact(only_v6);
    if (v >= kLoginGateTicket && (!w.string(m.character_id) || !w.string(m.ticket))) return false;
    return true;
}

// LoginCommand_Results gates (0x1015bc20).
constexpr std::int32_t kResultsGateUseExplanation = 2;
constexpr std::int32_t kResultsGateServerId = 4;
constexpr std::int32_t kResultsGateSessionId = 5;
constexpr std::int32_t kResultsGateRestrictions = 6;

// Sync gates.
constexpr std::int32_t kCompleteGateDeliveryId = 2;           // 0x101aef00
constexpr std::int32_t kStartGateCounts = 2;                  // 0x101b1780
constexpr std::int32_t kStartGateUnknown4 = 3;
constexpr std::int32_t kStartInstancesGateModId = 2;          // 0x101b2530
constexpr std::int32_t kSendInstancesGateNonTradable = 2;     // 0x101b0c00
constexpr std::int32_t kDeliveryGateModId = 2;                // 0x101b2100
constexpr std::int32_t kDeliveryGateSilent = 3;
constexpr std::int32_t kDeliveryGateTransaction = 4;
constexpr std::int32_t kDeliveryGateInstances = 5;
constexpr std::int32_t kDeliveryGateNonTradable = 6;

} // namespace

// --- Routing ---

std::vector<std::byte> add_routing(const Routing& routing, std::span<const std::byte> object) {
    hailstone::ByteWriter out;
    out.reserve(kRoutingBytes + object.size());
    out.be(routing.service);
    out.be(routing.unknown_2);
    out.be(routing.target_id);
    out.bytes(object);
    return out.take();
}

Result<Routed> split_routing(std::span<const std::byte> payload) {
    Result<Routed> result;
    if (payload.size() < kRoutingBytes) {
        result.error = "payload of " + number(static_cast<std::int64_t>(payload.size())) +
                       " bytes is shorter than the routing prefix";
        return result;
    }
    hailstone::ByteReader in(payload.first(kRoutingBytes));
    Routed routed;
    routed.routing.service = in.be<std::uint32_t>();
    routed.routing.unknown_2 = in.be<std::uint32_t>();
    routed.routing.target_id = in.be<std::uint32_t>();
    routed.object = payload.subspan(kRoutingBytes);
    result.value = routed;
    return result;
}

// --- Envelope ---

Result<Envelope> peek(std::span<const std::byte> object) {
    Result<Envelope> result;
    Reader r(object);
    const wire::Header h = r.header();
    if (!r.ok()) {
        result.error = r.error();
        return result;
    }
    result.value = Envelope{h.class_id, h.version};
    return result;
}

// --- Gateway ---

std::optional<std::vector<std::byte>> encode(const GatewayConnectionServer& m) {
    return encode_with(kClassGatewayConnectionServer, kCommandHeaderLevels, m.version,
                       kVersionGatewayConnectionServer, [&](Writer& w) { return write_fields(w, m); });
}

Result<GatewayConnectionServer> decode_gateway_connection_server(std::span<const std::byte> object) {
    return decode_with<GatewayConnectionServer>(object, kClassGatewayConnectionServer, kCommandHeaderLevels,
                                                kVersionGatewayConnectionServer,
                                                [](Reader& r, GatewayConnectionServer& m) { read_fields(r, m); });
}

// --- Login requests ---

std::optional<std::vector<std::byte>> encode(const LoginPassword& m) {
    return encode_with(kClassLoginPassword, kCommandHeaderLevels, m.version, kVersionLoginPassword, [&](Writer& w) {
        if (!w.string(m.username) || !w.string(m.password)) return false;
        return write_login_tail(w, m, m.unknown_3, m.unknown_6, m.unknown_10);
    });
}

Result<LoginPassword> decode_login_password(std::span<const std::byte> object) {
    return decode_with<LoginPassword>(object, kClassLoginPassword, kCommandHeaderLevels, kVersionLoginPassword,
                                      [](Reader& r, LoginPassword& m) {
                                          m.username = r.string();
                                          m.password = r.string();
                                          read_login_tail(r, m, m.unknown_3, m.unknown_6, m.unknown_10);
                                      });
}

std::optional<std::vector<std::byte>> encode(const LoginSessionId& m) {
    return encode_with(kClassLoginSessionId, kCommandHeaderLevels, m.version, kVersionLoginSessionId,
                       [&](Writer& w) {
                           if (!w.string(m.session_id)) return false;
                           return write_login_tail(w, m, m.unknown_2, m.is_parent_session_id, m.unknown_9);
                       });
}

Result<LoginSessionId> decode_login_session_id(std::span<const std::byte> object) {
    return decode_with<LoginSessionId>(object, kClassLoginSessionId, kCommandHeaderLevels, kVersionLoginSessionId,
                                       [](Reader& r, LoginSessionId& m) {
                                           m.session_id = r.string();
                                           read_login_tail(r, m, m.unknown_2, m.is_parent_session_id, m.unknown_9);
                                       });
}

// --- Login result ---

std::optional<std::vector<std::byte>> encode(const LoginResults& m) {
    if (m.version >= kResultsGateRestrictions &&
        (m.restrictions_compressed.size() > kMaxRestrictionsBytes || m.restrictions_inflated_size < 0)) {
        return std::nullopt;
    }
    auto out = encode_with(kClassLoginResults, kCommandHeaderLevels, m.version, kVersionLoginResults, [&](Writer& w) {
        const std::int32_t v = m.version;
        write_bool(w, m.succeeded);
        if (v < kLoginResultsFirstExplanationCode) {
            if (!w.string(m.explanation_text)) return false;
        } else {
            w.compact(m.explanation);
        }
        w.compact(m.account_id);
        if (v >= kResultsGateUseExplanation) write_bool(w, m.use_explanation);
        if (v >= kResultsGateServerId) w.compact(m.server_id);
        if (v >= kResultsGateSessionId && !w.string(m.session_id)) return false;
        if (v >= kResultsGateRestrictions) {
            w.compact(m.restrictions_inflated_size);
            w.compact(static_cast<std::int32_t>(m.restrictions_compressed.size()));
        }
        return true;
    });
    // The stream is raw bytes at the very end (wire::Writer has no raw-bytes call).
    if (out && m.version >= kResultsGateRestrictions) {
        out->insert(out->end(), m.restrictions_compressed.begin(), m.restrictions_compressed.end());
    }
    return out;
}

Result<LoginResults> decode_login_results(std::span<const std::byte> object) {
    // The compressed stream is the last field and runs to the end of the payload. wire::Reader cannot hand out raw
    // bytes, so the reader stops before the stream and the stream is cut from `object` afterwards.
    std::size_t stream_size = 0;
    auto result = decode_with<LoginResults>(
        object, kClassLoginResults, kCommandHeaderLevels, kVersionLoginResults,
        [&](Reader& r, LoginResults& m) {
            const std::int32_t v = m.version;
            m.succeeded = read_bool(r);
            if (v < kLoginResultsFirstExplanationCode) {
                m.explanation_text = r.string();
            } else {
                m.explanation = r.compact();
            }
            m.account_id = r.compact();
            if (v >= kResultsGateUseExplanation) m.use_explanation = read_bool(r);
            if (v >= kResultsGateServerId) m.server_id = r.compact();
            if (v >= kResultsGateSessionId) m.session_id = r.string();
            if (v < kResultsGateRestrictions) return;
            m.restrictions_inflated_size = r.compact();
            const std::int32_t size = r.compact();
            if (!r.ok()) return;
            if (m.restrictions_inflated_size < 0) {
                r.fail("negative inflated size of the account restrictions");
                return;
            }
            if (size < 0 || static_cast<std::size_t>(size) > kMaxRestrictionsBytes) {
                r.fail("account restrictions size " + number(size) + " out of range");
                return;
            }
            stream_size = static_cast<std::size_t>(size); // decode_with checks it against what remains
        },
        &stream_size);
    if (result.value && result.value->version >= kResultsGateRestrictions) {
        const auto stream = object.last(stream_size); // decode_with made sure exactly these bytes remain
        result.value->restrictions_compressed.assign(stream.begin(), stream.end());
    }
    return result;
}

// --- Ping ---

std::optional<std::vector<std::byte>> encode(const Ping& m) {
    return encode_with(kClassPing, kPingHeaderLevels, m.version, kVersionPing, [&](Writer& w) {
        w.compact(m.spoof_value);
        return true;
    });
}

Result<Ping> decode_ping(std::span<const std::byte> object) {
    return decode_with<Ping>(object, kClassPing, kPingHeaderLevels, kVersionPing,
                             [](Reader& r, Ping& m) { m.spoof_value = r.compact(); });
}

// --- Collection sync ---

std::optional<std::vector<std::byte>> encode(const SyncUpdate& m) {
    return encode_with(kClassSyncUpdate, kCommandHeaderLevels, m.version, kVersionSyncUpdate,
                       [](Writer&) { return true; });
}

Result<SyncUpdate> decode_sync_update(std::span<const std::byte> object) {
    return decode_with<SyncUpdate>(object, kClassSyncUpdate, kCommandHeaderLevels, kVersionSyncUpdate,
                                   [](Reader&, SyncUpdate&) {});
}

std::optional<std::vector<std::byte>> encode(const SyncComplete& m) {
    return encode_with(kClassSyncComplete, kCommandHeaderLevels, m.version, kVersionSyncComplete, [&](Writer& w) {
        if (m.version >= kCompleteGateDeliveryId) w.compact(m.delivery_id);
        return true;
    });
}

Result<SyncComplete> decode_sync_complete(std::span<const std::byte> object) {
    return decode_with<SyncComplete>(object, kClassSyncComplete, kCommandHeaderLevels, kVersionSyncComplete,
                                     [](Reader& r, SyncComplete& m) {
                                         if (m.version >= kCompleteGateDeliveryId) m.delivery_id = r.compact();
                                     });
}

std::optional<std::vector<std::byte>> encode(const SyncStart& m) {
    return encode_with(kClassSyncStart, kCommandHeaderLevels, m.version, kVersionSyncStart, [&](Writer& w) {
        if (m.version >= kStartGateCounts) {
            w.compact(m.instance_count);
            w.compact(m.collection_mod_id);
            w.compact(m.account_id);
        }
        if (m.version >= kStartGateUnknown4) w.compact(m.unknown_4);
        return true;
    });
}

Result<SyncStart> decode_sync_start(std::span<const std::byte> object) {
    return decode_with<SyncStart>(object, kClassSyncStart, kCommandHeaderLevels, kVersionSyncStart,
                                  [](Reader& r, SyncStart& m) {
                                      if (m.version >= kStartGateCounts) {
                                          m.instance_count = r.compact();
                                          m.collection_mod_id = r.compact();
                                          m.account_id = r.compact();
                                      }
                                      if (m.version >= kStartGateUnknown4) m.unknown_4 = r.compact();
                                  });
}

std::optional<std::vector<std::byte>> encode(const SyncStartInstances& m) {
    return encode_with(kClassSyncStartInstances, kCommandHeaderLevels, m.version, kVersionSyncStartInstances,
                       [&](Writer& w) {
                           w.compact(m.account_id);
                           w.compact(m.collection_type);
                           w.compact(m.archetype_count);
                           if (m.version >= kStartInstancesGateModId) w.compact(m.collection_mod_id);
                           return true;
                       });
}

Result<SyncStartInstances> decode_sync_start_instances(std::span<const std::byte> object) {
    return decode_with<SyncStartInstances>(object, kClassSyncStartInstances, kCommandHeaderLevels,
                                           kVersionSyncStartInstances, [](Reader& r, SyncStartInstances& m) {
                                               m.account_id = r.compact();
                                               m.collection_type = r.compact();
                                               m.archetype_count = r.compact();
                                               if (m.version >= kStartInstancesGateModId) {
                                                   m.collection_mod_id = r.compact();
                                               }
                                           });
}

std::optional<std::vector<std::byte>> encode(const SyncSendInstances& m) {
    return encode_with(kClassSyncSendInstances, kCommandHeaderLevels, m.version, kVersionSyncSendInstances,
                       [&](Writer& w) {
                           w.compact(m.base_archetype_id);
                           w.compact(m.archetype_count);
                           if (!w.instance_id_list(m.instances)) return false;
                           if (m.version >= kSendInstancesGateNonTradable) {
                               if (!w.instance_id_list(m.non_tradable_instances)) return false;
                               w.compact(m.delivery_id);
                           }
                           return true;
                       });
}

Result<SyncSendInstances> decode_sync_send_instances(std::span<const std::byte> object) {
    return decode_with<SyncSendInstances>(object, kClassSyncSendInstances, kCommandHeaderLevels,
                                          kVersionSyncSendInstances, [](Reader& r, SyncSendInstances& m) {
                                              m.base_archetype_id = r.compact();
                                              m.archetype_count = r.compact();
                                              m.instances = r.instance_id_list();
                                              if (m.version >= kSendInstancesGateNonTradable) {
                                                  m.non_tradable_instances = r.instance_id_list();
                                                  m.delivery_id = r.compact();
                                              }
                                          });
}

std::optional<std::vector<std::byte>> encode(const SyncStartDelivery& m) {
    return encode_with(kClassSyncStartDelivery, kCommandHeaderLevels, m.version, kVersionSyncStartDelivery,
                       [&](Writer& w) {
                           const std::int32_t v = m.version;
                           w.compact(m.archetype_count);
                           if (v >= kDeliveryGateModId) w.compact(m.collection_mod_id);
                           if (v >= kDeliveryGateSilent) write_bool(w, m.silent);
                           if (v >= kDeliveryGateTransaction) {
                               w.compact(m.delivery_id);
                               w.compact(m.transaction_id);
                               if (!w.string(m.transaction_source)) return false;
                               w.compact(m.transaction_source_id);
                               w.compact(m.transaction_source_id_2);
                           }
                           if (v >= kDeliveryGateInstances && !w.instance_id_list(m.instances)) return false;
                           if (v >= kDeliveryGateNonTradable && !w.instance_id_list(m.non_tradable_instances)) {
                               return false;
                           }
                           return true;
                       });
}

Result<SyncStartDelivery> decode_sync_start_delivery(std::span<const std::byte> object) {
    return decode_with<SyncStartDelivery>(object, kClassSyncStartDelivery, kCommandHeaderLevels,
                                          kVersionSyncStartDelivery, [](Reader& r, SyncStartDelivery& m) {
                                              const std::int32_t v = m.version;
                                              m.archetype_count = r.compact();
                                              if (v >= kDeliveryGateModId) m.collection_mod_id = r.compact();
                                              if (v >= kDeliveryGateSilent) m.silent = read_bool(r);
                                              if (v >= kDeliveryGateTransaction) {
                                                  m.delivery_id = r.compact();
                                                  m.transaction_id = r.compact();
                                                  m.transaction_source = r.string();
                                                  m.transaction_source_id = r.compact();
                                                  m.transaction_source_id_2 = r.compact();
                                              }
                                              if (v >= kDeliveryGateInstances) m.instances = r.instance_id_list();
                                              if (v >= kDeliveryGateNonTradable) {
                                                  m.non_tradable_instances = r.instance_id_list();
                                              }
                                          });
}

std::optional<std::vector<std::byte>> encode(const SyncRemoveInstances& m) {
    return encode_with(kClassSyncRemoveInstances, kCommandHeaderLevels, m.version, kVersionSyncRemoveInstances,
                       [&](Writer& w) { return w.instance_id_list(m.instances); });
}

Result<SyncRemoveInstances> decode_sync_remove_instances(std::span<const std::byte> object) {
    return decode_with<SyncRemoveInstances>(object, kClassSyncRemoveInstances, kCommandHeaderLevels,
                                            kVersionSyncRemoveInstances, [](Reader& r, SyncRemoveInstances& m) {
                                                m.instances = r.instance_id_list();
                                            });
}

std::optional<std::vector<std::byte>> encode(const SyncBulkFulfillment& m) {
    return encode_with(kClassSyncBulkFulfillment, kCommandHeaderLevels, m.version, kVersionSyncBulkFulfillment,
                       [&](Writer& w) { return w.instance_id_list(m.instances); });
}

Result<SyncBulkFulfillment> decode_sync_bulk_fulfillment(std::span<const std::byte> object) {
    return decode_with<SyncBulkFulfillment>(object, kClassSyncBulkFulfillment, kCommandHeaderLevels,
                                            kVersionSyncBulkFulfillment, [](Reader& r, SyncBulkFulfillment& m) {
                                                m.instances = r.instance_id_list();
                                            });
}

// --- Redeeming a loot card ---

namespace {

// The nullable property set (writer 0x100b5b80: 1 for none, else 0 and the set's own writer 0x10191e30, which writes
// its header and then the pairs' count through 0x10191700).
constexpr std::int32_t kObjectPresent = 0;
constexpr std::int32_t kObjectAbsent = 1;
constexpr std::int32_t kNoPairs = 0;

bool write_empty_properties(Writer& w, bool present) {
    if (!present) {
        w.compact(kObjectAbsent);
        return true;
    }
    w.compact(kObjectPresent);
    if (!w.headers({kClassPropertySet, kVersionPropertySet}, kPropertySetHeaderLevels)) return false;
    w.compact(kNoPairs);
    return true;
}

// Reads the nullable set; true when one was there. Only an empty set is accepted.
bool read_empty_properties(Reader& r) {
    if (r.compact() != kObjectPresent) return false; // (0x1000dd90: any other value is "none")
    if (!r.ok()) return false;
    const std::int32_t version = r.expect_headers(kClassPropertySet, kPropertySetHeaderLevels);
    if (!r.ok()) return false;
    if (version != kVersionPropertySet) {
        r.fail("property set version " + number(version) + " unsupported");
        return false;
    }
    const std::int32_t count = r.compact();
    if (r.ok() && (count < 0 || count > kMaxRedeemProperties)) {
        r.fail("property set with " + number(count) + " entries (only an empty one is read)");
    }
    return r.ok();
}

} // namespace

std::optional<std::vector<std::byte>> encode(const RedeemItemGrant& m) {
    return encode_with(kClassRedeemItemGrant, kECommHeaderLevels, m.version, kVersionRedeemItemGrant, [&](Writer& w) {
        w.compact(m.account_id);
        w.compact(m.item_grant_archetype_id);
        if (!write_empty_properties(w, m.has_properties)) return false;
        write_bool(w, m.response);
        w.compact(m.error_code);
        write_bool(w, m.is_conversion);
        if (m.version >= kRedeemGateAlternate) w.compact(m.alternate_item_grant_archetype_id);
        if (m.version >= kRedeemGateTradableState) w.compact(m.tradable_state);
        return true;
    });
}

Result<RedeemItemGrant> decode_redeem_item_grant(std::span<const std::byte> object) {
    return decode_with<RedeemItemGrant>(object, kClassRedeemItemGrant, kECommHeaderLevels, kVersionRedeemItemGrant,
                                        [](Reader& r, RedeemItemGrant& m) {
                                            m.account_id = r.compact();
                                            m.item_grant_archetype_id = r.compact();
                                            m.has_properties = read_empty_properties(r);
                                            m.response = read_bool(r);
                                            m.error_code = r.compact();
                                            m.is_conversion = read_bool(r);
                                            if (m.version >= kRedeemGateAlternate) {
                                                m.alternate_item_grant_archetype_id = r.compact();
                                            }
                                            if (m.version >= kRedeemGateTradableState) {
                                                m.tradable_state = r.compact();
                                            }
                                        });
}

} // namespace lon::msg
