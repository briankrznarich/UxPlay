// SPDX-License-Identifier: GPL-3.0-or-later
#include "client.h"
#ifndef _WIN32
#include <glib-unix.h>
#endif
#include <csignal>
#include <cstdio>
static gboolean interrupt_test(gpointer loop) {
    g_main_loop_quit(static_cast<GMainLoop *>(loop));
    return G_SOURCE_CONTINUE;
}
extern "C" int fp_run_test_source() {
    GError *error = nullptr;
    auto pipeline =
        gst_parse_launch("videotestsrc is-live=true pattern=ball ! "
                         "video/x-raw,format=I420,width=720,height=1280,framerate=30/1 ! tee name=video "
                         "video. ! queue ! fakesink sync=false async=false video. ! queue leaky=downstream "
                         "max-size-buffers=1 ! appsink name=fp_capture sync=false max-buffers=1 drop=true "
                         "audiotestsrc is-live=true samplesperbuffer=441 wave=sine ! "
                         "audio/x-raw,format=S16LE,rate=44100,channels=2,layout=interleaved ! appsink "
                         "name=fp_audio_capture sync=false max-buffers=8 drop=true",
                         &error);
    if (error) {
        fprintf(stderr, "%s\n", error->message);
        g_error_free(error);
        fp_stop();
        return 1;
    }
    fp_attach(pipeline);
    fp_attach_audio(pipeline);
    // The explicit test identity is selected by fp_client's test configuration.
    fp_client("02:00:00:00:00:01", "Synthetic phone", "Synthetic video");
    gst_element_set_state(pipeline, GST_STATE_PLAYING);
    auto loop = g_main_loop_new(nullptr, FALSE);
#ifndef _WIN32
    auto sigint = g_unix_signal_add(SIGINT, interrupt_test, loop);
    auto sigterm = g_unix_signal_add(SIGTERM, interrupt_test, loop);
#endif
    g_main_loop_run(loop);
#ifndef _WIN32
    g_source_remove(sigint);
    g_source_remove(sigterm);
#endif
    gst_element_set_state(pipeline, GST_STATE_NULL);
    fp_stop();
    gst_object_unref(pipeline);
    g_main_loop_unref(loop);
    return 0;
}
