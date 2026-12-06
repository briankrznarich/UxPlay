// SPDX-License-Identifier: GPL-3.0-or-later
// Media capture/encoding adapted from this fork's ControlFloor media implementation.
J defaults() {
    return {{"maxFramesPerSecond", 15.0},
            {"maxBytesPerSecond", 0},
            {"maxDimension", 1280},
            {"maxScale", 1.0},
            {"jpegQuality", 70},
            {"flowControlVersion", 1},
            {"adaptationPolicy", "fixed"},
            {"videoQualityPreset", "custom"},
            {"burstDuration", 3.0},
            {"idleFramesPerSecond", 0.0},
            {"suppressMinorChanges", false},
            {"burst", J::object()},
            {"assumeAvailableBytesPerSecond", 0},
            {"providerMaxFramesPerSecond", 0},
            {"providerMaxBytesPerSecond", 0},
            {"clientWidthPortrait", 0},
            {"clientHeightPortrait", 0},
            {"clientWidthLandscape", 0},
            {"clientHeightLandscape", 0}};
}

void mergeSettings(J &target, const J &patch, bool burst = false) {
    if (!patch.is_object())
        throw std::runtime_error("configuration must be an object");
    const J def = defaults();
    const std::map<std::string, double> limits = {{"maxFramesPerSecond", 240},
                                                  {"maxBytesPerSecond", 1e9},
                                                  {"maxDimension", 8192},
                                                  {"maxScale", 1},
                                                  {"jpegQuality", 100},
                                                  {"flowControlVersion", 2},
                                                  {"burstDuration", 60},
                                                  {"idleFramesPerSecond", 240},
                                                  {"assumeAvailableBytesPerSecond", 1e9},
                                                  {"providerMaxFramesPerSecond", 240},
                                                  {"providerMaxBytesPerSecond", 1e9},
                                                  {"clientWidthPortrait", 8192},
                                                  {"clientHeightPortrait", 8192},
                                                  {"clientWidthLandscape", 8192},
                                                  {"clientHeightLandscape", 8192}};
    for (auto it = patch.begin(); it != patch.end(); ++it) {
        const auto &k = it.key();
        const auto &v = it.value();
        if (k == "suppressMinorChanges") {
            if (!v.is_boolean()) throw std::runtime_error("suppressMinorChanges must be boolean");
            target[k] = v;
            continue;
        }
        if (k == "vidstream") {
            if (!v.is_object())
                throw std::runtime_error("vidstream must be an object");
            continue;
        }
        if (k == "logicalWidthPortrait" || k == "logicalHeightPortrait" || k == "nativeWidthPortrait" ||
            k == "nativeHeightPortrait")
            continue;
        if (k == "burst") {
            if (burst)
                throw std::runtime_error("nested burst unsupported");
            J b = target.value("burst", J::object());
            mergeSettings(b, v, true);
            target[k] = b;
            continue;
        }
        if (k == "adaptationPolicy") {
            if (!v.is_string())
                throw std::runtime_error("invalid adaptationPolicy");
            auto s = v.get<std::string>();
            if (s.empty())
                continue;
            if (s != "fixed" && s != "freshness")
                throw std::runtime_error("supported adaptationPolicy: fixed, freshness");
            target[k] = s;
            continue;
        }
        if (k == "videoQualityPreset") {
            if (!v.is_string())
                throw std::runtime_error("invalid preset");
            auto s = v.get<std::string>();
            if (s.empty())
                continue;
            static const std::map<std::string, std::pair<int, int>> presets = {{"ultra_low", {480, 30}},
                                                                               {"low", {640, 45}},
                                                                               {"standard", {848, 60}},
                                                                               {"high", {1280, 80}},
                                                                               {"max", {0, 95}}};
            if (s != "custom" && !presets.count(s))
                throw std::runtime_error("unknown videoQualityPreset");
            if (s != "custom") {
                target["maxDimension"] = presets.at(s).first;
                target["jpegQuality"] = presets.at(s).second;
            }
            target[k] = s;
            continue;
        }
        if (k == "maxVideoCPUPercentage" || k == "allowUnsafeFrameRate") {
            if (!v.is_number())
                throw std::runtime_error("numeric CPU option required");
            continue;
        }
        if (!limits.count(k))
            throw std::runtime_error("unsupported configuration field: " + k);
        if (!v.is_number())
            throw std::runtime_error("numeric value required: " + k);
        double n = v.get<double>();
        if (!std::isfinite(n) || n < -2 || n > limits.at(k) || (n < 0 && n != -1 && n != -2))
            throw std::runtime_error("out of range: " + k);
        if (n == 0)
            continue;
        if (n == -2)
            target[k] = def.at(k);
        else if (n == -1)
            target[k] = (k == "jpegQuality" ? 100 : k == "maxScale" ? 1 : k == "flowControlVersion" ? 1 : 0);
        else if (k == "maxFramesPerSecond" || k == "idleFramesPerSecond" || k == "maxScale" || k == "burstDuration")
            target[k] = n;
        else {
            if (std::floor(n) != n)
                throw std::runtime_error("integer required: " + k);
            target[k] = static_cast<int64_t>(n);
        }
    }
    if (patch.contains("videoQualityPreset")) {
        for (auto key : {"maxDimension", "jpegQuality"})
            if (patch.contains(key))
                mergeSettings(target, J{{key, patch[key]}}, burst);
    }
    if (!burst && patch.contains("vidstream") && !patch["vidstream"].empty()) {
        if (patch["vidstream"].contains("vidstream"))
            throw std::runtime_error("nested vidstream unsupported");
        mergeSettings(target, patch["vidstream"], false);
    }
}

