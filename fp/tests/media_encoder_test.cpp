// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the real private encoder worker with CPU samples, without a network,
// AirPlay advertisement, or changes to its production API.
#include "../client.cpp"
#include <cassert>

static void arrive(unsigned char luma) {
    GstVideoInfo info;
    gst_video_info_set_format(&info, GST_VIDEO_FORMAT_I420, 640, 480);
    auto buffer = gst_buffer_new_allocate(nullptr, info.size, nullptr);
    gst_buffer_memset(buffer, 0, luma, info.size);
    auto caps = gst_video_info_to_caps(&info);
    auto sample = gst_sample_new(buffer, caps, nullptr, nullptr);
    gst_caps_unref(caps);
    gst_buffer_unref(buffer);
    {
        std::lock_guard<std::mutex> l(frameMutex);
        if (latest) gst_sample_unref(latest);
        latest = sample; sampleEpoch = epoch; ++sampleSequence; sampleArrived = Clock::now();
    }
    work.signal();
}
static bool receive(double timeout) {
    const auto start = Clock::now();
    do {
        {
            std::lock_guard<std::mutex> l(frameMutex);
            if (!pending.bytes.empty()) {
                lastVideoSent = Clock::now();
                haveSentFingerprint = pending.hasFingerprint;
                lastSentFingerprint = pending.fingerprint;
                fingerprintEpoch = pending.epoch;
                fingerprintGeneration = pending.generation;
                pending = {};
                return true;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (std::chrono::duration<double>(Clock::now()-start).count() < timeout);
    return false;
}
int main(int argc, char **argv) {
    gst_init(&argc, &argv);
    settings = defaults();
    settings["maxFramesPerSecond"] = 30.0;
    settings["idleFramesPerSecond"] = 2.0;
    settings["burstDuration"] = 0.0; // continuous mode
    active = online = connected = forwarding = running = encoderPermitted = true;
    std::thread worker(encoder);
    arrive(128); assert(receive(2));
    arrive(129); assert(receive(.15)); // final raw frame waits for its due date
    assert(!receive(.1)); // a quiet source is not repeatedly JPEG encoded
    {
        std::lock_guard<std::mutex> l(stateMutex);
        settings["suppressMinorChanges"] = true;
    }
    invalidate(true); assert(receive(.15));
    auto before = minorFramesSkipped.load();
    arrive(130);
    assert(!receive(.1)); assert(minorFramesSkipped > before);
    assert(receive(.55)); // final minor update survives even with no later arrivals
    arrive(131); assert(!receive(.1));
    burstFor(1);
    assert(receive(.15)); // interaction releases a held minor candidate immediately
    running = false; work.signal(); worker.join(); invalidate(false);
    printf("real encoder: quiet final frame, minor-motion deadline, burst override passed\n");
}
