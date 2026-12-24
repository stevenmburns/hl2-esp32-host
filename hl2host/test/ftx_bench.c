#define _POSIX_C_SOURCE 200809L
// FT8 decoder benchmark: how close does ftx_rx get to WSJT-X?
//
//   ftx_bench recordings DIR [MIN_RECALL]
//       Decodes every DIR/*.wav (12 kHz mono, one 15 s slot each, as in
//       ft8_lib's test/wav) after resampling to our 8 kHz, and compares with
//       the WSJT-X decodes in the matching .txt. Reports recall (share of
//       WSJT-X's messages we also decode), extra decodes, and how our DT and
//       SNR differ from WSJT-X's. Exits 1 if recall < MIN_RECALL (percent).
//
//   ftx_bench iq FILE.iq DIR
//       The same comparison, but through the full receive chain: FILE.iq is
//       ftx_mkiq's 48 kHz I/Q of DIR's recordings (in sorted name order),
//       run through ssb_rx's digital passband before decoding.
//
//   ftx_bench sweep [TRIALS]
//       Decode rate of one synthetic message in white noise against SNR.
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fir_design.h"
#include "ftx_demod.h"
#include "ftx_rx.h"
#include "ftx_synth.h"
#include "ssb_rx.h"

#define RATE 8000
#define CAPTURE_S 14.0    // what the firmware hands over per FT8 slot
#define CAPTURE_FT4_S 6.5 // and per FT4 slot

static float audio[12000 * 16];
static ftx_decode_t dec[FTX_MAX_DECODES];

// ---- WAV --------------------------------------------------------------------

// Load 16-bit PCM mono; returns samples (malloc'd) and sets *n and *rate.
static float *load_wav(const char *path, int *n, int *rate)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return NULL;
    }
    unsigned char h[12];
    float *out = NULL;
    int channels = 0, bits = 0;
    *rate = 0;
    if (fread(h, 1, 12, f) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) {
        goto done;
    }
    for (;;) {
        unsigned char ch[8];
        if (fread(ch, 1, 8, f) != 8) {
            goto done;
        }
        unsigned len = ch[4] | ch[5] << 8 | ch[6] << 16 | (unsigned)ch[7] << 24;
        if (!memcmp(ch, "fmt ", 4)) {
            unsigned char fmt[16];
            if (len < 16 || fread(fmt, 1, 16, f) != 16) {
                goto done;
            }
            channels = fmt[2] | fmt[3] << 8;
            *rate = fmt[4] | fmt[5] << 8 | fmt[6] << 16 | fmt[7] << 24;
            bits = fmt[14] | fmt[15] << 8;
            fseek(f, (long)(len - 16), SEEK_CUR);
        } else if (!memcmp(ch, "data", 4)) {
            if (channels != 1 || bits != 16) {
                goto done;
            }
            int count = (int)(len / 2);
            out = malloc(sizeof(float) * (size_t)count);
            for (int i = 0; i < count; i++) {
                unsigned char s[2];
                if (fread(s, 1, 2, f) != 2) {
                    count = i;
                    break;
                }
                out[i] = (float)(int16_t)(s[0] | s[1] << 8) / 32768.0f;
            }
            *n = count;
            goto done;
        } else {
            fseek(f, (long)(len + (len & 1)), SEEK_CUR);
        }
    }
done:
    fclose(f);
    return out;
}

// 12 kHz -> 8 kHz: up 2, lowpass at 3.7 kHz, down 3.
#define RS_TAPS 241
static int resample_12k_to_8k(const float *x, int n, float *y, int cap)
{
    static float h[RS_TAPS];
    static int ready;
    if (!ready) {
        fir_lowpass(h, RS_TAPS, 3700.0 / 24000.0, 0.1102 * (90.0 - 8.7));
        ready = 1;
    }
    int m = 0;
    for (int j = 0; 3 * j < 2 * n && m < cap; j++, m++) {
        int c = 3 * j; // index at 24 kHz
        double acc = 0.0;
        for (int k = 0; k < RS_TAPS; k++) {
            int u = c - k + RS_TAPS / 2; // centred, so no delay
            if (u >= 0 && (u & 1) == 0 && u / 2 < n) {
                acc += h[k] * x[u / 2];
            }
        }
        y[m] = (float)(2.0 * acc);
    }
    return m;
}

