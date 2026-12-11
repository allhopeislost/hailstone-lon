// The session state machine (lon_session.h) against a scripted in-process server (lon_fake_server.h). Time is a
// hand-driven clock: nothing sleeps.
#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "lon_fake_server.h"
#include "lon_messages.h"
#include "lon_session.h"
#include "lon_wire.h"

using lon::session::Event;
using lon::session::EventKind;
using lon::session::LoginMethod;
using lon::session::Millis;
using lon::session::OpenResult;
using lon::session::Phase;
using lon::test::FakeBehaviour;
using lon::test::FakeServer;
using lon::test::Stage;
using lon::wire::InstanceId;

namespace {

constexpr std::int32_t kFirstArchetype = 1'000'001;
constexpr std::int32_t kArchetypes = 300;
constexpr std::int32_t kCopies = 10;
constexpr std::size_t kNonTradable = 50;
constexpr std::int32_t kPackCards = 15;
constexpr InstanceId kProduct{1'900'001, 0, 77};
constexpr Millis kStart = 1'000;
constexpr Millis kFastStep = 10;
constexpr Millis kSlowStep = 1'000;
constexpr std::size_t kMaxPulses = 200'000;

std::vector<InstanceId> make_collection() {
    std::vector<InstanceId> out;
    for (std::int32_t a = 0; a < kArchetypes; ++a) {
        for (std::int32_t c = 0; c < kCopies; ++c) out.push_back(InstanceId{kFirstArchetype + a, 0, a * kCopies + c + 1});
    }
    return out;
}

FakeBehaviour standard() {
    FakeBehaviour b;
    b.collection = make_collection();
    b.collection.push_back(kProduct);
    b.non_tradable.assign(b.collection.begin(), b.collection.begin() + static_cast<std::ptrdiff_t>(kNonTradable));
    for (std::int32_t i = 0; i < kPackCards; ++i) b.pack_contents.push_back(InstanceId{kFirstArchetype + i, 0, 0});
    return b;
}

// What the client logs in with. Kept apart from the server's FakeBehaviour (what it accepts), so a test can make the
// two disagree.
constexpr const char* kClientPassword = "example-password";
constexpr const char* kClientSessionId = "example-session";

lon::session::Config config_for(const FakeBehaviour& b, LoginMethod method) {
    lon::session::Config c;
    c.gateway_host = b.gateway_host;
    c.gateway_port = b.gateway_port;
    c.method = method;
    c.username = b.username;
    c.secret = method == LoginMethod::password ? kClientPassword : kClientSessionId;
    return c;
}

struct Rig {
    FakeServer server;
    lon::session::Session session;
    Millis now = kStart;

    explicit Rig(FakeBehaviour b) : server(std::move(b)), session(server) {}

    bool start(LoginMethod method = LoginMethod::password) {
        return session.start(config_for(server.behaviour(), method), now);
    }
    void pulse(std::size_t count = 1, Millis step = kFastStep) {
        for (std::size_t i = 0; i < count; ++i) {
            now += step;
            session.pulse(now);
        }
    }
    // Pulses until the phase is reached or the session ended; true when reached.
    bool run_until(Phase phase, Millis step = kFastStep, std::size_t max_pulses = kMaxPulses) {
        for (std::size_t i = 0; i < max_pulses; ++i) {
            const Phase p = session.status().phase;
            if (p == phase) return true;
            if (p == Phase::failed || p == Phase::idle) return false;
            pulse(1, step);
        }
        return session.status().phase == phase;
    }
    std::vector<Event> drain() {
        std::vector<Event> out;
        for (std::size_t i = 0; i <= lon::session::kMaxPendingEvents; ++i) {
            std::optional<Event> e = session.next_event();
            if (!e) break;
            out.push_back(std::move(*e));
        }
        return out;
    }
};

bool has_event(const std::vector<Event>& events, EventKind kind) {
    for (const Event& e : events) {
        if (e.kind == kind) return true;
    }
    return false;
}

bool reason_has(const Rig& rig, const std::string& text) {
    return rig.session.status().reason.find(text) != std::string::npos;
}

// A fixed pseudo-random sequence (a linear congruential generator), the same on every run.
constexpr std::uint32_t kLcgSeed = 12'345;
constexpr std::uint32_t kLcgMultiplier = 1'103'515'245u;
constexpr std::uint32_t kLcgIncrement = 12'345u;
constexpr unsigned kLcgTopByteShift = 24;
constexpr std::size_t kJunkBytes = 4'096;
constexpr std::size_t kJunkFrames = 50;
constexpr std::size_t kJunkFrameBytes = 20;

std::vector<std::byte> pseudo_random_bytes(std::size_t count) {
    std::vector<std::byte> out;
    std::uint32_t state = kLcgSeed;
    for (std::size_t i = 0; i < count; ++i) {
        state = state * kLcgMultiplier + kLcgIncrement;
        out.push_back(static_cast<std::byte>(state >> kLcgTopByteShift));
    }
    return out;
}

std::vector<std::byte> frame_of(const std::vector<std::byte>& object) {
    std::optional<std::vector<std::byte>> f = lon::wire::encode_frame(object);
    return f ? *f : std::vector<std::byte>{};
}

} // namespace

