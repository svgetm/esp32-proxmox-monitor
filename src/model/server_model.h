#pragma once

#include <stdbool.h>
#include <stdint.h>

#define NETWORK_HISTORY_POINTS 60
#define NETWORK_RX_VALID 1
#define NETWORK_TX_VALID 2

typedef enum {
    SERVER_CONFIG,
    SERVER_WIFI,
    SERVER_TIME,
    SERVER_CONNECTING,
    SERVER_ONLINE,
    SERVER_STALE,
    SERVER_OFFLINE,
} server_state_t;

typedef struct {
    server_state_t state;
    char node[32];
    char host[64];
    char wifi_ssid[33];
    char ip[16];
    float cpu_percent;
    uint64_t ram_used;
    uint64_t ram_total;
    uint64_t root_used;
    uint64_t root_total;
    uint64_t uptime_seconds;
    float load_one;
    unsigned vm_running, vm_total;
    unsigned ct_running, ct_total;
    float net_rx_bytes_s, net_tx_bytes_s;
    bool net_available;
    bool net_rx_available, net_tx_available;
    float net_rx_history[NETWORK_HISTORY_POINTS];
    float net_tx_history[NETWORK_HISTORY_POINTS];
    uint8_t net_history_valid[NETWORK_HISTORY_POINTS];
    uint8_t net_history_count;
    int wifi_rssi;
    int api_latency_ms;
    int64_t last_update_us;
    unsigned failures;
    uint32_t version;
} server_model_t;

void server_model_init(void);
void server_model_get(server_model_t *out);
void server_model_publish(const server_model_t *value);