// ---- Recordings -------------------------------------------------------------

typedef struct {
    char text[FTX_TEXT_LEN];
    float snr, dt;
} ref_t;

// WSJT-X line: "110115   6  0.9 1234 ~  GJ0KYZ RK9AX MO05", sometimes with
// a country name after a CQ. As ft8_lib's test runner does, only the first
// three words are compared, and hashed callsigns as "<...>".
static void normalise(char *text)
{
    char out[FTX_TEXT_LEN] = "";
    char *save = NULL;
    int words = 0;
    for (char *w = strtok_r(text, " ", &save); w && words < 3; w = strtok_r(NULL, " ", &save), words++) {
        if (out[0]) {
            strncat(out, " ", sizeof(out) - strlen(out) - 1);
        }
        strncat(out, w[0] == '<' ? "<...>" : w, sizeof(out) - strlen(out) - 1);
    }
    strcpy(text, out);
}

static int load_ref(const char *path, ref_t *ref, int cap)
{
    FILE *f = fopen(path, "r");
    if (!f) {
        return -1;
    }
    char line[256];
    int n = 0;
    while (n < cap && fgets(line, sizeof(line), f)) {
        int t, snr, freq, off = 0;
        float dt;
        char mark; // WSJT-X marks FT8 decodes '~' and FT4 decodes '+'
        if (sscanf(line, "%d %d %f %d %c %n", &t, &snr, &dt, &freq, &mark, &off) < 5 || off == 0 ||
            (mark != '~' && mark != '+')) {
            continue;
        }
        char *msg = line + off;
        msg[strcspn(msg, "\r\n")] = '\0';
        snprintf(ref[n].text, sizeof(ref[n].text), "%s", msg);
        normalise(ref[n].text);
        ref[n].snr = (float)snr;
        ref[n].dt = dt;
        n++;
    }
    fclose(f);
    return n;
}

