/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <gst/gst.h>
#ifdef __cplusplus
extern "C" {
#endif
int fp_option(int argc, char **argv, int *index);
void fp_help(void);
int fp_enabled(void);
int fp_prepare(void);
void fp_start(void);
void fp_stop(void);
void fp_client(const char *id, const char *name, const char *model);
void fp_disconnected(void);
void fp_attach(GstElement *pipeline);
void fp_attach_audio(GstElement *pipeline);
void fp_audio_flush(void);
int fp_test_source(void);
int fp_run_test_source(void);
#ifdef __cplusplus
}
#endif
