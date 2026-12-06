// SPDX-License-Identifier: GPL-3.0-or-later
#include "client.h"
#include "audio.h"
#include "media_policy.h"
#include <condition_variable>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <deque>
#include <fstream>
#include <glib/gstdio.h>
#include <gst/app/gstappsink.h>
#include <gst/app/gstappsrc.h>
#include <gst/video/video.h>
#include <ixwebsocket/IXHttpClient.h>
#include <ixwebsocket/IXNetSystem.h>
#include <ixwebsocket/IXWebSocket.h>
#include <map>
#include <mutex>
#include <thread>
#ifndef _WIN32
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif
using J = nlohmann::json;
namespace {
using Clock = std::chrono::steady_clock;
struct Options {
    bool enabled = false, test = false, insecure = false;
    std::string config, server, instanceFile, instance, name;
    std::string testPeer = "127.0.0.1", testDevice = "02:00:00:00:00:01";
    J credentials;
} opt;
fleetpost::AudioStream audioStream;
std::atomic<bool> running{false}, active{false}, online{false}, connected{false}, forwarding{false},
    screenshotDemand{false}, dirty{true};
std::atomic<unsigned long> epoch{1}, connectionRevision{0}, captured{0}, dropped{0}, encoded{0},
    encodeAttempts{0}, encodeFailures{0}, sent{0};
std::mutex stateMutex, frameMutex, queueMutex;
J settings;
int nativeWidth = 0, nativeHeight = 0;
std::string generation, phoneName, phoneModel, airplayID, peerIP, sourceSession, rawCaps, encoderError;
GstSample *latest = nullptr;
unsigned long sampleEpoch = 0, sampleConnection = 0, sampleSequence = 0;
Clock::time_point sampleArrived{};
struct Frame {
    std::string bytes, generation;
    int width = 0, height = 0;
    unsigned long epoch = 0;
    int64_t timestamp = 0;
    Clock::time_point capturedAt{}, encodedAt{};
    double encodeMs = 0;
    bool hasFingerprint = false;
    fleetpost::Fingerprint fingerprint{};
};
Frame pending;
struct Request {
    J value;
    Clock::time_point at;
    size_t bytes;
};
std::deque<Request> requests;
size_t requestBytes = 0;
std::thread networkThread, encoderThread;
ix::WebSocket mediaSocket;
struct Wake {
    std::mutex mutex;
    std::condition_variable cv;
    unsigned long revision = 0;
    unsigned long observe() { std::lock_guard<std::mutex> l(mutex); return revision; }
    void signal() { { std::lock_guard<std::mutex> l(mutex); ++revision; } cv.notify_all(); }
    void wait(unsigned long seen, double seconds = 60) {
        std::unique_lock<std::mutex> l(mutex);
        cv.wait_for(l, std::chrono::duration<double>(seconds), [&] { return revision != seen || !running; });
    }
} work;
std::atomic<bool> encoderPermitted{false};
std::atomic<double> transportSlowdown{1}, targetFPS{15}, lastEncodeMs{0}, lastFrameAgeMs{0};
std::atomic<unsigned long> minorFramesSkipped{0};
fleetpost::Activity activity; // stateMutex
fleetpost::Fingerprint lastSentFingerprint{}; // frameMutex
bool haveSentFingerprint = false;
unsigned long fingerprintEpoch = 0;
std::string fingerprintGeneration;
Clock::time_point lastVideoSent{};
double monotonicSeconds() {
    return std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
}
void burstFor(double seconds) {
    { std::lock_guard<std::mutex> l(stateMutex); activity.burstFor(monotonicSeconds(), seconds); }
    work.signal();
}
std::atomic<bool> needHello{false}, blocked{false};
std::atomic<int> httpError{0};
std::atomic<int64_t> lastReceived{0};
std::string randomID() {
    gchar *value = g_uuid_string_random();
    std::string out(value);
    g_free(value);
    return out;
}
int64_t millis() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}
void log(const char *message) {
    fprintf(stderr, "FleetPost: %s\n", message);
}
J readJSON(const std::string &path) {
    std::ifstream input(path);
    if (!input)
        return J::object();
    J value;
    input >> value;
    return value;
}
void privateJSON(const std::string &path, const J &value) {
    const auto temp = path + ".tmp-" + randomID();
    FILE *out = g_fopen(temp.c_str(), "wb");
    if (!out)
        throw std::runtime_error("Cannot write provider state");
    g_chmod(temp.c_str(), 0600);
    const auto data = value.dump();
    bool ok = fwrite(data.data(), 1, data.size(), out) == data.size();
    ok = fclose(out) == 0 && ok;
    if (!ok || g_rename(temp.c_str(), path.c_str())) {
        g_remove(temp.c_str());
        throw std::runtime_error("Cannot save provider state");
    }
}
J snapshot();
// Include only reusable media operations, not the former provider orchestration.
#include "media.inc"
J snapshot() {
    std::lock_guard<std::mutex> lock(stateMutex);
    J out = settings;
    out["nativeWidthPortrait"] = std::min(nativeWidth, nativeHeight);
    out["nativeHeightPortrait"] = std::max(nativeWidth, nativeHeight);
    out["videoEnabled"] = bool(forwarding);
    out["audioEnabled"] = audioStream.enabled() ? 1 : 0;
    out["source"] = "UxPlay";
    auto audio = audioStream.configuration();
    out["supportedAudioEncodings"] = audio["supportedAudioEncodings"];
    out["audioEncoding"] = audio["encoding"];
    return out;
}
J information() {
    std::lock_guard<std::mutex> lock(stateMutex);
    return {{"name", phoneName},
            {"deviceType", phoneModel},
            {"nativeWidthPortrait", std::min(nativeWidth, nativeHeight)},
            {"nativeHeightPortrait", std::max(nativeWidth, nativeHeight)}};
}
J status() {
    std::lock_guard<std::mutex> lock(stateMutex);
    return {{"providerStatus", "Connected"},
            {"providerHostname", g_get_host_name()},
            {"videoSource", "UxPlay"},
            {"videoAvailable", bool(connected)},
            {"audioAvailable", audioStream.available.load()},
            {"interfaceOrientation", nativeWidth > nativeHeight ? "LandscapeLeft" : "Portrait"}};
}
J capabilities() {
    return {
        {"capabilities",
         {{"video", true}, {"audio", audioStream.available.load()}, {"input", false}, {"nativeIOS", false}}}};
}
std::string currentGeneration() {
    std::lock_guard<std::mutex> lock(stateMutex);
    return generation;
}
J reply(const J &r, const J &value = nullptr, const std::string &error = "") {
    const auto action = r.value("action", "");
    std::string kind = action == "ping" ? "pong" : action.rfind("get", 0) == 0 ? action.substr(3) : "ack";
    J out = {{"type", error.empty() ? kind : "error"},
             {"status", error.empty() ? "ok" : "error"},
             {"value", value}};
    for (auto key : {"cf", "tag", "events"})
        if (r.contains(key))
            out[key] = r[key];
    if (!error.empty())
        out["error"] = error;
    return out;
}
bool send(const J &value, const std::string &binary = "") {
    if (!online)
        return false;
    if (mediaSocket.bufferedAmount() > 2 * 1024 * 1024) {
        online = false;
        mediaSocket.close();
        return false;
    }
    if (!mediaSocket.sendText(value.dump()).success) {
        online = false;
        return false;
    }
    if (!binary.empty() && !mediaSocket.sendBinary(binary).success) {
        online = false;
        return false;
    }
    return true;
}
void invalidate(bool retain) {
    std::lock_guard<std::mutex> lock(frameMutex);
    ++epoch;
    pending = Frame();
    if (!retain && latest) {
        gst_sample_unref(latest);
        latest = nullptr;
    }
    if (retain)
        sampleEpoch = epoch;
    haveSentFingerprint = false;
    work.signal();
}
std::string authenticate(bool invalidateCache) {
    // All workers on this installation share an HTTP login, avoiding a login burst
    // when many phones connect. This file is private and is not the download config.
    const auto path = opt.instanceFile + ".session";
#ifndef _WIN32
    int lockfd = open((path + ".lock").c_str(), O_CREAT | O_RDWR, 0600);
    if (lockfd < 0 || flock(lockfd, LOCK_EX)) {
        if (lockfd >= 0)
            close(lockfd);
        throw std::runtime_error("Cannot lock provider login cache");
    }
    struct Unlock {
        int fd;
        ~Unlock() {
            flock(fd, LOCK_UN);
            close(fd);
        }
    } unlock{lockfd};
#endif
    J cached = readJSON(path);
    if (!invalidateCache && cached.value("server", "") == opt.server &&
        cached.value("username", "") == opt.credentials.value("username", "") &&
        millis() - cached.value("at", int64_t(0)) < 13LL * 86400000 && !cached.value("cookie", "").empty())
        return cached.at("cookie");
    ix::HttpClient client;
    auto args = client.createRequest(opt.server + "/login?noredirect=1", ix::HttpClient::kPost);
    args->connectTimeout = 5;
    args->transferTimeout = 10;
    args->followRedirects = false;
    ix::SocketTLSOptions tls;
    if (opt.insecure) {
        tls.caFile = "NONE";
        tls.disable_hostname_validation = true;
    }
    client.setTLSOptions(tls);
    args->extraHeaders["Content-Type"] = "application/x-www-form-urlencoded";
    auto response = client.post(args->url,
                                ix::HttpParameters{{"username", opt.credentials.at("username")},
                                                   {"password", opt.credentials.at("password")}},
                                ix::HttpFormDataParameters{}, args);
    if (response->statusCode != 200)
        throw std::runtime_error("Provider login failed (HTTP " + std::to_string(response->statusCode) + ")");
    std::string cookie;
    for (const auto &entry : response->headers) {
        auto key = entry.first;
        std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) { return std::tolower(c); });
        if (key == "set-cookie")
            cookie = entry.second.substr(0, entry.second.find(';'));
    }
    if (cookie.empty())
        throw std::runtime_error("Login returned no session cookie");
    privateJSON(path, {{"server", opt.server},
                       {"username", opt.credentials.at("username")},
                       {"cookie", cookie},
                       {"at", millis()}});
    return cookie;
}
void network() {
    mediaSocket.disableAutomaticReconnection();
    ix::SocketTLSOptions tls;
    if (opt.insecure) {
        tls.caFile = "NONE";
        tls.disable_hostname_validation = true;
    }
    mediaSocket.setTLSOptions(tls);
    mediaSocket.setOnMessageCallback([](const ix::WebSocketMessagePtr &message) {
        if (message->type == ix::WebSocketMessageType::Open) {
            online = true;
            needHello = true;
            lastReceived = millis();
        } else if (message->type == ix::WebSocketMessageType::Close ||
                   message->type == ix::WebSocketMessageType::Error) {
            online = false;
            active = false;
            if (message->type == ix::WebSocketMessageType::Error) {
                httpError = message->errorInfo.http_status;
                log(message->errorInfo.reason.c_str());
            }
        } else if (message->type == ix::WebSocketMessageType::Message) {
            try {
                if (message->binary || message->str.size() > 65536)
                    throw std::runtime_error("Invalid server message");
                auto value = J::parse(message->str);
                if (!value.is_object())
                    throw std::runtime_error("Expected a JSON object");
                std::lock_guard<std::mutex> lock(queueMutex);
                if (requests.size() >= 64 || requestBytes + message->str.size() > 256 * 1024)
                    throw std::runtime_error("Server command queue is full");
                requests.push_back({std::move(value), Clock::now(), message->str.size()});
                requestBytes += message->str.size();
                lastReceived = millis();
                work.signal();
            } catch (const std::exception &error) {
                log(error.what());
                online = false;
                mediaSocket.close(1008, "Invalid or excessive server commands");
            }
        }
    });
    bool started = false;
    unsigned long observed = 0;
    int frameID = 0, lastAck = 0;
    fleetpost::VideoFlow flow;
    auto retry = Clock::now(), budgetAt = retry;
    double budget = 0;
    J screenshot;
    auto screenshotDeadline = retry;
    while (running) {
        auto seen = work.observe();
        auto now = Clock::now();
        auto revision = connectionRevision.load();
        if (started && (!online || !connected || observed != revision)) {
            mediaSocket.stop();
            started = false;
            active = false;
            forwarding = false;
            screenshotDemand = false;
            audioStream.stop();
            { std::lock_guard<std::mutex> l(stateMutex); activity = {}; }
            invalidate(true);
            flow.reset();
            screenshot = nullptr;
            {
                std::lock_guard<std::mutex> lock(queueMutex);
                requests.clear();
                requestBytes = 0;
            }
            retry = now + std::chrono::seconds(2);
        }
        if (observed != revision) {
            observed = revision;
            blocked = false;
            retry = now;
        }
        if (!connected || blocked) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            continue;
        }
        if (!started && now >= retry) {
            try {
                int error = httpError.exchange(0);
                auto cookie = authenticate(error == 401 || error == 403);
                std::string url = opt.server;
                url.replace(0, url.rfind("https:", 0) == 0 ? 5 : 4,
                            url.rfind("https:", 0) == 0 ? "wss" : "ws");
                mediaSocket.setUrl(url + "/provider/fp");
                mediaSocket.setExtraHeaders({{"Cookie", cookie}});
                mediaSocket.start();
                started = true;
                for (int i = 0; i < 100 && running && !online && connected; ++i)
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
            } catch (const std::exception &error) {
                log(error.what());
                retry = now + std::chrono::seconds(5);
            }
        }
        if (online && needHello.exchange(false)) {
            J hello;
            {
                std::lock_guard<std::mutex> lock(stateMutex);
                hello = {{"instanceKey", opt.instance},
                         {"name", opt.name},
                         {"hostname", g_get_host_name()},
                         {"software", "uxplay"},
                         {"role", "media"},
                         {"peerIP", peerIP},
                         {"sourceSession", sourceSession},
                         {"airplayDeviceId", airplayID}};
            }
            send({{"type", "ProviderHello"}, {"value", hello}});
        }
        if (online && millis() - lastReceived > 60000) {
            online = false;
            mediaSocket.close();
            continue;
        }
        Request request;
        bool have = false;
        {
            std::lock_guard<std::mutex> lock(queueMutex);
            if (!requests.empty()) {
                request = std::move(requests.front());
                requests.pop_front();
                requestBytes -= request.bytes;
                have = true;
            }
        }
        if (have) {
            const auto &r = request.value;
            try {
                const auto type = r.value("type", "");
                if (type == "ProviderAttached") {
                    active = true;
                    dirty = true;
                    log("Media provider attached");
                    continue;
                }
                if (type == "ProviderReconnect") {
                    log("Reconnecting FleetPost socket; AirPlay continues");
                    online = false;
                    mediaSocket.close();
                    continue;
                }
                if (type == "ProviderRejected") {
                    log(r.at("value").value("error", "Provider rejected").c_str());
                    blocked = !r.at("value").value("retry", false);
                    online = false;
                    mediaSocket.close();
                    continue;
                }
                if (!active)
                    throw std::runtime_error("Provider has not been attached");
                if (now - request.at > std::chrono::seconds(10))
                    throw std::runtime_error("Command expired before execution");
                const auto action = r.at("action").get<std::string>();
                const J args = r.value("args", J::object());
                if (!args.is_object())
                    throw std::runtime_error("Command args must be an object");
                if (action == "ping")
                    send(reply(r, "pong"));
                else if (action == "getDeviceInformation")
                    send(reply(r, information()));
                else if (action == "getDeviceStatus" || action == "getStatus")
                    send(reply(r, status()));
                else if (action == "getCFAgentCapabilities")
                    send(reply(r, capabilities()));
                else if (action == "getInterfaceOrientation" || action == "getDeviceOrientation")
                    send(reply(r, status()["interfaceOrientation"]));
                else if (action == "getVideoStreamConfiguration")
                    send(reply(r, snapshot()));
                else if (action == "startVideo" || action == "setVideoStreamConfiguration") {
                    {
                        std::lock_guard<std::mutex> lock(stateMutex);
                        J next = settings;
                        mergeSettings(next, args);
                        settings = std::move(next);
                    }
                    invalidate(true);
                    flow.reset();
                    budget = 0;
                    budgetAt = now;
                    if (action == "startVideo") {
                        forwarding = true;
                        burstFor(snapshot().value("burstDuration", 3.0));
                    }
                    work.signal();
                    auto response = reply(r, action == "startVideo" ? J() : snapshot());
                    if (action != "startVideo")
                        response["type"] = "VideoStreamConfiguration";
                    send(response);
                } else if (action == "burstFor") {
                    if (!args.contains("seconds") || !args["seconds"].is_number())
                        throw std::runtime_error("burstFor requires seconds");
                    double seconds = args["seconds"];
                    if (!std::isfinite(seconds) || seconds < 0 || seconds > 60)
                        throw std::runtime_error("burstFor seconds must be 0..60");
                    burstFor(seconds);
                    if (r.contains("tag")) send(reply(r));
                } else if (action == "stopVideo") {
                    forwarding = false;
                    invalidate(true);
                    flow.reset();
                    send(reply(r));
                } else if (action == "resetVideoStreamConfiguration") {
                    {
                        std::lock_guard<std::mutex> lock(stateMutex);
                        settings = defaults();
                    }
                    invalidate(true);
                    flow.reset();
                    auto response = reply(r, snapshot());
                    response["type"] = "VideoStreamConfiguration";
                    send(response);
                } else if (action == "getScreenshot") {
                    if (!screenshot.is_null())
                        throw std::runtime_error("A screenshot is already pending");
                    screenshot = r;
                    screenshotDemand = true;
                    screenshotDeadline = now + std::chrono::seconds(5);
                    invalidate(true);
                } else if (action == "startAudio" || action == "setAudioStreamConfiguration") {
                    audioStream.configure(args, action == "startAudio");
                    send(reply(r));
                } else if (action == "stopAudio") {
                    audioStream.stop();
                    { std::lock_guard<std::mutex> l(stateMutex); activity.audioUntil = 0; }
                    work.signal();
                    send(reply(r));
                } else if (action == "getAudioStreamConfiguration")
                    send(reply(r, audioStream.configuration()));
                else if (action == "getVideoStreamStatus")
                    send(reply(r, {{"source", "UxPlay"},
                                   {"connected", bool(connected)},
                                   {"streaming", bool(forwarding)},
                                   {"enabled", bool(forwarding)},
                                   {"videoEnabled", bool(forwarding)},
                                   {"audioEnabled", audioStream.enabled() ? 1 : 0}}));
                else if (action == "getVideoTransportDebug") {
                    J encoderInfo;
                    {
                        std::lock_guard<std::mutex> lock(stateMutex);
                        encoderInfo = {{"capturedFrames", captured.load()},
                                       {"encodeFailures", encodeFailures.load()},
                                       {"rawCaps", rawCaps},
                                       {"lastError", encoderError}};
                    }
                    send(reply(r, {{"source", "UxPlay"},
                                   {"sourceGeneration", currentGeneration()},
                                   {"framesEncoded", encoded.load()},
                                   {"framesSent", sent.load()},
                                   {"framesDropped", dropped.load()},
                                   {"inFlightFrames", flow.flights.size()},
                                   {"inFlightBytes", flow.inFlightBytes},
                                   {"windowBytes", flow.window(targetFPS)},
                                   {"ackRTTMs", flow.rtt * 1000},
                                   {"baselineRTTMs", flow.baselineRTT * 1000},
                                   {"pacingSlowdown", flow.slowdown},
                                   {"targetFPS", targetFPS.load()},
                                   {"lastEncodeMs", lastEncodeMs.load()},
                                   {"lastFrameAgeMs", lastFrameAgeMs.load()},
                                   {"minorFramesSkipped", minorFramesSkipped.load()},
                                   {"queuedWebSocketBytes", mediaSocket.bufferedAmount()},
                                   {"encoder", encoderInfo},
                                   {"audio", audioStream.diagnostics()},
                                   {"configuration", snapshot()}}));
                } else if (action == "resetVideoTransport") {
                    invalidate(true);
                    flow.reset();
                    lastAck = frameID;
                    send(reply(r));
                } else if (action == "ackVideoFrame") {
                    int id = args.value("frameId", 0);
                    if (!id && args.contains("ackSummary"))
                        id = args.at("ackSummary").value("lastFrameId", 0);
                    if (args.value("source", "UxPlay") == "UxPlay" &&
                        (args.value("sourceGeneration", "").empty() ||
                         args.at("sourceGeneration") == currentGeneration()) &&
                        id > lastAck && id <= frameID) {
                        lastAck = id;
                        flow.ack(id, monotonicSeconds());
                        work.signal();
                    }
                    if (r.contains("tag"))
                        send(reply(r));
                } else if (action == "ack")
                    send(reply(r));
                else
                    throw std::runtime_error("Unsupported media command: " + action);
            } catch (const std::exception &error) {
                send(reply(r, nullptr, error.what()));
            }
        }
        if (active && online && dirty.exchange(false)) {
            send({{"type", "DeviceInformation"}, {"status", "notice"}, {"value", information()}});
            send({{"type", "DeviceStatus"}, {"status", "notice"}, {"value", status()}});
        }
        if (!screenshot.is_null() && now > screenshotDeadline) {
            send(reply(screenshot, nullptr, "No decoded AirPlay frame available"));
            screenshot = nullptr;
            screenshotDemand = false;
        }
        bool permit = active && online && mediaSocket.bufferedAmount() == 0 &&
                      (screenshotDemand || flow.permit(monotonicSeconds(), size_t(flow.averageBytes), targetFPS));
        if (encoderPermitted.exchange(permit) != permit) work.signal();
        if (transportSlowdown.exchange(flow.slowdown) != flow.slowdown) work.signal();
        if (!active || !online || mediaSocket.bufferedAmount() > 0) {
            work.wait(seen, .005);
            continue;
        }
        fleetpost::AudioStream::Packet audio;
        if (audioStream.take(audio)) {
            J value = {{"encoding", audio.encoding}};
            if (audio.silenceBytes) {
                value["bytes"] = audio.silenceBytes;
                value["durationMs"] = audio.durationMs;
            }
            bool delivered = send({{"type", audio.silenceBytes ? "AudioSilence" : "AudioFrame"},
                  {"status", "ok"},
                  {"value", value},
                  {"binaryLength", audio.bytes.size()}},
                 audio.bytes);
            if (delivered && audio.audible) {
                { std::lock_guard<std::mutex> l(stateMutex);
                  activity.audioDelivered(monotonicSeconds(), true, audio.durationMs / 1000); }
                work.signal();
            }
        }
        if (!forwarding && !screenshotDemand) {
            work.wait(seen, .005);
            continue;
        }
        J conf = snapshot();
        double bps = conf.value("maxBytesPerSecond", 0.0);
        for (auto key : {"providerMaxBytesPerSecond", "assumeAvailableBytesPerSecond"}) {
            double limit = conf.value(key, 0.0);
            if (limit > 0)
                bps = bps > 0 ? std::min(bps, limit) : limit;
        }
        Frame frame;
        {
            std::lock_guard<std::mutex> lock(frameMutex);
            budget = std::min(budget + std::chrono::duration<double>(now - budgetAt).count() * bps,
                              std::max(double(pending.bytes.size()), bps));
            budgetAt = now;
            if (!pending.bytes.empty() &&
                (screenshotDemand || flow.permit(monotonicSeconds(), pending.bytes.size(), targetFPS)) &&
                (screenshotDemand || bps <= 0 || budget >= pending.bytes.size())) {
                frame = std::move(pending);
                pending = Frame();
            }
        }
        if (frame.bytes.empty()) {
            work.wait(seen, .005);
            continue;
        }
        if (frame.epoch != epoch || Clock::now() - frame.encodedAt > std::chrono::milliseconds(250)) {
            ++dropped;
            invalidate(true); // Reconsider the newest cached frame even if AirPlay goes quiet.
            continue;
        }
        J value = {{"source", "UxPlay"},           {"sourceGeneration", frame.generation},
                   {"timestamp", frame.timestamp}, {"width", frame.width},
                   {"height", frame.height},       {"size", frame.bytes.size()},
                   {"encodeMs", frame.encodeMs},
                   {"captureToEncodeMs", std::chrono::duration<double, std::milli>(frame.encodedAt - frame.capturedAt).count()},
                   {"encodeToSendMs", std::chrono::duration<double, std::milli>(Clock::now() - frame.encodedAt).count()}};
        if (!screenshot.is_null()) {
            auto response = reply(screenshot, value);
            response["type"] = "Screenshot";
            response["binaryLength"] = frame.bytes.size();
            send(response, frame.bytes);
            screenshot = nullptr;
            screenshotDemand = false;
            work.signal();
            continue;
        }
        value["frameId"] = ++frameID;
        if (bps > 0)
            budget -= frame.bytes.size();
        value["flowControlVersion"] = conf["flowControlVersion"];
        value["flowControlAlgorithm"] = "adaptive-byte-window";
        value["jpegQuality"] = conf["jpegQuality"];
        if (send({{"type", "VideoFrame"},
                  {"status", "notice"},
                  {"value", value},
                  {"binaryLength", frame.bytes.size()}},
                 frame.bytes)) {
            flow.sent(frameID, frame.bytes.size(), monotonicSeconds());
            ++sent;
            lastFrameAgeMs = std::chrono::duration<double, std::milli>(Clock::now() - frame.capturedAt).count();
            std::lock_guard<std::mutex> l(frameMutex);
            lastVideoSent = Clock::now();
            if (frame.hasFingerprint) {
                lastSentFingerprint = frame.fingerprint;
                haveSentFingerprint = true;
                fingerprintEpoch = frame.epoch;
                fingerprintGeneration = frame.generation;
            }
        }
    }
    online = false;
    active = false;
    mediaSocket.stop();
}
} // namespace
extern "C" int fp_enabled() {
    return opt.enabled;
}
extern "C" int fp_test_source() {
    return opt.test;
}
extern "C" void fp_help() {
    printf(
        "--fleetpost-config FILE  Media-only FleetPost client credentials\n--fleetpost-state FILE   "
        "Installation identity (default: CONFIG.uxplay-instance.json)\n--fleetpost-insecure     Allow an "
        "unverified TLS certificate (development only)\n--fleetpost-test-source  Synthetic media, no AirPlay "
        "advertisement\n--fleetpost-test-peer IP --fleetpost-test-device ID  Synthetic announcement\n");
}
extern "C" int fp_option(int argc, char **argv, int *index) {
    const std::string arg = argv[*index];
    auto value = [&]() {
        if (*index + 1 >= argc)
            throw std::runtime_error("Missing value for " + arg);
        return std::string(argv[++*index]);
    };
    try {
        if (arg == "--fleetpost-config") {
            opt.config = value();
            opt.enabled = true;
        } else if (arg == "--fleetpost-state")
            opt.instanceFile = value();
        else if (arg == "--fleetpost-insecure")
            opt.insecure = true;
        else if (arg == "--fleetpost-test-source")
            opt.test = true;
        else if (arg == "--fleetpost-test-peer")
            opt.testPeer = value();
        else if (arg == "--fleetpost-test-device")
            opt.testDevice = value();
        else
            return 0;
    } catch (const std::exception &error) {
        log(error.what());
        exit(1);
    }
    return 1;
}
extern "C" int fp_prepare() {
    if (!opt.enabled)
        return opt.test ? -1 : 0;
    try {
        opt.credentials = readJSON(opt.config);
        opt.server = opt.credentials.at("server");
        opt.name = opt.credentials.value("name", "UxPlay");
        if (opt.credentials.value("username", "").empty() || opt.credentials.value("password", "").empty())
            throw std::runtime_error("Provider config requires username and password");
        while (!opt.server.empty() && opt.server.back() == '/')
            opt.server.pop_back();
        if (opt.server.rfind("http://", 0) != 0 && opt.server.rfind("https://", 0) != 0)
            throw std::runtime_error("Provider server must be an http(s) URL");
        if (opt.instanceFile.empty())
            opt.instanceFile = opt.config + ".uxplay-instance.json";
        auto installation = readJSON(opt.instanceFile);
        if (installation.empty()) {
            installation = {{"instanceKey", randomID()}};
            privateJSON(opt.instanceFile, installation);
        }
        opt.instance = installation.at("instanceKey");
        if (opt.instance.size() < 16 || opt.instance.size() > 128)
            throw std::runtime_error("Invalid installation identity");
        settings = defaults();
        ix::initNetSystem();
        return 0;
    } catch (const std::exception &error) {
        log(error.what());
        return -1;
    }
}
extern "C" void fp_start() {
    if (!opt.enabled || running.exchange(true))
        return;
    encoderThread = std::thread(encoder);
    networkThread = std::thread(network);
}
extern "C" void fp_stop() {
    if (!running.exchange(false))
        return;
    work.signal();
    mediaSocket.close();
    if (networkThread.joinable())
        networkThread.join();
    if (encoderThread.joinable())
        encoderThread.join();
    audioStream.stop();
    invalidate(false);
}
extern "C" void fp_client(const char *id, const char *name, const char *model) {
    if (!opt.enabled || !id || !*id)
        return;
    const char *peer = getenv("UXPLAY_WORKER_PEER");
    {
        std::lock_guard<std::mutex> lock(stateMutex);
        if (connected && airplayID == id) {
            phoneName = name ? name : "";
            phoneModel = model ? model : "";
            dirty = true;
            return;
        }
        airplayID = opt.test ? opt.testDevice : id;
        phoneName = name ? name : "";
        phoneModel = model ? model : "";
        peerIP = opt.test ? opt.testPeer : peer ? peer : "";
        sourceSession = randomID();
        generation = sourceSession;
        nativeWidth = nativeHeight = 0;
    }
    invalidate(false);
    ++connectionRevision;
    connected = true;
    dirty = true;
}
extern "C" void fp_disconnected() {
    if (!opt.enabled)
        return;
    connected = false;
    forwarding = false;
    { std::lock_guard<std::mutex> l(stateMutex); activity = {}; }
    audioStream.stop();
    ++connectionRevision;
    invalidate(false);
}
extern "C" void fp_attach(GstElement *pipeline) {
    if (!opt.enabled || !pipeline)
        return;
    auto sink = gst_bin_get_by_name(GST_BIN(pipeline), "fp_capture");
    if (!sink)
        return;
    GstAppSinkCallbacks callbacks = {};
    callbacks.new_sample = capture;
    gst_app_sink_set_callbacks(GST_APP_SINK(sink), &callbacks, nullptr, nullptr);
    gst_object_unref(sink);
}
extern "C" void fp_attach_audio(GstElement *pipeline) {
    if (!opt.enabled || !pipeline)
        return;
    auto sink = gst_bin_get_by_name(GST_BIN(pipeline), "fp_audio_capture");
    if (!sink)
        return;
    audioStream.available = true;
    GstAppSinkCallbacks callbacks = {};
    callbacks.new_sample = captureAudio;
    gst_app_sink_set_callbacks(GST_APP_SINK(sink), &callbacks, nullptr, nullptr);
    gst_object_unref(sink);
}
extern "C" void fp_audio_flush() {
    audioStream.flush();
}
