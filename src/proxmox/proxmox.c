#include "proxmox.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "cJSON.h"
#include "config/app_defaults.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"

#define RESPONSE_CAPACITY 16384

static const char *TAG = "proxmox";
static char response[RESPONSE_CAPACITY];
static size_t response_len;

typedef enum {
    RRD_FIND_DATA,
    RRD_EXPECT_COLON,
    RRD_EXPECT_ARRAY,
    RRD_IN_ARRAY,
    RRD_IN_SAMPLE,
    RRD_DONE,
} rrd_parse_state_t;

typedef struct {
    int64_t time;
    float rx, tx;
    uint8_t valid;
} rrd_history_sample_t;

typedef struct {
    rrd_parse_state_t state;
    char sample[2048];
    size_t sample_len;
    size_t response_bytes;
    unsigned samples_parsed;
    unsigned samples_too_large;
    int64_t selected_time;
    double netin;
    double netout;
    bool has_netin;
    bool has_netout;
    bool sample_overflow;
    bool in_string;
    bool escaped;
    unsigned depth;
    unsigned key_pos;
    rrd_history_sample_t history[NETWORK_HISTORY_POINTS];
    unsigned history_count;
} rrd_parser_t;

static rrd_parser_t rrd;
static bool reading_rrd;

static void store_rrd_history(int64_t time, double rx, double tx, uint8_t valid)
{
    unsigned pos = 0;
    while (pos < rrd.history_count && rrd.history[pos].time < time) ++pos;
    if (pos < rrd.history_count && rrd.history[pos].time == time) {
        rrd.history[pos] = (rrd_history_sample_t){time, (float)rx, (float)tx, valid};
        return;
    }
    if (rrd.history_count == NETWORK_HISTORY_POINTS) {
        if (pos == 0) return;
        memmove(rrd.history, rrd.history + 1,
                (rrd.history_count - 1) * sizeof(rrd.history[0]));
        --rrd.history_count;
        --pos;
    }
    memmove(rrd.history + pos + 1, rrd.history + pos,
            (rrd.history_count - pos) * sizeof(rrd.history[0]));
    rrd.history[pos] = (rrd_history_sample_t){time, (float)rx, (float)tx, valid};
    ++rrd.history_count;
}

static void parse_rrd_sample(void)
{
    if (rrd.sample_overflow) {
        ++rrd.samples_too_large;
        return;
    }
    rrd.sample[rrd.sample_len] = 0;
    cJSON *sample = cJSON_Parse(rrd.sample);
    if (!cJSON_IsObject(sample)) {
        cJSON_Delete(sample);
        return;
    }
    ++rrd.samples_parsed;
    const cJSON *time = cJSON_GetObjectItemCaseSensitive(sample, "time");
    const cJSON *rx = cJSON_GetObjectItemCaseSensitive(sample, "netin");
    const cJSON *tx = cJSON_GetObjectItemCaseSensitive(sample, "netout");
    bool has_rx = cJSON_IsNumber(rx) && isfinite(rx->valuedouble) && rx->valuedouble >= 0;
    bool has_tx = cJSON_IsNumber(tx) && isfinite(tx->valuedouble) && tx->valuedouble >= 0;
    if (cJSON_IsNumber(time) && isfinite(time->valuedouble) && (has_rx || has_tx))
        store_rrd_history((int64_t)time->valuedouble,
                          has_rx ? rx->valuedouble : 0, has_tx ? tx->valuedouble : 0,
                          (has_rx ? NETWORK_RX_VALID : 0) | (has_tx ? NETWORK_TX_VALID : 0));
    if (cJSON_IsNumber(time) && isfinite(time->valuedouble) &&
        (has_rx || has_tx) && time->valuedouble >= rrd.selected_time) {
        rrd.selected_time = (int64_t)time->valuedouble;
        rrd.netin = has_rx ? rx->valuedouble : 0;
        rrd.netout = has_tx ? tx->valuedouble : 0;
        rrd.has_netin = has_rx;
        rrd.has_netout = has_tx;
    }
    cJSON_Delete(sample);
}

