#include "HostInternal.h"
#include "HttpClient.h"
#include "SettingsStore.h"
#include <cstdio>
#include <cstdlib>
#include <future>

using namespace tv;
using namespace tv::host_detail;
namespace {
uint16_t fixturePort = 0;
http::ClientResponse fixture(const wchar_t* path) {
    http::RequestOptions opts;
    opts.path = path;
    return http::requestDirect(L"127.0.0.1", fixturePort, opts);
}
TailnetPeer node() {
    TailnetPeer out;
    out.id = "peer-discovery-fixture";
    out.dns = "localhost";
    out.os = "windows";
    return out;
}
http::ClientResponse request(int port, const std::string& key, const wchar_t* path,
                             bool wake = false) {
    http::RequestOptions opts;
    opts.path = path;
    opts.method = wake ? L"POST" : L"GET";
    opts.body = wake ? R"({"peer":"peer-discovery-target"})" : "";
    auto headers = L"X-TailRemote-Local: " + std::wstring(key.begin(), key.end()) +
                   L"\r\nOrigin: http://127.0.0.1:" + std::to_wstring(port) + L"\r\n";
    opts.headers = headers.c_str();
    return http::requestDirect(L"127.0.0.1", static_cast<uint16_t>(port), opts);
}
}
namespace tv {
TailnetResult fixtureReadTailnet() {
    TailnetResult out;
    auto peer = node();
    auto path = fixture(L"/fixture/path").body;
    if (path == "relay:nyc") {
        peer.id = "peer-discovery-renamed";
        peer.active = true;
        peer.relay = "nyc";
    } else if (path == "direct") {
        peer.curAddr = "127.0.0.1:12345";
    }
    out.net.peers.push_back(peer);
    return out;
}
}
int main(int argc, char** argv) {
    if (argc != 2) return 2;
    fixturePort = static_cast<uint16_t>(std::atoi(argv[1]));
    HostState state;
    state.test = true;
    state.localKey = settings::generateLocalKey();
    state.net.authority = "fixture.ts.net:7443";
    state.net.peers = {node()};
    http::Server server;
    state.port = server.bind_to_any_port("127.0.0.1");
    if (state.port <= 0) return 1;
    state.localHost = "127.0.0.1:" + std::to_string(state.port);
    state.local = [&](const Req& req) {
        return req.get_header_value("Host") == state.localHost &&
               req.get_header_value("X-TailRemote-Local") == state.localKey;
    };
    registerTailnetAuth(server, state);
    registerPeersRoute(server, state);
    registerCommonRoutes(server, false, state);
    std::thread worker([&] { server.listen_after_bind(); });
    int failures = 0;
    auto check = [&](bool ok, const char* label) {
        if (!ok) { std::fprintf(stderr, "FAIL: %s\n", label); ++failures; }
    };
    auto target = node();
    target.id = "peer-discovery-target";
    target.name = "Wake target";
    target.dns = "sleeping.invalid";
    target.lan = {{"", "02:11:22:33:44:55", "192.0.2.10", "192.0.2.255", "192.0.2.0/24"}};
    wol::cacheOnlinePeers({target});
    auto cold = request(state.port, state.localKey, L"/api/peers");
    check(cold.status == 200 && cold.body.find(R"("available":true)") == std::string::npos,
          "initial sweep has no usable relay");
    bool sawLegacyTargetWithoutDeviceId = false;
    JsonDoc::parse(cold.body).root().forEachArray([&](JsonVal item) {
        if (item.str("id") == "peer-discovery-target" && !item.contains("deviceId")) {
            sawLegacyTargetWithoutDeviceId = true;
        }
    });
    check(sawLegacyTargetWithoutDeviceId, "legacy peer without deviceId omits field");
    check(fixture(L"/fixture/hold").status == 200, "hold fresh device probe");
    request(state.port, state.localKey, L"/api/peers?refresh=1");
    check(fixture(L"/fixture/entered").status == 200, "background probe started");
    auto wake = std::async(std::launch::async, [&] {
        return request(state.port, state.localKey, L"/api/wake", true);
    });
    check(wake.wait_for(std::chrono::milliseconds(100)) == std::future_status::timeout,
          "wake waits for the pending sweep");
    check(fixture(L"/fixture/release").status == 200, "release fresh device probe");
    auto result = wake.get();
    check(result.status == 200 && result.body.find(R"("relayed":true)") != std::string::npos,
          "wake selects the newly discovered relay");
    auto peers = request(state.port, state.localKey, L"/api/peers");
    check(peers.body.find(R"("networkPath":"direct")") != std::string::npos,
          "completed sweep publishes the post-probe direct path");
    bool sawProbedFixtureDeviceId = false;
    JsonDoc::parse(peers.body).root().forEachArray([&](JsonVal item) {
        if (item.str("id") == "peer-discovery-fixture" &&
            item.str("deviceId") == "0123456789abcdef0123456789abcdef") {
            sawProbedFixtureDeviceId = true;
        }
    });
    check(sawProbedFixtureDeviceId, "completed sweep publishes probed peer deviceId");
    check(fixture(L"/fixture/count").body == "2", "wake shares the background sweep");
    auto forcedWake = request(state.port, state.localKey, L"/api/wake", true);
    check(forcedWake.status == 200, "wake starts a fresh sweep from a warm cache");
    check(fixture(L"/fixture/count").body == "3", "warm-cache wake completes a new probe");
    peers = request(state.port, state.localKey, L"/api/peers");
    check(peers.body.find(R"("networkPath":"relay:nyc")") != std::string::npos,
          "completed sweep publishes the post-probe relay path");
    server.stop();
    worker.join();
    settings::update([](MutJsonVal root) {
        auto map = root.ensureObj("wolPeers");
        map.erase("peer-discovery-target");
        map.erase("peer-discovery-fixture");
    });
    if (!failures) std::puts("test_peer_discovery: PASS");
    return failures ? 1 : 0;
}
