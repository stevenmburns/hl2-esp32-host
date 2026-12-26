#include "hl2_stream.h"

#include <errno.h>
#include <math.h>
#include <string.h>
#include <sys/time.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "lwip/sockets.h"

static const char *TAG = "hl2_stream";

#define RX_TIMEOUT_MS 100
#define LOST_AFTER_MS 2000
#define N_RX 1
#define START_RETRY_MS 250 // START is one UDP packet: resend until data flows
#define N_REGS 4           // registers sent round-robin, two per EP2 packet

static const uint32_t RATE_HZ[] = {48000, 96000, 192000, 384000};

typedef struct {
    int sock;
    struct sockaddr_in dst;
    uint32_t tx_seq;
    int cc_slot;
    hl2_cc_t regs[N_REGS];
    uint32_t sent, send_errors;
    int last_errno;
} link_t;

static void send_ep2(link_t *l)
{
    static uint8_t pkt[HL2_DATA_PACKET_LEN];
    hl2_cc_t two[2];
    for (int i = 0; i < 2; i++) {
        two[i] = l->regs[l->cc_slot];
        l->cc_slot = (l->cc_slot + 1) % N_REGS;
    }
    hl2_build_ep2(pkt, sizeof(pkt), l->tx_seq++, two, false, NULL);
    if (sendto(l->sock, pkt, sizeof(pkt), 0, (struct sockaddr *)&l->dst, sizeof(l->dst)) < 0) {
        l->send_errors++;
        l->last_errno = errno;
    } else {
        l->sent++;
    }
}

static void send_start(link_t *l, bool run)
{
    uint8_t pkt[HL2_START_PACKET_LEN];
    hl2_build_start(pkt, sizeof(pkt), run);
    sendto(l->sock, pkt, sizeof(pkt), 0, (struct sockaddr *)&l->dst, sizeof(l->dst));
}

// Running signal statistics for the once-a-second report.
typedef struct {
    double power;      // sum |z|^2, z normalised to full scale
    double dot_re, dot_im; // sum z[n] * conj(z[n-1]): its angle gives the mean frequency
    float prev_i, prev_q;
    bool have_prev;
    uint32_t n;
} sigstats_t;

static void stats_add(sigstats_t *s, const int32_t *iq, int n)
{
    const float k = 1.0f / 8388608.0f;
    for (int j = 0; j < n; j++) {
        float i = iq[2 * j] * k, q = iq[2 * j + 1] * k;
        s->power += (double)(i * i + q * q);
        if (s->have_prev) {
            s->dot_re += (double)(i * s->prev_i + q * s->prev_q);
            s->dot_im += (double)(q * s->prev_i - i * s->prev_q);
        }
        s->prev_i = i;
        s->prev_q = q;
        s->have_prev = true;
    }
    s->n += n;
}