static void parse_rrd_chunk(const char *bytes, size_t length)
{
    static const char data_key[] = "\"data\"";
    rrd.response_bytes += length;
    for (size_t i = 0; i < length; ++i) {
        char ch = bytes[i];
        switch (rrd.state) {
        case RRD_FIND_DATA:
            rrd.key_pos = ch == data_key[rrd.key_pos] ? rrd.key_pos + 1 : ch == '"' ? 1 : 0;
            if (rrd.key_pos == sizeof(data_key) - 1) rrd.state = RRD_EXPECT_COLON;
            break;
        case RRD_EXPECT_COLON:
            if (ch == ':') rrd.state = RRD_EXPECT_ARRAY;
            else if (ch != ' ' && ch != '\r' && ch != '\n' && ch != '\t') rrd.state = RRD_DONE;
            break;
        case RRD_EXPECT_ARRAY:
            if (ch == '[') rrd.state = RRD_IN_ARRAY;
            else if (ch != ' ' && ch != '\r' && ch != '\n' && ch != '\t') rrd.state = RRD_DONE;
            break;
        case RRD_IN_ARRAY:
            if (ch == ']') rrd.state = RRD_DONE;
            else if (ch == '{') {
                rrd.state = RRD_IN_SAMPLE;
                rrd.sample_len = 0;
                rrd.sample_overflow = false;
                rrd.in_string = false;
                rrd.escaped = false;
                rrd.depth = 1;
                rrd.sample[rrd.sample_len++] = ch;
            }
            break;
        case RRD_IN_SAMPLE:
            if (rrd.sample_len + 1 < sizeof(rrd.sample)) rrd.sample[rrd.sample_len++] = ch;
            else rrd.sample_overflow = true;
            if (rrd.in_string) {
                if (rrd.escaped) rrd.escaped = false;
                else if (ch == '\\') rrd.escaped = true;
                else if (ch == '"') rrd.in_string = false;
            } else if (ch == '"') rrd.in_string = true;
            else if (ch == '{') ++rrd.depth;
            else if (ch == '}' && --rrd.depth == 0) {
                parse_rrd_sample();
                rrd.state = RRD_IN_ARRAY;
            }
            break;
        case RRD_DONE:
            break;
        }
    }
}

bool proxmox_configured(const app_runtime_config_t *config)
{
    return config && runtime_config_validate(config, NULL, 0) &&
           (!PROXMOX_TLS_VERIFY || PROXMOX_CA_PEM[0]);
}

static esp_err_t on_http_event(esp_http_client_event_t *event)
{
    if (event->event_id != HTTP_EVENT_ON_DATA) return ESP_OK;
    if (reading_rrd) {
        parse_rrd_chunk(event->data, event->data_len);
        return ESP_OK;
    }
    if (response_len + event->data_len >= sizeof(response)) return ESP_ERR_NO_MEM;
    memcpy(response + response_len, event->data, event->data_len);
    response_len += event->data_len;
    response[response_len] = 0;
    return ESP_OK;
}

static cJSON *request_data(esp_http_client_handle_t client,
                           const app_runtime_config_t *config, const char *path)
{
    char url[256];
    int length = snprintf(url, sizeof(url), "https://%s:%d/api2/json/nodes/%s/%s",
                          config->proxmox_host, config->proxmox_port,
                          config->proxmox_node, path);
    if (length < 0 || length >= sizeof(url)) return NULL;
    response_len = 0;
    response[0] = 0;
    esp_err_t err = esp_http_client_set_url(client, url);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "GET %s: cannot set URL: %s", path, esp_err_to_name(err));
        return NULL;
    }
    ESP_LOGI(TAG, "GET %s: connecting to %s:%u", path, config->proxmox_host,
             config->proxmox_port);
    err = esp_http_client_perform(client);
    if (err != ESP_OK) {
        int tls_error = 0;
        int tls_flags = 0;
        esp_http_client_get_and_clear_last_tls_error(client, &tls_error, &tls_flags);
        ESP_LOGW(TAG, "GET %s failed: HTTP %d, %s, socket errno=%d, TLS=%d, flags=%d",
                 path, esp_http_client_get_status_code(client), esp_err_to_name(err), esp_http_client_get_errno(client),
                 tls_error, tls_flags);
        return NULL;
    }
    int status = esp_http_client_get_status_code(client);
    ESP_LOGI(TAG, "GET %s: HTTP %d, %u bytes", path, status, (unsigned)response_len);
    if (status != 200) {
        ESP_LOGW(TAG, "GET %s: HTTP %d", path, status);
        return NULL;
    }
    cJSON *root = cJSON_Parse(response);
    if (!root) {
        ESP_LOGW(TAG, "Invalid JSON from %s (%u bytes)", path, (unsigned)response_len);
        return NULL;
    }
    cJSON *data = cJSON_DetachItemFromObjectCaseSensitive(root, "data");
    cJSON_Delete(root);
    if (!data) ESP_LOGW(TAG, "No data field in %s", path);
    return data;
}