static int cmp_str(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static int recordings(const char *dir, double min_recall, const char *iq_path)
{
    DIR *d = opendir(dir);
    if (!d) {
        perror(dir);
        return 2;
    }
    char *names[512];
    int n_names = 0;
    struct dirent *e;
    while ((e = readdir(d)) && n_names < 512) {
        size_t l = strlen(e->d_name);
        if (l > 4 && !strcmp(e->d_name + l - 4, ".wav")) {
            names[n_names++] = strdup(e->d_name);
        }
    }
    closedir(d);
    qsort(names, (size_t)n_names, sizeof(names[0]), cmp_str);

    // FTX_BENCH_NATIVE=1 decodes at the recordings' 12 kHz, to see what
    // our 8 kHz costs.
    const int native = getenv("FTX_BENCH_NATIVE") != NULL;
    // FTX_BENCH_FT4=1: the recordings are FT4 slots (audio only, not with an
    // I/Q file).
    const ftx_proto_t proto = getenv("FTX_BENCH_FT4") ? FTX_FT4 : FTX_FT8;
    const double cap_s = proto == FTX_FT4 ? CAPTURE_FT4_S : CAPTURE_S;
    if (proto == FTX_FT4 && iq_path) {
        fprintf(stderr, "FT4 with an I/Q file is not supported\n");
        return 2;
    }
    ftx_rx_t *rx = ftx_rx_create(native ? 12000 : RATE);
    if (getenv("FTX_BENCH_DEMOD")) {
        ftx_rx_set_demod(rx, atoi(getenv("FTX_BENCH_DEMOD")));
    }
    if (getenv("FTX_BENCH_METRIC")) {
        ftx_demod_set_metric(atoi(getenv("FTX_BENCH_METRIC")),
                             getenv("FTX_BENCH_SCALE") ? (float)atof(getenv("FTX_BENCH_SCALE")) : 1.0f);
    }
    if (getenv("FTX_BENCH_OSD")) { // depth,pairs,max_dist
        int depth = 0, pairs = 0;
        float mx = 1.0f;
        sscanf(getenv("FTX_BENCH_OSD"), "%d,%d,%f", &depth, &pairs, &mx);
        ftx_demod_set_osd(depth, pairs, mx);
    }
    if (getenv("FTX_BENCH_AP")) { // max_dist
        ftx_rx_set_ap(rx, true);
        ftx_demod_set_ap((float)atof(getenv("FTX_BENCH_AP")));
    }
    if (getenv("FTX_BENCH_SEARCH")) {
        ftx_demod_set_search(atoi(getenv("FTX_BENCH_SEARCH")));
    }
    if (getenv("FTX_BENCH_PASSES")) {
        ftx_rx_set_passes(rx, atoi(getenv("FTX_BENCH_PASSES")));
    }
    FILE *iqf = iq_path ? fopen(iq_path, "rb") : NULL;
    if (iq_path && !iqf) {
        perror(iq_path);
        return 2;
    }
    static float iqbuf[2 * 48000 * 15];
    static int32_t iq24[2 * 48000 * 15];
    int total = 0, found = 0, extra = 0, files = 0, ap_hit = 0, ap_extra = 0;
    double ddt = 0, ddt2 = 0, dsnr = 0, dsnr2 = 0;
    int n_cmp = 0;
    for (int i = 0; i < n_names; i++) {
        char path[1024];
        snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
        // Only recordings with WSJT-X results count (ftx_mkiq is given the
        // same list, so its slots are numbered the same way).
        char txt[1024];
        snprintf(txt, sizeof(txt), "%.*s.txt", (int)strlen(path) - 4, path);
        static ref_t ref[256];
        int n_ref = load_ref(txt, ref, 256);
        if (n_ref < 0) {
            continue;
        }
        int slot_i = files;
        int n12 = 0, rate = 0;
        float *x = load_wav(path, &n12, &rate);
        if (!x || rate != 12000) {
            fprintf(stderr, "%s: not 12 kHz 16-bit mono\n", path);
            free(x);
            files++;
            continue;
        }
        int n8;
        if (iqf) {
            // Slot i of the I/Q file, through the digital passband.
            if (fseek(iqf, (long)slot_i * (long)sizeof(iqbuf), SEEK_SET) != 0 ||
                fread(iqbuf, sizeof(iqbuf), 1, iqf) != 1) {
                fprintf(stderr, "%s: no slot %d\n", iq_path, slot_i);
                free(x);
                break;
            }
            for (int k = 0; k < 2 * 48000 * 15; k++) {
                iq24[k] = (int32_t)lrintf(iqbuf[k] * 8388607.0f);
            }
            static ssb_rx_t srx;
            ssb_rx_init(&srx, SSB_USB, 100.0f, 3100.0f);
            n8 = ssb_rx_process(&srx, iq24, (int)(CAPTURE_S * 48000), audio, (int)(sizeof(audio) / sizeof(audio[0])));
        } else if (native) {
            n8 = n12 < (int)(cap_s * 12000) ? n12 : (int)(cap_s * 12000);
            memcpy(audio, x, sizeof(float) * (size_t)n8);
        } else {
            n8 = resample_12k_to_8k(x, n12, audio, (int)(cap_s * RATE));
        }
        free(x);
        int n = ftx_rx_decode(rx, proto, audio, n8, dec, FTX_MAX_DECODES, NULL);
        int hit = 0;
        for (int k = 0; k < n; k++) {
            normalise(dec[k].text);
            int match = -1;
            for (int r = 0; r < n_ref && match < 0; r++) {
                if (!strcmp(ref[r].text, dec[k].text)) {
                    match = r;
                }
            }
            if (match < 0) {
                extra++;
                ap_extra += dec[k].ap;
                printf("  %s extra: %s%s\n", names[i], dec[k].text, dec[k].ap ? " (a priori)" : "");
                continue;
            }
            hit++;
            ap_hit += dec[k].ap;
            if (getenv("FTX_BENCH_VERBOSE")) {
                printf("  snr ours %+6.1f wsjtx %+4.0f  freq %6.1f  dt %+5.2f  %s\n", dec[k].snr_db, ref[match].snr,
                       dec[k].freq_hz, dec[k].dt_s, dec[k].text);
            }
            double a = dec[k].dt_s - ref[match].dt, b = dec[k].snr_db - ref[match].snr;
            ddt += a, ddt2 += a * a, dsnr += b, dsnr2 += b * b;
            n_cmp++;
        }
        printf("%s: %d / %d\n", names[i], hit, n_ref);
        total += n_ref;
        found += hit;
        files++;
    }
    for (int i = 0; i < n_names; i++) {
        free(names[i]);
    }
    if (iqf) {
        fclose(iqf);
    }
    ftx_rx_free(rx);
    double recall = total ? 100.0 * found / total : 0.0;
    printf("\n%d recordings: WSJT-X %d, ours %d (recall %.1f%%), extra %d\n", files, total, found, recall, extra);
#ifdef FTX_DEMOD_PROFILE
    {
        const ftx_demod_prof_t *p = &ftx_demod_prof;
        printf("demod per slot: %.1f loads, %.1f calls, %.1f BP, %.1f OSD runs\n", (double)p->loads / files,
               (double)p->calls / files, (double)p->bp_runs / files, (double)p->osd_runs / files);
    }
#endif
    if (ap_hit || ap_extra) {
        printf("a priori: %d decodes WSJT-X also has, %d it has not\n", ap_hit, ap_extra);
    }
    if (n_cmp > 1) {
        double mdt = ddt / n_cmp, msnr = dsnr / n_cmp;
        printf("DT  ours - WSJT-X: mean %+.3f s, sd %.3f s\n", mdt, sqrt(ddt2 / n_cmp - mdt * mdt));
        printf("SNR ours - WSJT-X: mean %+.2f dB, sd %.2f dB\n", msnr, sqrt(dsnr2 / n_cmp - msnr * msnr));
    }
    if (files == 0) {
        return 2;
    }
    return recall + 1e-9 < min_recall ? 1 : 0;
}

// ---- Sweep ------------------------------------------------------------------

static int sweep(int trials)
{
    ftx_rx_t *rx = ftx_rx_create(RATE);
    const char *texts[] = {"CQ K1ABC FN42", "K1ABC W9XYZ EN37", "W9XYZ K1ABC -15", "W9XYZ K1ABC RR73",
                           "CQ DX G4ABC IO91"};
    const int n = (int)(CAPTURE_S * RATE);
    const double noise_pow = 1e-3;
    printf("SNR(dB)  decoded  SNR reported (mean)\n");
    for (int snr = -10; snr >= -26; snr--) {
        int ok = 0;
        double rep = 0.0;
        synth_rng_t r = {.s = 1000u + (uint64_t)(-snr)};
        for (int t = 0; t < trials; t++) {
            double sd = sqrt(noise_pow);
            for (int i = 0; i < n; i++) {
                audio[i] = (float)(sd * synth_gauss(&r));
            }
            synth_msg_t m = {FTX_FT8, texts[t % 5], 300.0 + 2400.0 * synth_uniform(&r),
                             -0.4 + 0.8 * synth_uniform(&r), snr};
            synth_add_audio(audio, n, RATE, &m, noise_pow);
            int nd = ftx_rx_decode(rx, FTX_FT8, audio, n, dec, FTX_MAX_DECODES, NULL);
            for (int k = 0; k < nd; k++) {
                if (!strcmp(dec[k].text, m.text)) {
                    ok++;
                    rep += dec[k].snr_db;
                    break;
                }
            }
        }
        printf("%6d   %3d%%     %s", snr, 100 * ok / trials, ok ? "" : "-\n");
        if (ok) {
            printf("%+.1f\n", rep / ok);
        }
    }
    ftx_rx_free(rx);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc >= 3 && !strcmp(argv[1], "recordings")) {
        return recordings(argv[2], argc >= 4 ? atof(argv[3]) : 0.0, NULL);
    }
    if (argc >= 4 && !strcmp(argv[1], "iq")) {
        return recordings(argv[3], 0.0, argv[2]);
    }
    if (argc >= 2 && !strcmp(argv[1], "sweep")) {
        return sweep(argc >= 3 ? atoi(argv[2]) : 20);
    }
    fprintf(stderr, "usage: ftx_bench recordings DIR [MIN_RECALL] | iq FILE.iq DIR | sweep [TRIALS]\n");
    return 2;
}