esp_err_t hl2_stream_run(const hl2_radio_t *radio, const hl2_stream_cfg_t *cfg)
{
    link_t l = {.dst = {.sin_family = AF_INET, .sin_port = htons(HL2_UDP_PORT), .sin_addr.s_addr = radio->ip}};
    l.regs[0] = (hl2_cc_t){HL2_REG_CONFIG, hl2_cc_config(cfg->rate, N_RX, true)};
    uint32_t freq_hz = cfg->get_freq_hz();
    l.regs[1] = (hl2_cc_t){HL2_REG_RX1_FREQ, freq_hz};
    l.regs[2] = (hl2_cc_t){HL2_REG_TX_FREQ, freq_hz};
    l.regs[3] = (hl2_cc_t){HL2_REG_LNA, hl2_cc_lna(cfg->get_lna_db())};
    uint32_t rate_hz = RATE_HZ[cfg->rate];
    // One EP2 per EP6 at 48 kHz; at higher RX rates EP6 arrives faster than
    // the radio consumes 48 kHz TX samples, so send proportionally fewer.
    uint32_t ep6_per_ep2 = rate_hz / 48000;

    l.sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (l.sock < 0) {
        ESP_LOGE(TAG, "socket failed: errno %d", errno);
        return ESP_FAIL;
    }
    struct timeval tv = {.tv_sec = 0, .tv_usec = RX_TIMEOUT_MS * 1000};
    setsockopt(l.sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    // Configure first (a full round of registers), then start.
    for (int i = 0; i < N_REGS; i++) {
        send_ep2(&l);
    }
    send_start(&l, true);
    ESP_LOGI(TAG, "streaming requested: %lu Hz, RX %lu Hz", (unsigned long)rate_hz,
             (unsigned long)freq_hz);

    static uint8_t buf[1500];
    static int32_t iq[2 * 2 * 63 * N_RX];
    hl2_seq_t seq = {0};
    sigstats_t st = {0};
    uint32_t bad = 0, ep6_since_ep2 = 0, last_packets = 0, last_lost = 0, last_sent = 0, last_late = 0;
    uint32_t starts = 1;
    bool streaming = false;
    int64_t t_last_rx = esp_timer_get_time(), t_report = t_last_rx, t_start = t_last_rx;
    esp_err_t result = ESP_OK;

    for (;;) {
        struct sockaddr_in from;
        socklen_t from_len = sizeof(from);
        int n = recvfrom(l.sock, buf, sizeof(buf), 0, (struct sockaddr *)&from, &from_len);
        int64_t now = esp_timer_get_time();
        if (n > 0 && from.sin_addr.s_addr == radio->ip) {
            hl2_ep6_t h;
            if (hl2_parse_ep6(buf, (size_t)n, N_RX, &h, iq, sizeof(iq) / sizeof(iq[0]))) {
                t_last_rx = now;
                if (!streaming) {
                    streaming = true;
                    ESP_LOGI(TAG, "data flowing after %lu START packet(s)", (unsigned long)starts);
                    if (cfg->on_streaming) {
                        cfg->on_streaming();
                    }
                }
                uint32_t expected = seq.next, resets = seq.resets;
                hl2_seq_update(&seq, h.seq);
                if (seq.resets != resets) {
                    ESP_LOGW(TAG, "sequence restarted: expected %lu, got %lu", (unsigned long)expected,
                             (unsigned long)h.seq);
                }
                stats_add(&st, iq, h.n_samples);
                if (cfg->on_iq) {
                    cfg->on_iq(iq, h.n_samples);
                }
                if (++ep6_since_ep2 >= ep6_per_ep2) {
                    ep6_since_ep2 = 0;
                    // The register round-robin carries a new frequency or gain
                    // within two EP2 packets (about 3 ms).
                    freq_hz = cfg->get_freq_hz();
                    l.regs[1].data = l.regs[2].data = freq_hz;
                    l.regs[3].data = hl2_cc_lna(cfg->get_lna_db());
                    send_ep2(&l);
                }
            } else {
                bad++;
            }
        } else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
            ESP_LOGE(TAG, "recvfrom failed: errno %d", errno);
            result = ESP_FAIL;
            break;
        }

        if (!streaming && now - t_start > START_RETRY_MS * 1000) {
            send_start(&l, true);
            starts++;
            t_start = now;
        }

        if (now - t_last_rx > LOST_AFTER_MS * 1000) {
            ESP_LOGW(TAG, "no EP6 data for %d ms; giving up so the caller rediscovers", LOST_AFTER_MS);
            result = ESP_ERR_TIMEOUT;
            break;
        }

        if (now - t_report >= 1000000) {
            float dt = (now - t_report) / 1e6f;
            uint32_t pk = seq.packets - last_packets;
            float dbfs = st.n ? 10.0f * log10f((float)(st.power / st.n) + 1e-20f) : -999.0f;
            float freq = atan2f((float)st.dot_im, (float)st.dot_re) * rate_hz / (2.0f * (float)M_PI);
            ESP_LOGI(TAG,
                     "EP6 %.0f pkt/s (%.0f samp/s)  lost %ld (total %lu)  late %lu  resets %lu  bad %lu  "
                     "EP2 %.0f pkt/s err %lu (errno %d)  signal %.1f dBFS @ %+.0f Hz",
                     pk / dt, pk * 2 * hl2_ep6_samples_per_frame(N_RX) / dt,
                     (long)(int32_t)(seq.lost - last_lost), (unsigned long)seq.lost,
                     (unsigned long)(seq.late - last_late), (unsigned long)seq.resets, (unsigned long)bad,
                     (l.sent - last_sent) / dt, (unsigned long)l.send_errors, l.last_errno, dbfs, freq);
            if (cfg->on_stats) {
                const hl2_stream_stats_t out = {
                    .pkt_per_s = pk / dt,
                    .lost = (int32_t)(seq.lost - last_lost) > 0 ? seq.lost - last_lost : 0,
                    .dbfs = dbfs,
                    .freq_hz = freq,
                };
                cfg->on_stats(&out);
            }
            last_packets = seq.packets;
            last_lost = seq.lost;
            last_sent = l.sent;
            last_late = seq.late;
            st = (sigstats_t){0};
            t_report = now;
        }
    }

    send_start(&l, false);
    close(l.sock);
    return result;
}
