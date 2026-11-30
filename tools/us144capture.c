// SPDX-License-Identifier: GPL-2.0-only
/* Capture directly from the daemon without changing playback or DAW settings. */
#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "us144_ring.h"
#include "us144_shm_client.h"

static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}
static void le32(FILE *f, uint32_t n)
{
    unsigned char b[] = {n, n >> 8, n >> 16, n >> 24};
    fwrite(b, 1, 4, f);
}
static void le16(FILE *f, uint16_t n)
{
    unsigned char b[] = {n, n >> 8};
    fwrite(b, 1, 2, f);
}
static void wav_header(FILE *f, uint32_t rate, uint32_t frames)
{
    rewind(f);
    fwrite("RIFF", 1, 4, f); le32(f, 36 + frames * 6);
    fwrite("WAVEfmt ", 1, 8, f); le32(f, 16);
    le16(f, 1); le16(f, 2); le32(f, rate); le32(f, rate * 6);
    le16(f, 6); le16(f, 24);
    fwrite("data", 1, 4, f); le32(f, frames * 6);
}
int main(int argc, char **argv)
{
    double seconds = 10, sum[4] = {0}, peak[4] = {0};
    uint64_t nonzero[4] = {0}, frames = 0, lost = 0;
    uint64_t zero_run = 0, longest_zero_run = 0;
    const char *output = NULL;
    unsigned rate_request = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--seconds") && i + 1 < argc) seconds = atof(argv[++i]);
        else if (!strcmp(argv[i], "--output") && i + 1 < argc) output = argv[++i];
        else if (!strcmp(argv[i], "--rate") && i + 1 < argc) rate_request = atoi(argv[++i]);
        else { fprintf(stderr, "Usage: %s [--seconds 10] [--output capture.wav] [--rate HZ]\n", argv[0]); return 1; }
    }
    if (seconds <= 0 || seconds > 3600 || (rate_request && rate_request != 44100 && rate_request != 48000 && rate_request != 88200 && rate_request != 96000)) return 1;
    us144_shm_mapping map;
    int err = us144_shm_map_existing(&map, rate_request != 0);
    if (err < 0) { fprintf(stderr, "Capture: %s\n", strerror(-err)); return 1; }
    us144_shm_header *s = map.hdr;
    if (rate_request) {
        us144_shm_store_u32(&s->requested_sample_rate, rate_request);
        double deadline = now() + 5;
        while (us144_shm_load_u32(&s->sample_rate) != rate_request && now() < deadline) usleep(10000);
        if (us144_shm_load_u32(&s->sample_rate) != rate_request) { fprintf(stderr, "Rate change timed out\n"); us144_shm_unmap(&map); return 1; }
    }
    /* Let USB startup/retune settle before measuring sustained throughput. */
    usleep(500000);
    uint32_t rate = us144_shm_load_u32(&s->sample_rate);
    FILE *f = output ? fopen(output, "wbx") : NULL;
    if (output && !f) { perror(output); us144_shm_unmap(&map); return 1; }
    if (f) wav_header(f, rate, 0);
    uint64_t read = us144_shm_load_u64(&s->capture_write_frames);
    uint64_t start_frames = read;
    double start = now();
    int failed = 0;
    while (now() - start < seconds) {
        uint64_t write = us144_shm_load_u64(&s->capture_write_frames);
        if (write < read || us144_shm_load_u32(&s->sample_rate) != rate) { failed = 1; break; }
        if (write - read > US144_SHM_RING_FRAMES) { lost += write - read - US144_SHM_RING_FRAMES; read = write - US144_SHM_RING_FRAMES; }
        float block[1024 * US144_SHM_CHANNELS];
        uint32_t n = us144_ring_read_capture(s, read, block, 1024);
        for (uint32_t j = 0; j < n; j++) {
            if (block[j * 4] == 0 && block[j * 4 + 1] == 0) {
                if (++zero_run > longest_zero_run) longest_zero_run = zero_run;
            } else zero_run = 0;
            for (unsigned c = 0; c < 4; c++) {
                double v = block[j * 4 + c];
                if (!isfinite(v) || fabs(v) > 1.0) { failed = 1; v = 0; }
                sum[c] += v * v;
                if (fabs(v) > peak[c]) peak[c] = fabs(v);
                nonzero[c] += v != 0;
                if (f && c < 2) {
                    int32_t sample = (int32_t)(v * 8388608.0);
                    if (sample > 8388607) sample = 8388607;
                    unsigned char b[] = {sample, sample >> 8, sample >> 16};
                    if (fwrite(b, 1, 3, f) != 3) failed = 1;
                }
            }
        }
        frames += n; read += n;
        if (!n) usleep(1000);
    }
    double elapsed = now() - start;
    uint64_t produced = us144_shm_load_u64(&s->capture_write_frames) - start_frames;
    printf("rate=%u elapsed=%.3f captured=%llu produced=%llu frames_per_second=%.1f lost=%llu\n", rate, elapsed, (unsigned long long)frames, (unsigned long long)produced, produced / elapsed, (unsigned long long)lost);
    printf("longest_digital_silence_frames=%llu duration_ms=%.3f\n",
        (unsigned long long)longest_zero_run, rate ? longest_zero_run * 1000.0 / rate : 0);
    for (unsigned c = 0; c < 4; c++) {
        double rms = frames ? sqrt(sum[c] / frames) : 0;
        printf("channel=%u rms_dbfs=%.2f peak_dbfs=%.2f nonzero=%llu/%llu\n", c + 1, rms ? 20 * log10(rms) : -INFINITY, peak[c] ? 20 * log10(peak[c]) : -INFINITY, (unsigned long long)nonzero[c], (unsigned long long)frames);
    }
    if (f) { wav_header(f, rate, (uint32_t)frames); if (ferror(f)) failed = 1; if (fclose(f)) failed = 1; }
    us144_shm_unmap(&map);
    if (!frames || lost || fabs(produced / elapsed - rate) > rate * 0.02) failed = 1;
    printf("RESULT: %s\n", failed ? "FAIL" : "PASS");
    return failed;
}
