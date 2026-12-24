#include "ftx_log.h"

#include <stdio.h>
#include <string.h>

void ftx_log_init(ftx_log_t *log, ftx_log_entry_t *storage, int cap)
{
    memset(storage, 0, sizeof(*storage) * (size_t)cap);
    log->e = storage;
    log->cap = cap;
    log->next_seq = 1;
}

void ftx_log_add(ftx_log_t *log, int64_t slot_utc, ftx_proto_t proto, uint32_t dial_hz, const ftx_decode_t *d)
{
    ftx_log_entry_t *e = &log->e[log->next_seq % (uint32_t)log->cap];
    e->seq = log->next_seq++;
    e->slot_utc = slot_utc;
    e->dial_hz = dial_hz;
    e->snr_db = d->snr_db;
    e->dt_s = d->dt_s;
    e->freq_hz = d->freq_hz;
    e->proto = (uint8_t)proto;
    e->ap = d->ap;
    snprintf(e->text, sizeof(e->text), "%s", d->text);
}

// The message as a JSON string body: quotes and backslashes escaped, any
// control character dropped (decoded text has none, but be safe).
static void json_text(const char *s, char *out, size_t cap)
{
    size_t n = 0;
    for (; *s && n + 3 < cap; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') {
            out[n++] = '\\';
            out[n++] = (char)c;
        } else if (c >= 0x20 && c < 0x7f) {
            out[n++] = (char)c;
        }
    }
    out[n] = '\0';
}

int ftx_log_json(const ftx_log_t *log, uint32_t since, char *buf, int cap)
{
    const uint32_t newest = log->next_seq - 1;
    // The oldest entry still held.
    const uint32_t oldest = newest >= (uint32_t)log->cap ? newest - (uint32_t)log->cap + 1 : 1;
    uint32_t from = since + 1 > oldest ? since + 1 : oldest;
    // Room kept for the closing part, whose numbers are written at the end.
    const char *tail_fmt = "],\"last\":%lu,\"more\":%s}";
    const int tail_max = 40;
    if (cap < 16 + tail_max) {
        return -1;
    }
    int n = snprintf(buf, (size_t)cap, "{\"decodes\":[");
    uint32_t last = since > newest ? newest : since;
    bool more = false;
    for (uint32_t s = from; s <= newest && s != 0; s++) {
        const ftx_log_entry_t *e = &log->e[s % (uint32_t)log->cap];
        char text[2 * FTX_TEXT_LEN];
        json_text(e->text, text, sizeof(text));
        char item[256];
        int len = snprintf(item, sizeof(item),
                           "%s{\"seq\":%lu,\"t\":%lld,\"proto\":\"%s\",\"dial\":%lu,\"snr\":%d,\"dt\":%.1f,"
                           "\"freq\":%d,\"ap\":%s,\"text\":\"%s\"}",
                           s == from ? "" : ",", (unsigned long)e->seq, (long long)e->slot_utc,
                           e->proto == FTX_FT4 ? "FT4" : "FT8", (unsigned long)e->dial_hz,
                           (int)(e->snr_db < 0 ? e->snr_db - 0.5f : e->snr_db + 0.5f), (double)e->dt_s,
                           (int)(e->freq_hz + 0.5f), e->ap ? "true" : "false", text);
        if (n + len + tail_max >= cap) {
            more = true;
            break;
        }
        memcpy(buf + n, item, (size_t)len + 1);
        n += len;
        last = s;
    }
    n += snprintf(buf + n, (size_t)(cap - n), tail_fmt, (unsigned long)last, more ? "true" : "false");
    return n;
}
