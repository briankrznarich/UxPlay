// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <map>

namespace fleetpost {
// Monotonic seconds. Admission consumes a slot; checking never moves it.
// Preserve small timing errors, but never bank missed frames after a stall.
struct FrameSchedule {
    bool started = false;
    double interval = 0, next = 0, last = 0;
    double wait(double now, double fps) {
        double period = fps > 0 ? 1 / fps : 0;
        if (!started) return 0;
        if (period != interval) { interval = period; next = last + period; }
        return std::max(0.0, next - now);
    }
    void accept(double now, double fps) {
        double period = fps > 0 ? 1 / fps : 0;
        if (!started || period != interval || period == 0 || now - next >= period / 2)
            next = now + period;
        else next += period;
        interval = period; last = now; started = true;
    }
};
struct Activity {
    double interactionUntil = 0, audioUntil = 0;
    void burstFor(double now, double seconds) {
        interactionUntil = std::max(interactionUntil, now + seconds);
    }
    void audioDelivered(double now, bool audible, double duration) {
        // Short release avoids flapping on packet boundaries; silence never extends it.
        if (audible) audioUntil = now + std::clamp(duration + .15, .15, .4);
    }
    bool busy(double now) const { return now < interactionUntil || now < audioUntil; }
};
using Fingerprint = std::array<unsigned char, 64 * 64>;
template<typename Pixel>
inline Fingerprint sampleGrid(int width, int height, Pixel pixel) {
    Fingerprint result{};
    for (int gy = 0; gy < 64; ++gy) for (int gx = 0; gx < 64; ++gx) {
        unsigned sum = 0;
        for (int dy : {1, 3}) for (int dx : {1, 3}) {
            int x = std::min(width - 1, (gx * 4 + dx) * width / 256);
            int y = std::min(height - 1, (gy * 4 + dy) * height / 256);
            sum += pixel(x, y);
        }
        result[gy * 64 + gx] = sum / 4;
    }
    return result;
}
inline Fingerprint sampleLuma(const unsigned char *pixels, int width, int height, int stride, int pixelStride) {
    return sampleGrid(width, height, [&](int x, int y) { return pixels[y * stride + x * pixelStride]; });
}
inline Fingerprint sampleRGB(const unsigned char *red, const unsigned char *green, const unsigned char *blue,
                             int width, int height, const std::array<int, 3> &strides,
                             const std::array<int, 3> &pixelStrides) {
    return sampleGrid(width, height, [&](int x, int y) {
        return (77 * red[y * strides[0] + x * pixelStrides[0]] +
                150 * green[y * strides[1] + x * pixelStrides[1]] +
                29 * blue[y * strides[2] + x * pixelStrides[2]]) >> 8;
    });
}

inline bool minorChange(const Fingerprint &a, const Fingerprint &b) {
    size_t changed = 0;
    for (size_t i = 0; i < a.size(); ++i)
        changed += std::abs(int(a[i]) - int(b[i])) >= 8;
    return changed <= a.size() / 100;
}
// Application flow control complements TCP. Legitimate propagation delay is
// budgeted in bytes, not a fixed number of frames. Delivery samples from sparse
// senders are deliberately not interpreted as a capacity ceiling.
class VideoFlow {
public:
    struct Flight { double at; size_t bytes; };
    std::map<int, Flight> flights;
    double baselineRTT = .25, rtt = 0, averageBytes = 64 * 1024, slowdown = 1;
    double lastSent = -100, lastFeedback = 0, lastAdjustment = 0;
    size_t inFlightBytes = 0;
    int lastAck = 0, badSamples = 0, goodSamples = 0;
    bool measured = false;
    void reset() { *this = VideoFlow(); }
    size_t window(double fps) const {
        double demand = averageBytes * std::clamp(fps, 1.0, 120.0);
        return size_t(std::clamp(demand * (baselineRTT + .15) * 1.25,
                                128.0 * 1024, 4.0 * 1024 * 1024));
    }
    void expire(double now) {
        while (!flights.empty() && now - flights.begin()->second.at > std::max(5.0, 6 * baselineRTT)) {
            inFlightBytes -= flights.begin()->second.bytes;
            flights.erase(flights.begin());
        }
    }
    bool permit(double now, size_t bytes, double fps) {
        expire(now);
        if (flights.empty()) return true; // one frame, including a large still
        double oldest = now - flights.begin()->second.at;
        bool stalled = oldest > std::max(.75, 3 * baselineRTT);
        if (stalled) return now - lastSent >= std::max(1.0, 3 * baselineRTT)
                            && flights.size() < 512
                            && inFlightBytes + bytes <= 12 * 1024 * 1024;
        return flights.size() < 512 && inFlightBytes + bytes <= window(fps);
    }
    void sent(int id, size_t bytes, double now) {
        flights[id] = {now, bytes}; inFlightBytes += bytes; lastSent = now;
        averageBytes = averageBytes * .8 + bytes * .2;
    }
    bool ack(int id, double now) {
        if (id <= lastAck || flights.empty() || id > flights.rbegin()->first) return false;
        auto found = flights.find(id);
        if (found != flights.end()) {
            double sample = std::max(.001, now - found->second.at);
            rtt = measured ? rtt * .8 + sample * .2 : sample;
            baselineRTT = measured ? std::min(baselineRTT, sample) : sample;
            measured = true;
            bool congested = rtt - baselineRTT > std::max(.10, baselineRTT * .5);
            badSamples = congested ? badSamples + 1 : 0;
            goodSamples = congested ? 0 : goodSamples + 1;
            if (now - lastAdjustment >= .25 && badSamples >= 3) {
                slowdown = std::min(16.0, slowdown * 1.5); lastAdjustment = now; badSamples = 0;
            } else if (now - lastAdjustment >= .5 && goodSamples >= 4) {
                slowdown = std::max(1.0, slowdown / 1.25); lastAdjustment = now; goodSamples = 0;
            }
        }
        lastAck = id; lastFeedback = now;
        for (auto i = flights.begin(); i != flights.end() && i->first <= id;) {
            inFlightBytes -= i->second.bytes; i = flights.erase(i);
        }
        return true;
    }
};
}
