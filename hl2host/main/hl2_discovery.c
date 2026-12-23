#include "hl2_discovery.h"

#include <errno.h>
#include <string.h>
#include <sys/time.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "lwip/sockets.h"

static const char *TAG = "hl2_disc";

static void send_to(int sock, uint32_t addr, const uint8_t *pkt, size_t len)
{
    struct sockaddr_in dst = {
        .sin_family = AF_INET,
        .sin_port = htons(HL2_UDP_PORT),
        .sin_addr.s_addr = addr,
    };
    if (sendto(sock, pkt, len, 0, (struct sockaddr *)&dst, sizeof(dst)) < 0) {
        ESP_LOGW(TAG, "sendto %s failed: errno %d", inet_ntoa(dst.sin_addr), errno);
    }
}

esp_err_t hl2_discover(uint32_t subnet_bcast, int timeout_ms, hl2_radio_t *out)
{
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        ESP_LOGE(TAG, "socket failed: errno %d", errno);
        return ESP_FAIL;
    }
    int on = 1;
    setsockopt(sock, SOL_SOCKET, SO_BROADCAST, &on, sizeof(on));

    uint8_t pkt[HL2_DISCOVERY_REQUEST_LEN];
    size_t len = hl2_build_discovery_request(pkt, sizeof(pkt));
    send_to(sock, htonl(INADDR_BROADCAST), pkt, len);
    if (subnet_bcast != 0 && subnet_bcast != htonl(INADDR_BROADCAST)) {
        send_to(sock, subnet_bcast, pkt, len);
    }

    esp_err_t result = ESP_ERR_TIMEOUT;
    int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    uint8_t buf[128];
    for (;;) {
        int64_t left_us = deadline - esp_timer_get_time();
        if (left_us <= 0) {
            break;
        }
        struct timeval tv = {.tv_sec = left_us / 1000000, .tv_usec = left_us % 1000000};
        setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

        struct sockaddr_in from;
        socklen_t from_len = sizeof(from);
        int n = recvfrom(sock, buf, sizeof(buf), 0, (struct sockaddr *)&from, &from_len);
        if (n < 0) {
            if (errno != EAGAIN && errno != EWOULDBLOCK) {
                ESP_LOGW(TAG, "recvfrom failed: errno %d", errno);
            }
            break;
        }
        if (hl2_parse_discovery_reply(buf, (size_t)n, &out->info)) {
            out->ip = from.sin_addr.s_addr;
            result = ESP_OK;
            break;
        }
        // Not a discovery reply (stray traffic on our port): keep waiting.
    }
    close(sock);
    return result;
}