static double number(const cJSON *object, const char *key)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, key);
    return cJSON_IsNumber(item) ? item->valuedouble : 0.0;
}

static bool parse_status(cJSON *data, server_model_t *result)
{
    const cJSON *memory = cJSON_GetObjectItemCaseSensitive(data, "memory");
    const cJSON *rootfs = cJSON_GetObjectItemCaseSensitive(data, "rootfs");
    const cJSON *cpu = cJSON_GetObjectItemCaseSensitive(data, "cpu");
    if (!cJSON_IsObject(data) || !cJSON_IsNumber(cpu) ||
        !cJSON_IsObject(memory) || !cJSON_IsObject(rootfs) ||
        number(memory, "total") <= 0) return false;

    result->cpu_percent = cpu->valuedouble * 100.0;
    result->ram_used = (uint64_t)number(memory, "used");
    result->ram_total = (uint64_t)number(memory, "total");
    result->root_used = (uint64_t)number(rootfs, "used");
    result->root_total = (uint64_t)number(rootfs, "total");
    result->uptime_seconds = (uint64_t)number(data, "uptime");
    const cJSON *loadavg = cJSON_GetObjectItemCaseSensitive(data, "loadavg");
    const cJSON *first = cJSON_GetArrayItem(loadavg, 0);
    result->load_one = cJSON_IsString(first) ? strtof(first->valuestring, NULL) :
                       cJSON_IsNumber(first) ? first->valuedouble : 0;
    return true;
}

static bool parse_guests(cJSON *data, unsigned *total, unsigned *running)
{
    if (!cJSON_IsArray(data)) return false;
    *total = *running = 0;
    const cJSON *item = NULL;
    cJSON_ArrayForEach(item, data) {
        const cJSON *status = cJSON_GetObjectItemCaseSensitive(item, "status");
        if (!cJSON_IsString(status)) continue;
        ++*total;
        if (strcmp(status->valuestring, "running") == 0) ++*running;
    }
    return true;
}

static void format_network_rate(double bytes_s, char *out, size_t size)
{
    if (bytes_s >= 1000000000.0) snprintf(out, size, "%.1f GB/s", bytes_s / 1000000000.0);
    else if (bytes_s >= 1000000.0) snprintf(out, size, "%.1f MB/s", bytes_s / 1000000.0);
    else if (bytes_s >= 1000.0) snprintf(out, size, "%.1f KB/s", bytes_s / 1000.0);
    else snprintf(out, size, "%.0f B/s", bytes_s);
}