TEST_CASE("session: gateway, password login, sync in parts, open a pack") {
    Rig rig(standard());
    REQUIRE(rig.start());
    CHECK(rig.session.status().phase == Phase::connecting);
    REQUIRE(rig.run_until(Phase::ready));

    // What the client sent.
    REQUIRE(rig.server.gateway_request);
    CHECK(rig.server.gateway_request->username == "example");
    CHECK(rig.server.gateway_request->session_id.empty());
    CHECK(rig.server.closed_by_client(rig.server.gateway_handle()));
    REQUIRE(rig.server.login_password);
    const lon::msg::LoginPassword& login = *rig.server.login_password;
    CHECK(login.version == lon::msg::kVersionLoginPassword);
    CHECK(login.username == "example");
    CHECK(login.password == "example-password");
    // Three keys, always, sorted; keys 2 and 4 default to 0.
    REQUIRE(login.unknown_3.size() == 3);
    CHECK(login.unknown_3[0] == lon::msg::IntPair{lon::session::kLoginPairUnknownKey,
                                                  lon::session::kLoginPairUnknownValue});
    CHECK(login.unknown_3[1] == lon::msg::IntPair{lon::session::kLoginPairCardIndexKey, 0});
    CHECK(login.unknown_3[2] == lon::msg::IntPair{lon::session::kLoginPairActionIndexKey, 0});
    CHECK(rig.server.gateway_request->error_type == lon::session::kGatewayRequestErrorType);
    CHECK(login.platform == lon::session::kDefaultPlatform);
    CHECK(login.login_client == lon::session::kLoginClientStandalone);
    CHECK(login.locale == lon::session::kDefaultLocale);
    CHECK_FALSE(rig.server.bad_routing);
    CHECK_FALSE(rig.server.bad_message);
    CHECK(rig.server.updates == rig.server.behaviour().sync_parts + 2); // Start, StartInstances, every part

    // The collection.
    const lon::session::Collection& coll = rig.session.collection();
    CHECK(rig.session.account_id() == 4242);
    CHECK(coll.instance_count() == rig.server.behaviour().collection.size());
    CHECK(coll.archetype_count() == static_cast<std::size_t>(kArchetypes) + 1);
    CHECK(coll.mod_id() == rig.server.behaviour().mod_id);
    CHECK(coll.tradable(rig.server.behaviour().collection.front()) == std::optional<bool>(false));
    CHECK(coll.tradable(rig.server.behaviour().collection[kNonTradable]) == std::optional<bool>(true));
    CHECK(coll.holds(kProduct));
    const lon::session::Status st = rig.session.status();
    CHECK(st.archetypes_total == kArchetypes + 1);
    CHECK(st.archetypes_received >= st.archetypes_total);
    std::vector<Event> events = rig.drain();
    REQUIRE(events.size() == 2);
    CHECK(events[0].kind == EventKind::logged_in);
    CHECK(events[1].kind == EventKind::sync_finished);

    // Refusals.
    const InstanceId stranger{1'900'002, 0, 1};
    CHECK(rig.session.open(std::vector<InstanceId>{}) == OpenResult::empty);
    CHECK(rig.session.open(std::vector<InstanceId>{stranger}) == OpenResult::not_held);
    CHECK(rig.session.open(std::vector<InstanceId>{kProduct, kProduct}) == OpenResult::duplicate);
    CHECK(rig.server.bulk_requests.empty());

    // Open one pack: removal, then delivery and its Complete.
    const std::size_t before = coll.instance_count();
    REQUIRE(rig.session.open(std::vector<InstanceId>{kProduct}) == OpenResult::sent);
    REQUIRE(rig.server.bulk_requests.size() == 1);
    CHECK(rig.server.bulk_requests[0].instances == std::vector<InstanceId>{kProduct});
    rig.pulse(5);
    events = rig.drain();
    REQUIRE(events.size() == 2);
    CHECK(events[0].kind == EventKind::instances_removed);
    CHECK(events[0].instances == std::vector<lon::session::OwnedInstance>{{kProduct, true}});
    CHECK(events[1].kind == EventKind::delivery);
    CHECK(events[1].text == "Example Booster Pack");
    REQUIRE(events[1].instances.size() == static_cast<std::size_t>(kPackCards));
    CHECK_FALSE(events[1].instances[0].tradable);
    CHECK(events[1].instances[1].tradable);
    CHECK_FALSE(coll.holds(kProduct));
    CHECK(coll.instance_count() == before - 1 + static_cast<std::size_t>(kPackCards));
    CHECK(coll.holds(events[1].instances[3].id));
    CHECK(coll.mod_id() == rig.server.behaviour().delivery_mod_id);
    CHECK(rig.session.status().phase == Phase::ready);

    // Pings every 10 s, none earlier; a silent server stays connected until the silence bound.
    const std::size_t pings = rig.server.pings;
    rig.pulse(25, kSlowStep);
    CHECK(rig.server.pings >= pings + 2);
    CHECK(rig.server.pings <= pings + 3);
    CHECK(rig.session.status().phase == Phase::ready);

    rig.session.close();
    CHECK(rig.session.status().phase == Phase::idle);
    CHECK(rig.server.closed_by_client(rig.server.server_handle()));
    CHECK(rig.session.open(std::vector<InstanceId>{events[1].instances[3].id}) == OpenResult::not_ready);
}