GstFlowReturn captureAudio(GstAppSink *sink, gpointer) {
    GstSample *sample = gst_app_sink_pull_sample(sink);
    if (!sample)
        return GST_FLOW_OK;
    if (running && active && online && connected && audioStream.enabled()) {
        GstMapInfo map;
        GstBuffer *buffer = gst_sample_get_buffer(sample);
        if (buffer && gst_buffer_map(buffer, &map, GST_MAP_READ)) {
            audioStream.capture(map.data, map.size);
            work.signal();
            gst_buffer_unmap(buffer, &map);
        }
    }
    gst_sample_unref(sample);
    return GST_FLOW_OK;
}
GstFlowReturn capture(GstAppSink *sink, gpointer) {
    const unsigned long revision = connectionRevision;
    GstSample *s = gst_app_sink_pull_sample(sink);
    if (!s)
        return GST_FLOW_OK;
    // The HTML viewer asks for native dimensions BEFORE it opens a video socket.
    // Observe negotiated raw caps even when forwarding is off. Never encode or
    // wait for network/ACK progress just to discover geometry.
    if (running && connected) {
        captured++;
        GstVideoInfo vi;
        gst_video_info_init(&vi);
        if (gst_video_info_from_caps(&vi, gst_sample_get_caps(s))) {
            int width = GST_VIDEO_INFO_WIDTH(&vi), height = GST_VIDEO_INFO_HEIGHT(&vi);
            std::unique_lock<std::mutex> l(stateMutex, std::try_to_lock);
            if (l.owns_lock() && connected && revision == connectionRevision &&
                (width != nativeWidth || height != nativeHeight)) {
                nativeWidth = width;
                nativeHeight = height;
                generation = sourceSession + ":" + std::to_string(width) + "x" + std::to_string(height);
                dirty = true;
            }
        }
    }
    if (running && connected) {
        std::unique_lock<std::mutex> l(frameMutex, std::try_to_lock);
        if (l.owns_lock() && connected && revision == connectionRevision) {
            if (latest) {
                gst_sample_unref(latest);
                dropped++;
            }
            latest = s;
            sampleEpoch = epoch;
            sampleConnection = revision;
            ++sampleSequence;
            sampleArrived = Clock::now();
            work.signal();
            s = nullptr;
        } else
            dropped++;
    }
    if (s)
        gst_sample_unref(s);
    return GST_FLOW_OK;
}
void encoder() {
    GstElement *pipe = nullptr, *src = nullptr, *sink = nullptr;
    std::string previous;
    fleetpost::FrameSchedule schedule;
    unsigned long processedSequence = 0, processedEpoch = 0, screenshotEpoch = 0;
    bool minorPending = false;
    double minorRetryAt = 0;
    while (running) {
        auto seen = work.observe();
        if (!active || !online || (!forwarding && !screenshotDemand)) {
            work.wait(seen);
            continue;
        }
        const bool screenshot = screenshotDemand;
        GstSample *sample = nullptr;
        unsigned long e = 0, sequence = 0;
        Clock::time_point arrived;
        {
            std::lock_guard<std::mutex> l(frameMutex);
            sample = latest ? gst_sample_ref(latest) : nullptr;
            e = sampleEpoch;
            sequence = sampleSequence;
            arrived = sampleArrived;
        }
        if (!sample) { work.wait(seen); continue; }
        double now = monotonicSeconds();
        J conf = snapshot();
        double idleFPS = conf.value("idleFramesPerSecond", 0.0);
        bool busy;
        double activityRemaining;
        {
            std::lock_guard<std::mutex> l(stateMutex);
            busy = activity.busy(now);
            activityRemaining = std::max(activity.interactionUntil, activity.audioUntil) - now;
        }
        if (busy) conf.update(conf["burst"]);
        double fps = conf.value("maxFramesPerSecond", 15.0);
        if (!busy && idleFPS > 0 && conf.value("burstDuration", 3.0) > 0)
            fps = fps > 0 ? std::min(fps, idleFPS) : idleFPS;
        double providerFPS = conf.value("providerMaxFramesPerSecond", 0.0);
        if (providerFPS > 0) fps = fps > 0 ? std::min(fps, providerFPS) : providerFPS;
        double demandFPS = fps > 0 ? fps : 60;
        if (targetFPS.exchange(demandFPS) != demandFPS) work.signal();
        double slowdown = transportSlowdown.load();
        if (slowdown > 1) fps = demandFPS / slowdown;
        // Refresh demand before waiting for capacity: a burst must enlarge an
        // idle-sized window immediately, even when its old window was full.
        if (!encoderPermitted && !screenshot) {
            gst_sample_unref(sample);
            work.wait(seen, .05);
            continue;
        }
        bool fresh = sequence != processedSequence || e != processedEpoch;
        if ((screenshot && screenshotEpoch == e) ||
            (!screenshot && !fresh && (!minorPending || (!busy && now < minorRetryAt)))) {
            gst_sample_unref(sample);
            work.wait(seen, minorPending ? std::max(.001, minorRetryAt - now) : 60);
            continue;
        }
        double delay = screenshot ? 0 : schedule.wait(now, fps);
        if (delay > 0) {
            gst_sample_unref(sample);
            if (activityRemaining > 0) delay = std::min(delay, activityRemaining);
            work.wait(seen, delay);
            continue;
        }
        if (!screenshot) schedule.accept(now, fps);
        processedSequence = sequence;
        processedEpoch = e;
        auto encodeStart = Clock::now();
        GstVideoInfo vi;
        gst_video_info_init(&vi);
        if (!gst_video_info_from_caps(&vi, gst_sample_get_caps(sample))) {
            gst_sample_unref(sample);
            continue;
        }
        int w = GST_VIDEO_INFO_WIDTH(&vi), h = GST_VIDEO_INFO_HEIGHT(&vi);
        std::string frameGeneration;
        {
            std::lock_guard<std::mutex> l(stateMutex);
            frameGeneration = generation;
        }
        double scale = std::min(1.0, conf.value("maxScale", 1.0));
        if (scale <= 0)
            scale = 1;
        double dim = conf.value("maxDimension", 0.0);
        if (dim > 0)
            scale = std::min(scale, dim / std::max(w, h));
        double cw = conf.value(w > h ? "clientWidthLandscape" : "clientWidthPortrait", 0.0),
               ch = conf.value(w > h ? "clientHeightLandscape" : "clientHeightPortrait", 0.0);
        if (cw > 0)
            scale = std::min(scale, cw / w);
        if (ch > 0)
            scale = std::min(scale, ch / h);
        int ow = std::max(2, static_cast<int>(w * scale) / 2 * 2),
            oh = std::max(2, static_cast<int>(h * scale) / 2 * 2);
        int quality = conf.value("jpegQuality", 70);
        gchar *caps = gst_caps_to_string(gst_sample_get_caps(sample));
        {
            std::lock_guard<std::mutex> l(stateMutex);
            rawCaps = caps;
        }
        encodeAttempts++;
        std::string key = std::string(caps) + ":" + std::to_string(ow) + ":" + std::to_string(oh) + ":" +
                          std::to_string(quality);
        g_free(caps);
        if (key != previous) {
            if (pipe) {
                gst_element_set_state(pipe, GST_STATE_NULL);
                gst_object_unref(src);
                gst_object_unref(sink);
                gst_object_unref(pipe);
                pipe = nullptr;
            }
            std::string desc = "appsrc name=src is-live=true format=time block=false max-bytes=0 ! "
                               "videoconvert ! videoscale ! video/x-raw,format=I420,width=" +
                               std::to_string(ow) + ",height=" + std::to_string(oh) +
                               " ! jpegenc quality=" + std::to_string(quality) +
                               " ! appsink name=sink sync=false max-buffers=1 drop=true";
            GError *error = nullptr;
            pipe = gst_parse_launch(desc.c_str(), &error);
            if (error) {
                log(error->message);
                g_error_free(error);
                if (pipe)
                    gst_object_unref(pipe);
                pipe = nullptr;
                gst_sample_unref(sample);
                continue;
            }
            src = gst_bin_get_by_name(GST_BIN(pipe), "src");
            sink = gst_bin_get_by_name(GST_BIN(pipe), "sink");
            // The JPEG pipeline consumes CPU memory, even when the desktop
            // renderer negotiated GPU textures. Preserve video geometry/color
            // information, but do not propagate the memory:GLMemory feature.
            GstCaps *cpuCaps = gst_video_info_to_caps(&vi);
            gst_app_src_set_caps(GST_APP_SRC(src), cpuCaps);
            gst_caps_unref(cpuCaps);
            gst_element_set_state(pipe, GST_STATE_PLAYING);
            previous = key;
        }
        // GST_MAP_READ asks GLMemory to download pixels through its own GL
        // context. Do this only on the encoder worker. Copy planes with their
        // actual strides into a plain CPU buffer; copying the GstBuffer header
        // alone leaves the underlying memory GPU-backed.
        GstVideoFrame input = {}, output = {};
        GstBuffer *buffer = gst_buffer_new_allocate(nullptr, vi.size, nullptr);
        bool inputMapped = gst_video_frame_map(&input, &vi, gst_sample_get_buffer(sample), GST_MAP_READ);
        bool outputMapped = buffer && gst_video_frame_map(&output, &vi, buffer, GST_MAP_WRITE);
        bool copied = inputMapped && outputMapped && gst_video_frame_copy(&output, &input);
        fleetpost::Fingerprint fingerprint{};
        bool hasFingerprint = copied && conf.value("suppressMinorChanges", false) &&
                              (GST_VIDEO_INFO_IS_YUV(&vi) || GST_VIDEO_INFO_IS_RGB(&vi)) &&
                              !GST_VIDEO_FORMAT_INFO_IS_TILED(vi.finfo) &&
                              GST_VIDEO_INFO_COMP_DEPTH(&vi, 0) == 8 &&
                              GST_VIDEO_INFO_COMP_DEPTH(&vi, 1) == 8 &&
                              GST_VIDEO_INFO_COMP_DEPTH(&vi, 2) == 8;
        if (hasFingerprint && GST_VIDEO_INFO_IS_YUV(&vi)) {
            const auto *pixels = GST_VIDEO_FRAME_COMP_DATA(&output, 0);
            int stride = GST_VIDEO_FRAME_COMP_STRIDE(&output, 0);
            int pixelStride = GST_VIDEO_FRAME_COMP_PSTRIDE(&output, 0);
            fingerprint = fleetpost::sampleLuma(pixels, w, h, stride, pixelStride);
        } else if (hasFingerprint) {
            fingerprint = fleetpost::sampleRGB(GST_VIDEO_FRAME_COMP_DATA(&output, 0),
                GST_VIDEO_FRAME_COMP_DATA(&output, 1), GST_VIDEO_FRAME_COMP_DATA(&output, 2), w, h,
                {GST_VIDEO_FRAME_COMP_STRIDE(&output, 0), GST_VIDEO_FRAME_COMP_STRIDE(&output, 1),
                 GST_VIDEO_FRAME_COMP_STRIDE(&output, 2)},
                {GST_VIDEO_FRAME_COMP_PSTRIDE(&output, 0), GST_VIDEO_FRAME_COMP_PSTRIDE(&output, 1),
                 GST_VIDEO_FRAME_COMP_PSTRIDE(&output, 2)});
        }
        if (inputMapped)
            gst_video_frame_unmap(&input);
        if (outputMapped)
            gst_video_frame_unmap(&output);
        if (!copied) {
            if (buffer)
                gst_buffer_unref(buffer);
            gst_sample_unref(sample);
            encodeFailures++;
            {
                std::lock_guard<std::mutex> l(stateMutex);
                encoderError = "Could not map/copy decoded frame into CPU memory";
            }

            continue;
        }
        bool suppress = false;
        if (hasFingerprint && !screenshot && !busy && idleFPS > 0) {
            std::lock_guard<std::mutex> l(frameMutex);
            double sinceSent = std::chrono::duration<double>(Clock::now() - lastVideoSent).count();
            suppress = haveSentFingerprint && fingerprintEpoch == e && fingerprintGeneration == frameGeneration &&
                       fleetpost::minorChange(lastSentFingerprint, fingerprint) && sinceSent < 1 / idleFPS;
            if (suppress) minorRetryAt = monotonicSeconds() + 1 / idleFPS - sinceSent;
        }
        minorPending = suppress;
        if (suppress) {
            ++minorFramesSkipped;
            gst_buffer_unref(buffer);
            gst_sample_unref(sample);
            continue;
        }
        GST_BUFFER_PTS(buffer) = GST_CLOCK_TIME_NONE;
        GST_BUFFER_DTS(buffer) = GST_CLOCK_TIME_NONE;
        gst_app_src_push_buffer(GST_APP_SRC(src), buffer);
        gst_sample_unref(sample);
        GstSample *jpg = gst_app_sink_try_pull_sample(GST_APP_SINK(sink), 500 * GST_MSECOND);
        if (!jpg) {
            encodeFailures++;
            std::string reason = "JPEG encoder timed out waiting for output";
            GstBus *bus = gst_element_get_bus(pipe);
            GstMessage *message = gst_bus_pop_filtered(bus, GST_MESSAGE_ERROR);
            if (message) {
                GError *failure = nullptr;
                gchar *detail = nullptr;
                gst_message_parse_error(message, &failure, &detail);
                reason = failure ? failure->message : "GStreamer encoder error";
                if (detail)
                    reason += std::string(": ") + detail;
                g_clear_error(&failure);
                g_free(detail);
                gst_message_unref(message);
            }
            gst_object_unref(bus);
            {
                std::lock_guard<std::mutex> l(stateMutex);
                if (encoderError != reason)
                    log(reason.c_str());
                encoderError = reason;
            }
            previous.clear();
            continue;
        }
        GstMapInfo map;
        if (gst_buffer_map(gst_sample_get_buffer(jpg), &map, GST_MAP_READ)) {
            if (map.size <= 12 * 1024 * 1024) {
                Frame f;
                f.bytes.assign(reinterpret_cast<char *>(map.data), map.size);
                f.width = ow;
                f.height = oh;
                f.epoch = e;
                f.generation = frameGeneration;
                f.timestamp = millis();
                f.capturedAt = arrived;
                f.encodedAt = Clock::now();
                f.encodeMs = std::chrono::duration<double, std::milli>(f.encodedAt - encodeStart).count();
                f.hasFingerprint = hasFingerprint;
                f.fingerprint = fingerprint;
                lastEncodeMs = std::chrono::duration<double, std::milli>(f.encodedAt - encodeStart).count();
                std::lock_guard<std::mutex> l(frameMutex);
                if (e == epoch && (forwarding || screenshotDemand)) {
                    if (!pending.bytes.empty())
                        dropped++;
                    pending = std::move(f);
                    encoded++;
                    if (screenshot) screenshotEpoch = e;
                    work.signal();
                }
            }
            gst_buffer_unmap(gst_sample_get_buffer(jpg), &map);
        }
        gst_sample_unref(jpg);

    }
    if (pipe) {
        gst_element_set_state(pipe, GST_STATE_NULL);
        gst_object_unref(src);
        gst_object_unref(sink);
        gst_object_unref(pipe);
    }
}