static void request_network(esp_http_client_handle_t client,
                            const app_runtime_config_t *config, server_model_t *result)
{
    char url[256];
    int length = snprintf(url, sizeof(url), "https://%s:%d/api2/json/nodes/%s/rrddata?timeframe=hour&cf=AVERAGE",
                          config->proxmox_host, config->proxmox_port,
                          config->proxmox_node);
    result->net_available = false;
    result->net_rx_available = false;
    result->net_tx_available = false;
    result->net_history_count = 0;
    if (length < 0 || length >= sizeof(url)) {
        ESP_LOGE(TAG, "RRD URL is too long");
        return;
    }
    memset(&rrd, 0, sizeof(rrd));
    esp_err_t err = esp_http_client_set_url(client, url);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "RRD cannot set URL: %s", esp_err_to_name(err));
        return;
    }
    reading_rrd = true;
    err = esp_http_client_perform(client);
    reading_rrd = false;
    int status = esp_http_client_get_status_code(client);
    ESP_LOGI(TAG, "RRD HTTP %d: %u bytes, %u samples parsed",
             status, (unsigned)rrd.response_bytes, rrd.samples_parsed);
    if (err != ESP_OK || status != 200) {
        ESP_LOGW(TAG, "RRD request failed: %s, HTTP %d", esp_err_to_name(err), status);
        return;
    }
    if (rrd.samples_too_large)
        ESP_LOGW(TAG, "RRD skipped %u oversized samples", rrd.samples_too_large);
    if (!rrd.has_netin && !rrd.has_netout) {
        ESP_LOGW(TAG, "RRD has no numeric netin/netout sample");
        return;
    }
    result->net_rx_available = rrd.has_netin;
    result->net_tx_available = rrd.has_netout;
    result->net_available = true;
    result->net_rx_bytes_s = rrd.has_netin ? (float)rrd.netin : 0;
    result->net_tx_bytes_s = rrd.has_netout ? (float)rrd.netout : 0;
    result->net_history_count = rrd.history_count;
    for (unsigned i = 0; i < rrd.history_count; ++i) {
        result->net_rx_history[i] = rrd.history[i].rx;
        result->net_tx_history[i] = rrd.history[i].tx;
        result->net_history_valid[i] = rrd.history[i].valid;
    }
    char rx_rate[32] = "N/A";
    char tx_rate[32] = "N/A";
    char rx_raw[32] = "N/A";
    char tx_raw[32] = "N/A";
    if (rrd.has_netin) format_network_rate(rrd.netin, rx_rate, sizeof(rx_rate));
    if (rrd.has_netout) format_network_rate(rrd.netout, tx_rate, sizeof(tx_rate));
    if (rrd.has_netin) snprintf(rx_raw, sizeof(rx_raw), "%.3f", rrd.netin);
    if (rrd.has_netout) snprintf(tx_raw, sizeof(tx_raw), "%.3f", rrd.netout);
    ESP_LOGI(TAG, "RRD sample time=%lld: raw netin=%s netout=%s B/s; RX %s, TX %s",
             (long long)rrd.selected_time, rx_raw, tx_raw, rx_rate, tx_rate);
}

esp_err_t proxmox_fetch(const app_runtime_config_t *runtime, server_model_t *result,
                        bool include_network)
{
    if (!result || !proxmox_configured(runtime)) return ESP_ERR_INVALID_STATE;
    char auth[512];
    int len = snprintf(auth, sizeof(auth), "PVEAPIToken=%s=%s",
                       runtime->proxmox_token_id, runtime->proxmox_token_secret);
    if (len < 0 || len >= sizeof(auth)) return ESP_ERR_INVALID_SIZE;
    esp_http_client_config_t config = {
        .host = runtime->proxmox_host,
        .path = "/",
        .port = runtime->proxmox_port,
        .transport_type = HTTP_TRANSPORT_OVER_SSL,
        .cert_pem = PROXMOX_TLS_VERIFY ? PROXMOX_CA_PEM : NULL,
        .common_name = PROXMOX_TLS_VERIFY && PROXMOX_CERT_NAME[0] ? PROXMOX_CERT_NAME : NULL,
        .skip_cert_common_name_check = !PROXMOX_TLS_VERIFY,
        .event_handler = on_http_event,
        .timeout_ms = 5000,
        .buffer_size = 1024,
        .keep_alive_enable = true,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) {
        ESP_LOGE(TAG, "Could not initialize HTTPS client");
        return ESP_FAIL;
    }
    esp_err_t err = esp_http_client_set_header(client, "Authorization", auth);
    if (err != ESP_OK) goto done;
    err = esp_http_client_set_header(client, "Accept", "application/json");
    if (err != ESP_OK) goto done;
    int64_t started = esp_timer_get_time();
    cJSON *data = request_data(client, runtime, "status");
    if (!data) { err = ESP_FAIL; goto done; }
    bool valid = parse_status(data, result);
    cJSON_Delete(data);
    if (!valid) { ESP_LOGW(TAG, "Missing node status fields"); err = ESP_FAIL; goto done; }

    data = request_data(client, runtime, "qemu");
    if (!data) { err = ESP_FAIL; goto done; }
    valid = parse_guests(data, &result->vm_total, &result->vm_running);
    cJSON_Delete(data);
    if (!valid) { err = ESP_FAIL; goto done; }

    data = request_data(client, runtime, "lxc");
    if (!data) { err = ESP_FAIL; goto done; }
    valid = parse_guests(data, &result->ct_total, &result->ct_running);
    cJSON_Delete(data);
    if (!valid) { err = ESP_FAIL; goto done; }

    if (include_network) {
        request_network(client, runtime, result);
    }
    result->api_latency_ms = (int)((esp_timer_get_time() - started) / 1000);
    err = ESP_OK;
done:
    esp_http_client_cleanup(client);
    return err;
}