TEST_CASE("session: session ID login") {
    Rig rig(standard());
    REQUIRE(rig.start(LoginMethod::session_id));
    REQUIRE(rig.run_until(Phase::ready));
    REQUIRE(rig.server.gateway_request);
    CHECK(rig.server.gateway_request->session_id == "example-session");
    CHECK_FALSE(rig.server.login_password);
    REQUIRE(rig.server.login_session_id);
    CHECK(rig.server.login_session_id->session_id == "example-session");
    CHECK(rig.server.login_session_id->login_client == lon::session::kLoginClientStandalone);
    CHECK_FALSE(rig.server.login_session_id->is_parent_session_id);
}

TEST_CASE("session: the server's ping is not answered") {
    Rig rig(standard());
    REQUIRE(rig.start());
    REQUIRE(rig.run_until(Phase::ready));
    const std::size_t pings = rig.server.pings;
    const std::optional<std::vector<std::byte>> ping = lon::msg::encode(lon::msg::Ping{});
    REQUIRE(ping);
    rig.server.push_message(rig.server.server_handle(), *ping);
    rig.pulse(3);
    CHECK(rig.server.pings == pings);
    CHECK(rig.session.skipped_count() == 0);
}

TEST_CASE("session: refusals") {
    SUBCASE("wrong password") {
        FakeBehaviour b = standard();
        b.password = "something-else";
        Rig rig(std::move(b));
        REQUIRE(rig.start());
        CHECK_FALSE(rig.run_until(Phase::ready));
        CHECK(rig.session.status().phase == Phase::failed);
        CHECK(reason_has(rig, "refused (code 2)"));
        CHECK_FALSE(reason_has(rig, "example-password"));
        const std::vector<Event> events = rig.drain();
        REQUIRE_FALSE(events.empty());
        CHECK(events.back().kind == EventKind::failed);
        CHECK(rig.server.open_count() == 0);
    }
    SUBCASE("gateway refuses") {
        FakeBehaviour b = standard();
        b.gateway_refuses = true;
        Rig rig(std::move(b));
        REQUIRE(rig.start());
        CHECK_FALSE(rig.run_until(Phase::ready));
        CHECK(reason_has(rig, "gateway refused (error type 5)"));
        CHECK(rig.server.server_handle() == 0);
    }
    SUBCASE("gateway gives a bad port") {
        for (std::int32_t port : {0, -1, 70'000}) {
            CAPTURE(port);
            FakeBehaviour b = standard();
            b.server_port = port;
            Rig rig(std::move(b));
            REQUIRE(rig.start());
            CHECK_FALSE(rig.run_until(Phase::ready));
            CHECK(reason_has(rig, "unusable server address"));
            CHECK(rig.server.server_handle() == 0);
        }
    }
    SUBCASE("no secret") {
        FakeBehaviour b = standard();
        Rig rig(b);
        lon::session::Config c = config_for(b, LoginMethod::password);
        c.secret.clear();
        CHECK_FALSE(rig.session.start(std::move(c), rig.now));
        CHECK(rig.session.status().phase == Phase::failed);
        CHECK(rig.server.gateway_handle() == 0);
    }
}

TEST_CASE("session: every connection dropping at each stage") {
    const std::pair<Stage, const char*> cases[] = {
        {Stage::gateway_connect, "could not connect to the gateway"},
        {Stage::gateway_reply, "the gateway closed the connection"},
        {Stage::server_connect, "could not connect to the card game server"},
        {Stage::login_reply, "card game server closed the connection"},
        {Stage::sync_start, "card game server closed the connection"},
        {Stage::sync_parts, "card game server closed the connection"},
        {Stage::ready, "card game server closed the connection"},
    };
    for (const auto& [stage, reason] : cases) {
        CAPTURE(static_cast<int>(stage));
        FakeBehaviour b = standard();
        b.drop_at = stage;
        Rig rig(std::move(b));
        REQUIRE(rig.start());
        CHECK(rig.run_until(Phase::failed));
        CHECK(reason_has(rig, reason));
        CHECK(rig.server.open_count() == 0);
        const std::vector<Event> events = rig.drain();
        CHECK(has_event(events, EventKind::sync_finished) == (stage == Stage::ready));
        REQUIRE_FALSE(events.empty());
        CHECK(events.back().kind == EventKind::failed);
    }
}

TEST_CASE("session: a server going silent at each stage") {
    const std::pair<Stage, const char*> cases[] = {
        {Stage::gateway_connect, "gateway did not accept the connection in time"},
        {Stage::gateway_reply, "gateway did not answer in time"},
        {Stage::server_connect, "card game server did not accept the connection in time"},
        {Stage::login_reply, "did not answer the login in time"},
        {Stage::sync_start, "went silent"},
        {Stage::sync_parts, "went silent"},
        {Stage::ready, "went silent"},
    };
    for (const auto& [stage, reason] : cases) {
        CAPTURE(static_cast<int>(stage));
        FakeBehaviour b = standard();
        b.silent_at = stage;
        Rig rig(std::move(b));
        REQUIRE(rig.start());
        const Millis started = rig.now;
        CHECK(rig.run_until(Phase::failed, kSlowStep, 1'000));
        CHECK(reason_has(rig, reason));
        CHECK(rig.now - started <= lon::session::kSilenceTimeoutMs + lon::session::kConnectTimeoutMs);
        CHECK(rig.server.open_count() == 0);
    }
}

TEST_CASE("session: unknown classes in the middle of everything") {
    FakeBehaviour b = standard();
    b.unknown_between = true;
    Rig rig(std::move(b));
    REQUIRE(rig.start());
    REQUIRE(rig.run_until(Phase::ready));
    CHECK(rig.session.collection().instance_count() == rig.server.behaviour().collection.size());
    CHECK(rig.session.skipped_count() > rig.server.behaviour().sync_parts);
    REQUIRE(rig.session.skipped_class_ids().size() == 1);
    CHECK(rig.session.skipped_class_ids()[0] == lon::test::kUnknownClassId);
    CHECK(rig.session.debug_line().find("999") != std::string::npos);
}

TEST_CASE("session: deliveries before and during the sync") {
    SUBCASE("before Start: reported, then replaced by the full sync") {
        FakeBehaviour b = standard();
        b.delivery_before_sync = true;
        Rig rig(std::move(b));
        REQUIRE(rig.start());
        REQUIRE(rig.run_until(Phase::ready));
        const std::vector<Event> events = rig.drain();
        CHECK(has_event(events, EventKind::delivery));
        CHECK(rig.session.collection().instance_count() == rig.server.behaviour().collection.size());
    }
    SUBCASE("between parts: its Complete does not end the sync") {
        FakeBehaviour b = standard();
        b.delivery_mid_sync = true;
        Rig rig(std::move(b));
        REQUIRE(rig.start());
        REQUIRE(rig.run_until(Phase::ready));
        CHECK(rig.server.updates == rig.server.behaviour().sync_parts + 2);
        CHECK(rig.session.collection().instance_count() ==
              rig.server.behaviour().collection.size() + static_cast<std::size_t>(kPackCards));
        CHECK(rig.session.collection().mod_id() == rig.server.behaviour().mod_id);
    }
}

TEST_CASE("session: bytes one at a time, and many frames in one read") {
    SUBCASE("one byte per read") {
        FakeBehaviour b = standard();
        b.one_byte_reads = true;
        Rig rig(std::move(b));
        REQUIRE(rig.start());
        REQUIRE(rig.run_until(Phase::ready));
        CHECK(rig.session.collection().instance_count() == rig.server.behaviour().collection.size());
    }
    SUBCASE("many frames at once, handled over several pulses") {
        Rig rig(standard());
        REQUIRE(rig.start());
        REQUIRE(rig.run_until(Phase::ready));
        const std::size_t unknowns = 3 * lon::session::kMaxFramesPerPulse;
        std::vector<std::byte> burst;
        const std::vector<std::byte> unknown = frame_of(FakeServer::unknown_message());
        for (std::size_t i = 0; i < unknowns; ++i) burst.insert(burst.end(), unknown.begin(), unknown.end());
        lon::msg::SyncRemoveInstances removal;
        removal.instances.push_back(kProduct);
        const std::optional<std::vector<std::byte>> object = lon::msg::encode(removal);
        REQUIRE(object);
        const std::vector<std::byte> tail = frame_of(*object);
        burst.insert(burst.end(), tail.begin(), tail.end());
        rig.server.push_raw(rig.server.server_handle(), burst);

        rig.pulse(1);
        CHECK(rig.session.skipped_count() == lon::session::kMaxFramesPerPulse);
        rig.pulse(4);
        CHECK(rig.session.skipped_count() == unknowns);
        CHECK_FALSE(rig.session.collection().holds(kProduct));
        CHECK(rig.session.status().phase == Phase::ready);
    }
}

TEST_CASE("session: hostile input") {
    SUBCASE("a frame over the limit") {
        Rig rig(standard());
        REQUIRE(rig.start());
        REQUIRE(rig.run_until(Phase::ready));
        const std::vector<std::byte> huge_length{std::byte{0x7f}, std::byte{0xff}, std::byte{0xff}, std::byte{0xff}};
        rig.server.push_raw(rig.server.server_handle(), huge_length);
        rig.pulse(2);
        CHECK(rig.session.status().phase == Phase::failed);
        CHECK(reason_has(rig, "bad frame"));
    }
    SUBCASE("Start's count is no cap: a real server puts another value there") {
        FakeBehaviour b = standard();
        b.announced_count = 2'000'000'000;
        Rig rig(std::move(b));
        lon::session::Config c = config_for(rig.server.behaviour(), LoginMethod::password);
        c.limits.max_instances = 5'000;
        REQUIRE(rig.session.start(std::move(c), rig.now));
        CHECK(rig.run_until(Phase::ready));
        CHECK(rig.session.collection().instance_count() == rig.server.behaviour().collection.size());
    }
    SUBCASE("StartInstances announcing more archetypes than the cap") {
        Rig rig(standard());
        lon::session::Config c = config_for(rig.server.behaviour(), LoginMethod::password);
        c.limits.max_archetypes = 10;
        REQUIRE(rig.session.start(std::move(c), rig.now));
        CHECK_FALSE(rig.run_until(Phase::ready));
        CHECK(reason_has(rig, "archetypes, more than"));
    }
    SUBCASE("a sync that sends more than it announced") {
        FakeBehaviour b = standard();
        b.announced_count = 5;
        b.announced_archetypes = 1;
        Rig rig(std::move(b));
        lon::session::Config c = config_for(rig.server.behaviour(), LoginMethod::password);
        c.limits.max_instances = 1'000;
        REQUIRE(rig.session.start(std::move(c), rig.now));
        CHECK_FALSE(rig.run_until(Phase::ready));
        CHECK(reason_has(rig, "grew past 1000"));
        CHECK(rig.session.collection().instance_count() <= 1'000);
    }
    SUBCASE("a known message that does not decode") {
        Rig rig(standard());
        REQUIRE(rig.start());
        REQUIRE(rig.run_until(Phase::ready));
        lon::wire::Writer w;
        w.headers(lon::wire::Header{lon::msg::kClassSyncSendInstances, lon::msg::kVersionSyncSendInstances},
                  lon::msg::kCommandHeaderLevels);
        w.compact(1); // and then nothing: the rest of the fields are missing
        rig.server.push_message(rig.server.server_handle(), w.take());
        rig.pulse(2);
        CHECK(rig.session.status().phase == Phase::failed);
        CHECK(reason_has(rig, "undecodable sync part"));
    }
    SUBCASE("garbage as a stream") {
        Rig rig(standard());
        REQUIRE(rig.start());
        REQUIRE(rig.run_until(Phase::ready));
        std::vector<std::byte> junk = pseudo_random_bytes(kJunkBytes);
        junk[0] = std::byte{0x55}; // a length far over the frame limit
        rig.server.push_raw(rig.server.server_handle(), junk);
        rig.pulse(10);
        CHECK(rig.session.status().phase == Phase::failed);
        CHECK(reason_has(rig, "bad frame"));
        CHECK(rig.server.open_count() == 0);
    }
    SUBCASE("garbage inside valid frames") {
        Rig rig(standard());
        REQUIRE(rig.start());
        REQUIRE(rig.run_until(Phase::ready));
        const std::vector<std::byte> junk = pseudo_random_bytes(kJunkFrames * kJunkFrameBytes);
        for (std::size_t i = 0; i < kJunkFrames; ++i) {
            const auto first = junk.begin() + static_cast<std::ptrdiff_t>(i * kJunkFrameBytes);
            rig.server.push_message(rig.server.server_handle(),
                                    std::vector<std::byte>(first, first + static_cast<std::ptrdiff_t>(kJunkFrameBytes)));
        }
        rig.pulse(10);
        // Each frame is skipped as an unknown class or ends the session as undecodable; nothing else may happen.
        const Phase phase = rig.session.status().phase;
        CHECK((phase == Phase::ready || phase == Phase::failed));
    }
    SUBCASE("a caller that never drains the events") {
        Rig rig(standard());
        REQUIRE(rig.start());
        REQUIRE(rig.run_until(Phase::ready));
        for (std::size_t i = 0; i <= lon::session::kMaxPendingEvents; ++i) {
            lon::msg::SyncStartDelivery d;
            d.delivery_id = static_cast<std::int32_t>(i) + 1;
            d.instances.push_back(InstanceId{kFirstArchetype, 1, static_cast<std::int32_t>(i) + 1});
            const std::optional<std::vector<std::byte>> object = lon::msg::encode(d);
            REQUIRE(object);
            rig.server.push_message(rig.server.server_handle(), *object);
        }
        rig.pulse(10);
        CHECK(rig.session.status().phase == Phase::failed);
        CHECK(reason_has(rig, "too many events"));
    }
}

TEST_CASE("session: started again after it ended") {
    FakeBehaviour b = standard();
    b.password = "something-else";
    Rig rig(std::move(b));
    REQUIRE(rig.start());
    CHECK_FALSE(rig.run_until(Phase::ready));
    CHECK(rig.session.status().phase == Phase::failed);
    rig.drain();

    rig.server.behaviour().password = "example-password";
    REQUIRE(rig.start());
    CHECK_FALSE(rig.start()); // already running
    REQUIRE(rig.run_until(Phase::ready));
    CHECK(rig.session.status().reason.empty());
    CHECK(rig.session.collection().instance_count() == rig.server.behaviour().collection.size());
    const std::vector<Event> events = rig.drain();
    CHECK(has_event(events, EventKind::logged_in));
    CHECK_FALSE(has_event(events, EventKind::failed));
}

TEST_CASE("session: start() drops the events of an earlier run") {
    FakeBehaviour b = standard();
    b.password = "something-else";
    Rig rig(std::move(b));
    REQUIRE(rig.start());
    CHECK_FALSE(rig.run_until(Phase::ready));
    REQUIRE(rig.session.status().phase == Phase::failed);
    // Not drained: the failed run's events are still queued.

    rig.server.behaviour().password = kClientPassword;
    REQUIRE(rig.start());
    REQUIRE(rig.run_until(Phase::ready));
    const std::vector<Event> events = rig.drain();
    REQUIRE(events.size() == 2);
    CHECK(events[0].kind == EventKind::logged_in);
    CHECK(events[1].kind == EventKind::sync_finished);
}

TEST_CASE("session: close() clears the failure reason") {
    SUBCASE("a failed session") {
        FakeBehaviour b = standard();
        b.password = "something-else";
        Rig rig(std::move(b));
        REQUIRE(rig.start());
        CHECK_FALSE(rig.run_until(Phase::ready));
        REQUIRE(rig.session.status().phase == Phase::failed);
        REQUIRE_FALSE(rig.session.status().reason.empty());
        rig.session.close();
        CHECK(rig.session.status().phase == Phase::idle);
        CHECK(rig.session.status().reason.empty());
    }
    SUBCASE("a running session") {
        Rig rig(standard());
        REQUIRE(rig.start());
        REQUIRE(rig.run_until(Phase::ready));
        rig.session.close();
        CHECK(rig.session.status().phase == Phase::idle);
        CHECK(rig.session.status().reason.empty());
        CHECK(rig.server.open_count() == 0);
    }
}

TEST_CASE("session: loopback hosts") {
    CHECK(lon::session::is_loopback_host("127.0.0.1"));
    CHECK(lon::session::is_loopback_host("127.1.2.3"));
    CHECK(lon::session::is_loopback_host("127.255.255.255"));
    CHECK(lon::session::is_loopback_host("localhost"));
    CHECK(lon::session::is_loopback_host("LocalHost"));
    CHECK_FALSE(lon::session::is_loopback_host(""));
    CHECK_FALSE(lon::session::is_loopback_host("128.0.0.1"));
    CHECK_FALSE(lon::session::is_loopback_host("10.127.0.1"));
    CHECK_FALSE(lon::session::is_loopback_host("127.0.0"));
    CHECK_FALSE(lon::session::is_loopback_host("127.0.0.1."));
    CHECK_FALSE(lon::session::is_loopback_host("127..0.1"));
    CHECK_FALSE(lon::session::is_loopback_host("127.0.0.256"));
    CHECK_FALSE(lon::session::is_loopback_host("127.0.0.1000"));
    CHECK_FALSE(lon::session::is_loopback_host("1270.0.0.1"));
    CHECK_FALSE(lon::session::is_loopback_host("127.0.0.1:15782"));
    CHECK_FALSE(lon::session::is_loopback_host("localhost.example"));
    CHECK_FALSE(lon::session::is_loopback_host("::1")); // only the two forms the option names
}

namespace {

constexpr const char* kRelayGatewayHost = "gateway.example";
constexpr std::uint16_t kRelayGatewayPort = 15800;
constexpr std::int32_t kRelayReplyPort = 15782;

// A server behind a relay: the gateway answers "127.0.0.1":15782, and only the gateway endpoint listens.
FakeBehaviour relayed() {
    FakeBehaviour b = standard();
    b.gateway_host = kRelayGatewayHost;
    b.gateway_port = kRelayGatewayPort;
    b.server_host = "127.0.0.1";
    b.server_port = kRelayReplyPort;
    b.relay = true;
    return b;
}

} // namespace

TEST_CASE("session: a loopback gateway reply with the relay option on") {
    Rig rig(relayed());
    lon::session::Config c = config_for(rig.server.behaviour(), LoginMethod::password);
    c.loopback_reply_means_gateway = true;
    REQUIRE(rig.session.start(std::move(c), rig.now));
    REQUIRE(rig.run_until(Phase::ready));
    REQUIRE(rig.server.opens.size() == 2);
    CHECK(rig.server.opens[0] == std::pair<std::string, std::uint16_t>{kRelayGatewayHost, kRelayGatewayPort});
    CHECK(rig.server.opens[1] == std::pair<std::string, std::uint16_t>{kRelayGatewayHost, kRelayGatewayPort});
    CHECK(rig.server.gateway_handle() != rig.server.server_handle());
    CHECK(rig.server.closed_by_client(rig.server.gateway_handle()));
    CHECK(rig.server.login_password);
    CHECK(rig.session.collection().instance_count() == rig.server.behaviour().collection.size());
}

TEST_CASE("session: a loopback gateway reply with the relay option off") {
    Rig rig(relayed());
    REQUIRE(rig.start()); // the option is off by default
    CHECK_FALSE(rig.run_until(Phase::ready));
    CHECK(reason_has(rig, "could not connect to the card game server"));
    REQUIRE(rig.server.opens.size() == 2);
    CHECK(rig.server.opens[1] == std::pair<std::string, std::uint16_t>{"127.0.0.1", 15782});
}

TEST_CASE("session: the relay option leaves a non-loopback reply alone") {
    FakeBehaviour b = standard();
    b.server_host = "server.example";
    Rig rig(std::move(b));
    lon::session::Config c = config_for(rig.server.behaviour(), LoginMethod::password);
    c.loopback_reply_means_gateway = true;
    REQUIRE(rig.session.start(std::move(c), rig.now));
    REQUIRE(rig.run_until(Phase::ready));
    REQUIRE(rig.server.opens.size() == 2);
    CHECK(rig.server.opens[1] == std::pair<std::string, std::uint16_t>{"server.example", 15783});
}

namespace {

using lon::session::TraceDirection;
using lon::session::TraceEntry;

// A made-up session ID and user name of the lengths the real client sent, so the message lengths can be compared
// with the real trace (gateway request 60, login 100, ping 16, update 21).
constexpr const char* kLongSessionId = "0123456789abcdef0123456789abcdef";
constexpr const char* kEightLetterName = "exampleu";
constexpr std::uint32_t kRealGatewayRequestLength = 60;
constexpr std::uint32_t kRealLoginLength = 100;
constexpr std::uint32_t kRealPingUpLength = 16;
constexpr std::uint32_t kRealPingDownLength = 4;
constexpr std::uint32_t kRealUpdateLength = 21;

FakeBehaviour real_server() {
    FakeBehaviour b = standard();
    b.real_order = true;
    b.session_id = kLongSessionId;
    b.username = kEightLetterName;
    return b;
}

lon::session::Config real_config(const FakeBehaviour& b) {
    lon::session::Config c = config_for(b, LoginMethod::session_id);
    c.secret = kLongSessionId;
    c.username = kEightLetterName;
    c.login_client = lon::session::kLoginClientEverQuest;
    return c;
}

struct Expected {
    TraceDirection direction;
    std::int32_t class_id;
};

} // namespace

TEST_CASE("session: the real server's order") {
    Rig rig(real_server());
    REQUIRE(rig.session.start(real_config(rig.server.behaviour()), rig.now));
    const Millis started = rig.now;
    REQUIRE(rig.run_until(Phase::ready));
    // The server starts the sync only after the first ping: with a ping 10 s after the login this would take 10 s.
    CHECK(rig.now - started < lon::session::kPingIntervalMs);
    CHECK(rig.server.pings == 1);
    // One Update for Start, StartInstances and every part, although the server did not wait for them.
    CHECK(rig.server.updates == rig.server.behaviour().sync_parts + 2);
    CHECK(rig.session.collection().instance_count() == rig.server.behaviour().collection.size());
    CHECK(rig.session.collection().mod_id() == rig.server.behaviour().mod_id);
    CHECK(rig.session.collection().tradable(rig.server.behaviour().collection.front()) == std::optional<bool>(false));
    CHECK(rig.session.skipped_count() == 0);

    const lon::session::Status st = rig.session.status();
    REQUIRE(st.logged_in_at);
    CHECK(*st.logged_in_at > started);
    CHECK(st.pings_sent == 1);
    CHECK(st.pings_received == 1);

    // What the login carried.
    REQUIRE(rig.server.login_session_id);
    CHECK(rig.server.login_session_id->login_client == lon::session::kLoginClientEverQuest);
    REQUIRE(rig.server.login_session_id->unknown_2.size() == 3);
    REQUIRE(rig.server.gateway_request);
    CHECK(rig.server.gateway_request->username == kEightLetterName);
    CHECK(rig.server.gateway_request->error_type == lon::session::kGatewayRequestErrorType);

    // Then a ping every 10 s.
    rig.pulse(25, kSlowStep);
    CHECK(rig.server.pings == 3);
    CHECK(rig.session.status().pings_received == 3);
}

TEST_CASE("session: the login map carries the card data values the caller gives") {
    Rig rig(standard());
    lon::session::Config c = config_for(rig.server.behaviour(), LoginMethod::session_id);
    c.card_index_value = 3;
    c.action_index_value = 9;
    c.parent_session_id = true;
    REQUIRE(rig.session.start(std::move(c), rig.now));
    REQUIRE(rig.run_until(Phase::ready));
    REQUIRE(rig.server.login_session_id);
    const std::vector<lon::msg::IntPair>& pairs = rig.server.login_session_id->unknown_2;
    REQUIRE(pairs.size() == 3);
    CHECK(pairs[1] == lon::msg::IntPair{lon::session::kLoginPairCardIndexKey, 3});
    CHECK(pairs[2] == lon::msg::IntPair{lon::session::kLoginPairActionIndexKey, 9});
    CHECK(rig.server.login_session_id->is_parent_session_id);
}

TEST_CASE("session: the trace ring") {
    SUBCASE("order and lengths as the server's patch counts them") {
        FakeBehaviour b = real_server();
        b.sync_parts = 1;
        Rig rig(std::move(b));
        REQUIRE(rig.session.start(real_config(rig.server.behaviour()), rig.now));
        CHECK(rig.session.trace().empty());
        REQUIRE(rig.run_until(Phase::ready));

        const Expected expected[] = {
            {TraceDirection::up, lon::msg::kClassGatewayConnectionServer},
            {TraceDirection::down, lon::msg::kClassGatewayConnectionServer},
            {TraceDirection::up, lon::msg::kClassLoginSessionId},
            {TraceDirection::down, lon::msg::kClassLoginResults},
            {TraceDirection::up, lon::msg::kClassPing},
            {TraceDirection::down, lon::msg::kClassSyncStart},
            {TraceDirection::up, lon::msg::kClassSyncUpdate},
            {TraceDirection::down, lon::msg::kClassPing},
            {TraceDirection::down, lon::msg::kClassSyncStartInstances},
            {TraceDirection::up, lon::msg::kClassSyncUpdate},
            {TraceDirection::down, lon::msg::kClassSyncSendInstances},
            {TraceDirection::up, lon::msg::kClassSyncUpdate},
            {TraceDirection::down, lon::msg::kClassSyncComplete},
        };
        const auto& trace = rig.session.trace();
        REQUIRE(trace.size() == std::size(expected));
        CHECK(rig.session.trace_total() == std::size(expected));
        Millis last = 0;
        for (std::size_t i = 0; i < trace.size(); ++i) {
            CAPTURE(i);
            CHECK(trace[i].direction == expected[i].direction);
            CHECK(trace[i].class_id == expected[i].class_id);
            CHECK(trace[i].at_ms >= last);
            last = trace[i].at_ms;
        }
        CHECK(trace[0].length == kRealGatewayRequestLength);
        CHECK(trace[2].length == kRealLoginLength);
        CHECK(trace[2].version == lon::msg::kVersionLoginSessionId);
        CHECK(trace[4].length == kRealPingUpLength);
        CHECK(trace[6].length == kRealUpdateLength);
        CHECK(trace[7].length == kRealPingDownLength);
        CHECK(trace.back().at_ms < lon::session::kPingIntervalMs);
    }
    SUBCASE("bounded, oldest dropped") {
        Rig rig(standard());
        REQUIRE(rig.start());
        REQUIRE(rig.run_until(Phase::ready));
        const std::uint64_t before = rig.session.trace_total();
        const std::size_t extra = 2 * lon::session::kTraceCapacity;
        const std::vector<std::byte> unknown = frame_of(FakeServer::unknown_message());
        std::vector<std::byte> burst;
        for (std::size_t i = 0; i < extra; ++i) burst.insert(burst.end(), unknown.begin(), unknown.end());
        rig.server.push_raw(rig.server.server_handle(), burst);
        rig.pulse(4);
        const auto& trace = rig.session.trace();
        CHECK(trace.size() == lon::session::kTraceCapacity);
        CHECK(rig.session.trace_total() == before + extra);
        CHECK(trace.front().class_id == lon::test::kUnknownClassId);
        CHECK(trace.back().direction == TraceDirection::down);
        CHECK(trace.back().class_id == lon::test::kUnknownClassId);
        CHECK(trace.back().length == unknown.size() - lon::wire::kFrameLengthBytes);
    }
    SUBCASE("cleared by start()") {
        Rig rig(standard());
        REQUIRE(rig.start());
        REQUIRE(rig.run_until(Phase::ready));
        CHECK_FALSE(rig.session.trace().empty());
        rig.session.close();
        REQUIRE(rig.start());
        CHECK(rig.session.trace().empty());
        CHECK(rig.session.trace_total() == 0);
        CHECK_FALSE(rig.session.status().logged_in_at);
        CHECK(rig.session.status().pings_sent == 0);
    }
}
