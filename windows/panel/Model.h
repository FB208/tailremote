#pragma once
#include "HttpClient.h"
#include "I18n.h"
#include "SettingsStore.h"
#include "Tailnet.h"
#include <windows.h>
#include "Json.h"
#include <cstdint>
#include <string>
#include <vector>
#include <optional>
#include <memory>

namespace panel {
struct Peer {
    std::wstring name, dns, url;
    std::optional<int> latencyMs;
    std::string networkPath;
    std::string deviceType = "laptop";
    bool viewing = false;
    std::string id;
    bool available = true;
    bool canWake = false;
    std::string mac;
    std::string lastSeen;
    bool operator==(const Peer &) const = default;
};
struct DirectAddress {
    std::wstring label, url, shareUrl, qrUrl;
};
struct Snapshot {
    std::wstring name, networkError, url;
    int displays = 0, connections = 0;
    bool reachable = false, login = false, remoteUnlock = false, writeFailed = false;
    bool directEnabled = false;
    int directPort = 7444;
    std::wstring directError;
    std::vector<DirectAddress> directAddresses;
    std::string language = tv::i18n::detectSystemLanguage();
    std::string deviceType = tv::deviceType();
    std::string skippedUpdateVersion;
    std::string updateChannel = "atomgit";
    std::string updateState = "idle";
    std::string updateCurrent, updateAvailable, updateNotes;
    double updateProgress = 0.0;
    std::vector<std::string> controllingPeerIds;
};
inline uint16_t apiPort() {
    static const uint16_t cached = []() -> uint16_t {
        wchar_t buf[16]{};
        DWORD n = GetEnvironmentVariableW(L"TAILREMOTE_PANEL_PORT", buf, ARRAYSIZE(buf));
        if (n > 0 && n < ARRAYSIZE(buf)) {
            wchar_t *end = nullptr;
            unsigned long v = wcstoul(buf, &end, 10);
            if (end && *end == L'\0' && v >= 1024 && v <= 65535)
                return static_cast<uint16_t>(v);
        }
        return 17581;
    }();
    return cached;
}
inline bool isIsolated() {
    return apiPort() != 17581;
}
inline std::wstring originHeader() {
    std::wstring hdr = L"Origin: http://127.0.0.1:" + std::to_wstring(apiPort()) + L"\r\n";
    if (const std::string localKey = tv::settings::readLocalKey(); !localKey.empty()) {
        hdr += tv::settings::kLocalKeyHeaderW;
        hdr += L": ";
        hdr += tv::i18n::toWide(localKey);
        hdr += L"\r\n";
    }
    return hdr;
}
inline std::wstring jsonHeaders() {
    return originHeader() + L"Content-Type: application/json\r\n";
}
inline bool serviceInstalled() {
    if (isIsolated())
        return false;
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm)
        return false;
    SC_HANDLE svc = OpenServiceW(scm, L"TailRemote", SERVICE_QUERY_STATUS);
    bool ok = false;
    if (svc) {
        SERVICE_STATUS_PROCESS ssp{};
        DWORD needed = 0;
        ok = QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp),
                                  &needed) != FALSE;
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
    return ok;
}
inline std::wstring wide(const std::string &str) {
    return tv::i18n::toWide(str);
}
inline tv::JsonDoc request(const tv::http::Connection &connection, const wchar_t *path,
                           std::string body = {}, std::string *errOut = nullptr) {
    auto fail = [&](const char *msg) -> tv::JsonDoc {
        if (errOut) *errOut = msg;
        return {};
    };
    const std::wstring headers = jsonHeaders();
    tv::http::RequestOptions opts;
    opts.method = body.empty() ? L"GET" : L"POST";
    opts.path = path;
    opts.headers = headers.c_str();
    opts.body = body;
    opts.maxBytes = 2 * 1024 * 1024;
    auto resp = connection.send(opts);
    if (!resp.transportOk) return fail("host unavailable");
    if (resp.status != 200) return fail("host request failed");
    if (resp.truncated) return fail("invalid response");
    auto doc = tv::JsonDoc::parse(resp.body);
    if (!doc) return fail("invalid response");
    return doc;
}
inline Snapshot fetch(std::optional<bool> setting) {
    Snapshot s;
    s.writeFailed = setting.has_value();
    s.remoteUnlock = serviceInstalled();
    auto conn = tv::http::connectDirect(L"127.0.0.1", apiPort(), 2000, 2000, 2000, 4000);
    if (!conn)
        return s;
    if (setting) {
        auto body = tv::MutJsonDoc::object();
        body.root().set("launchAtLogin", *setting);
        if (request(conn, L"/api/settings", body.dump()))
            s.writeFailed = false;
    }
    auto statusDoc = request(conn, L"/api/status");
    if (!statusDoc)
        return s;
    auto status = statusDoc.root();
    s.skippedUpdateVersion = status.str("skippedUpdateVersion");
    s.updateChannel = (status.str("updateChannel") == "github") ? "github" : "atomgit";
    s.name = wide(status.str("name"));
    if (auto dt = status.str("deviceType"); !dt.empty()) s.deviceType = std::move(dt);
    s.url = wide(status.str("url"));
    s.networkError = wide(status.str("networkError"));
    s.displays = int(status["displays"].size());
    s.connections = status.i32("connections", 0);
    status["sessions"].forEachArray([&](tv::JsonVal sess) {
        if (!sess.isObject()) return;
        auto pid = sess.str("peerId");
        if (!pid.empty()) s.controllingPeerIds.push_back(std::move(pid));
    });
    s.login = status.boolean("launchAtLogin", false);
    s.remoteUnlock = status.boolean("remoteUnlock", s.remoteUnlock);
    if (auto d = status["direct"]; d.isObject()) {
        s.directEnabled = d.boolean("enabled", false);
        s.directPort = d.i32("port", 7444);
        s.directError = wide(d.str("error"));
        d["addresses"].forEachArray([&](tv::JsonVal a) {
            if (!a.isObject()) return;
            s.directAddresses.push_back({
                wide(a.str("label")),
                wide(a.str("url")),
                wide(a.str("shareUrl")),
                wide(a.str("qrUrl")),
            });
        });
    }
    if (auto u = status["update"]; u.isObject()) {
        s.updateCurrent = u.str("current");
        s.updateState = u.str("state", "idle");
        s.updateAvailable = u.str("available");
        s.updateNotes = u.str("notes");
        s.updateProgress = u.num("progress", 0.0);
    }
    s.reachable = true;
    return s;
}
inline bool postSettings(const std::string &payload) {
    auto conn = tv::http::connectDirect(L"127.0.0.1", apiPort(), 2000, 2000, 2000, 4000);
    return conn && static_cast<bool>(request(conn, L"/api/settings", payload));
}
inline std::optional<std::wstring> updateDirect(const std::string &payload) {
    auto conn = tv::http::connectDirect(L"127.0.0.1", apiPort(), 2000, 2000, 2000, 4000);
    if (!conn) return L"Host unavailable";
    std::string err;
    if (!request(conn, L"/api/direct", payload, &err))
        return wide(err.empty() ? "host request failed" : err);
    return std::nullopt;
}
inline std::optional<tv::JsonDoc> fetchHostUpdateState() {
    auto conn = tv::http::connectDirect(L"127.0.0.1", apiPort(), 1500, 1500, 1500, 3000);
    if (!conn) return std::nullopt;
    auto doc = request(conn, L"/api/status");
    if (!doc) return std::nullopt;
    return doc;
}
inline std::optional<tv::JsonDoc> requestHostUpdateCheck(bool manual, bool &hostReachable) {
    hostReachable = false;
    auto conn = tv::http::connectDirect(L"127.0.0.1", apiPort(), 2000, 2000, 5000, 20000);
    if (!conn) return std::nullopt;
    auto body = tv::MutJsonDoc::object();
    body.root().set("manual", manual);
    std::string err;
    auto doc = request(conn, L"/api/update/check", body.dump(), &err);
    if (!doc) {
        if (err != "host unavailable") hostReachable = true;
        return std::nullopt;
    }
    hostReachable = true;
    return doc;
}
inline std::optional<tv::JsonDoc> startHostUpdateInstall(bool relaunchPanel, DWORD panelPid, bool &hostReachable) {
    hostReachable = false;
    auto conn = tv::http::connectDirect(L"127.0.0.1", apiPort(), 2000, 2000, 5000, 20000);
    if (!conn) return std::nullopt;
    auto body = tv::MutJsonDoc::object();
    body.root()
        .set("manual", true)
        .set("relaunchPanel", relaunchPanel)
        .set("panelPid", static_cast<uint64_t>(panelPid));
    std::string err;
    auto doc = request(conn, L"/api/update/install", body.dump(), &err);
    if (!doc) {
        if (err != "host unavailable") hostReachable = true;
        return std::nullopt;
    }
    hostReachable = true;
    return doc;
}
struct DiscoverResult {
    std::vector<Peer> peers;
    bool complete = true;
};
inline std::optional<DiscoverResult> discover(bool progressive = false, size_t seen = 0) {
    std::wstring path = progressive ? (L"/api/peers?progressive=1&seen=" + std::to_wstring(seen)) : L"/api/peers";
    const std::wstring headers = originHeader();
    tv::http::RequestOptions opts;
    opts.method = L"GET";
    opts.path = path.c_str();
    opts.headers = headers.c_str();
    opts.maxBytes = 2 * 1024 * 1024;
    opts.responseHeaderName = L"X-Discovery-Complete";
    auto resp = tv::http::requestDirect(L"127.0.0.1", apiPort(), opts, 2000, 2000, 2000, 30000);
    if (!resp.transportOk || resp.truncated || resp.status != 200)
        return {};
    bool complete = resp.responseHeader.empty() || resp.responseHeader != L"0";
    auto peersDoc = tv::JsonDoc::parse(resp.body);
    if (!peersDoc)
        return {};
    DiscoverResult out;
    out.complete = complete;
    peersDoc.root().forEachArray([&](tv::JsonVal p) {
        auto dns = wide(p.str("dns"));
        auto idStr = p.str("id");
        if (dns.empty() && idStr.empty())
            return;
        if (!dns.empty() &&
            dns.find_first_not_of(L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-.") !=
                dns.npos)
            return;
        std::optional<int> latencyMs;
        if (auto lat = p["latencyMs"]; lat.isInt()) latencyMs = lat.i32();
        auto urlStr = p.str("url");
        std::wstring url = urlStr.empty() ? (dns.empty() ? std::wstring() : (L"https://" + dns + L":7443")) : wide(urlStr);
        std::string dtype = p.str("deviceType", "laptop") == "desktop" ? "desktop" : "laptop";
        bool viewing = p.boolean("viewing", false);
        bool available = p.boolean("available", true);
        bool canWake = p.boolean("canWake", false);
        std::string mac = p.str("mac");
        std::string lastSeen = p.str("lastSeen");
        out.peers.push_back({wide(p.str("name", p.str("dns"))), dns, std::move(url), latencyMs, p.str("networkPath"),
                             std::move(dtype), viewing, std::move(idStr), available, canWake, std::move(mac), std::move(lastSeen)});
    });
    return out;
}
struct WakeCallResult {
    bool ok = false;
    std::string via;
    std::string error;
};
inline WakeCallResult wakePeer(const std::string &peerKey) {
    WakeCallResult res;
    auto bodyDoc = tv::MutJsonDoc::object();
    bodyDoc.root().set("peer", peerKey);
    std::string body = bodyDoc.dump();
    const std::wstring headers = jsonHeaders();
    tv::http::RequestOptions opts;
    opts.method = L"POST";
    opts.path = L"/api/wake";
    opts.headers = headers.c_str();
    opts.body = body;
    opts.maxBytes = 32768;
    auto resp = tv::http::requestDirect(L"127.0.0.1", apiPort(), opts, 2000, 2000, 3000, 12000);
    if (!resp.transportOk) {
        res.error = "TailRemote host did not respond.";
        return res;
    }
    auto doc = tv::JsonDoc::parse(resp.body);
    if (resp.status == 200 && doc.isObject() && doc.root().boolean("ok", false)) {
        res.ok = true;
        res.via = doc.root().str("via");
        return res;
    }
    res.error = doc.isObject() ? doc.root().str("error") : "";
    if (res.error.empty()) res.error = "Could not send Wake-on-LAN packet.";
    return res;
}
} // namespace panel
