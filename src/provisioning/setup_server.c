#include "setup_server.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "config/app_defaults.h"
#include "config/runtime_config.h"
#include "esp_http_server.h"
#include "esp_log.h"

#define POST_LIMIT 1024

static const char *TAG = "setup_server";
static httpd_handle_t server;
static setup_saved_callback_t saved_callback;
static bool wifi_setup;

static const char wifi_html[] =
"<!doctype html><html><head><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
"<title>GETLAB Wi-Fi</title><style>body{margin:0;background:#081018;color:#eef;font:16px Arial}main{max-width:520px;margin:auto;padding:24px}"
"h1{color:#35dcff}label{display:block;margin:12px 0 5px}input{box-sizing:border-box;width:100%;padding:11px;border:1px solid #386070;border-radius:7px;background:#101d27;color:#fff}"
"button{width:100%;margin-top:20px;padding:13px;border:0;border-radius:8px;background:#00bddd;color:#041018;font-weight:bold}small{color:#9bb}</style></head>"
"<body><main><h1>GETLAB</h1><p>Connect the monitor to Wi-Fi</p><form method=post action=/save>"
"<label>Wi-Fi name</label><input name=ssid maxlength=32 required autocomplete=off>"
"<label>Wi-Fi password</label><input type=password name=password maxlength=64 autocomplete=current-password>"
"<button type=submit>Connect</button><p><small>After restart, the display will show the address for Proxmox setup.</small></p>"
"</form></main></body></html>";

static const char setup_html[] =
"<!doctype html><html><head><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
"<title>GETLAB Setup</title><style>body{margin:0;background:#081018;color:#eef;font:16px Arial}main{max-width:520px;margin:auto;padding:24px}"
"h1{color:#35dcff}fieldset{border:1px solid #28495a;border-radius:12px;margin:18px 0;padding:16px}legend{color:#70e6ff}"
"label{display:block;margin:12px 0 5px}input{box-sizing:border-box;width:100%;padding:11px;border:1px solid #386070;border-radius:7px;background:#101d27;color:#fff}"
"button{width:100%;padding:13px;border:0;border-radius:8px;background:#00bddd;color:#041018;font-weight:bold}small{color:#9bb}</style></head>"
"<body><main><h1>GETLAB</h1><p>Proxmox Monitor Setup</p><form method=post action=/save>"
"<fieldset><legend>Proxmox VE</legend><label>Host, IP or URL</label><input name=host maxlength=63 required placeholder=192.168.1.10>"
"<small>You can also paste a full http:// or https:// URL.</small>"
"<label>Port</label><input type=number name=port min=1 max=65535 value=8006 required>"
"<label>Node</label><input name=node maxlength=31 value=pve required>"
"<label>API Token ID</label><input name=token_id maxlength=127 required placeholder='monitor@pve!display' autocomplete=off>"
"<label>API Token Secret</label><input type=password name=token_secret maxlength=127 required autocomplete=new-password></fieldset>"
"<button type=submit>Save and restart</button><p><small>Credentials are stored only on this device.</small></p></form></main></body></html>";

static const char success_html[] =
"<!doctype html><html><head><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
"<title>GETLAB</title><style>body{background:#081018;color:#eef;font:18px Arial;text-align:center;padding:50px}h1{color:#36e98b}</style>"
"</head><body><h1>Setup complete</h1><p>GETLAB is restarting and will connect to your network.</p></body></html>";

static int hex_value(char ch)
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    ch = (char)tolower((unsigned char)ch);
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    return -1;
}

static bool decode_value(const char *source, size_t length, char *output, size_t capacity)
{
    size_t used = 0;
    for (size_t i = 0; i < length; ++i) {
        unsigned char value = (unsigned char)source[i];
        if (value == '+') value = ' ';
        else if (value == '%') {
            if (i + 2 >= length) return false;
            int high = hex_value(source[i + 1]);
            int low = hex_value(source[i + 2]);
            if (high < 0 || low < 0) return false;
            value = (unsigned char)((high << 4) | low);
            i += 2;
        }
        if (!value || used + 1 >= capacity) return false;
        output[used++] = (char)value;
    }
    output[used] = 0;
    return true;
}

static bool form_value(const char *body, const char *name, char *output, size_t capacity)
{
    size_t name_length = strlen(name);
    const char *cursor = body;
    while (*cursor) {
        const char *end = strchr(cursor, '&');
        if (!end) end = cursor + strlen(cursor);
        const char *equals = memchr(cursor, '=', (size_t)(end - cursor));
        if (equals && (size_t)(equals - cursor) == name_length &&
            memcmp(cursor, name, name_length) == 0)
            return decode_value(equals + 1, (size_t)(end - equals - 1), output, capacity);
        cursor = *end ? end + 1 : end;
    }
    return false;
}

static esp_err_t send_html(httpd_req_t *request, const char *html);

static esp_err_t send_error(httpd_req_t *request, const char *message)
{
    httpd_resp_set_status(request, "400 Bad Request");
    httpd_resp_set_type(request, "text/plain; charset=utf-8");
    return send_html(request, message);
}

static esp_err_t send_html(httpd_req_t *request, const char *html)
{
    char chunk[256];
    size_t remaining = strlen(html);
    while (remaining) {
        size_t count = remaining < sizeof(chunk) ? remaining : sizeof(chunk);
        memcpy(chunk, html, count);
        esp_err_t err = httpd_resp_send_chunk(request, chunk, count);
        if (err != ESP_OK) return err;
        html += count;
        remaining -= count;
    }
    return httpd_resp_send_chunk(request, NULL, 0);
}

static esp_err_t root_get(httpd_req_t *request)
{
    ESP_LOGI(TAG, "GET /");
    httpd_resp_set_type(request, "text/html; charset=utf-8");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return send_html(request, wifi_setup ? wifi_html : setup_html);
}

static bool normalize_host(char *host, uint16_t *port)
{
    char *start = host;
    while (*start && isspace((unsigned char)*start)) ++start;
    if (!strncasecmp(start, "https://", 8)) start += 8;
    else if (!strncasecmp(start, "http://", 7)) start += 7;
    char *end = start + strlen(start);
    while (end > start && isspace((unsigned char)end[-1])) --end;
    char *path = strpbrk(start, "/?#");
    if (path && path < end) end = path;
    char *colon = NULL;
    for (char *cursor = start; cursor < end; ++cursor)
        if (*cursor == ':') colon = cursor;
    if (colon) {
        char port_text[6];
        size_t length = (size_t)(end - colon - 1);
        if (!length || length >= sizeof(port_text)) return false;
        memcpy(port_text, colon + 1, length);
        port_text[length] = 0;
        char *port_end = NULL;
        long parsed = strtol(port_text, &port_end, 10);
        if (!port_end || *port_end || parsed < 1 || parsed > 65535) return false;
        *port = (uint16_t)parsed;
        end = colon;
    }
    size_t length = (size_t)(end - start);
    if (!length || length >= 64) return false;
    memmove(host, start, length);
    host[length] = 0;
    return true;
}

static esp_err_t save_wifi(httpd_req_t *request, char *body)
{
    char ssid[33];
    char password[65];
    if (!form_value(body, "ssid", ssid, sizeof(ssid)) ||
        !form_value(body, "password", password, sizeof(password)))
        return send_error(request, "Missing or invalid Wi-Fi field");
    esp_err_t err = runtime_config_save_wifi(ssid, password);
    memset(password, 0, sizeof(password));
    if (err != ESP_OK) return send_error(request, "Wi-Fi password must be empty or 8..64 characters");
    httpd_resp_set_type(request, "text/html; charset=utf-8");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    esp_err_t response_err = send_html(request, success_html);
    if (saved_callback) saved_callback();
    return response_err;
}

static esp_err_t save_post(httpd_req_t *request)
{
    ESP_LOGI(TAG, "POST /save (%u bytes)", (unsigned)request->content_len);
    if (request->content_len <= 0 || request->content_len > POST_LIMIT)
        return send_error(request, "Invalid request size");
    char body[POST_LIMIT + 1];
    int received = 0;
    while (received < request->content_len) {
        int count = httpd_req_recv(request, body + received, request->content_len - received);
        if (count <= 0) return send_error(request, "Request read failed");
        received += count;
    }
    body[received] = 0;
    if (wifi_setup) return save_wifi(request, body);
    app_runtime_config_t config;
    if (runtime_config_load_wifi(&config) != ESP_OK)
        return send_error(request, "Wi-Fi profile is missing");
    char port_text[6];
    if (!form_value(body, "host", config.proxmox_host, sizeof(config.proxmox_host)) ||
        !form_value(body, "port", port_text, sizeof(port_text)) ||
        !form_value(body, "node", config.proxmox_node, sizeof(config.proxmox_node)) ||
        !form_value(body, "token_id", config.proxmox_token_id, sizeof(config.proxmox_token_id)) ||
        !form_value(body, "token_secret", config.proxmox_token_secret, sizeof(config.proxmox_token_secret)))
        return send_error(request, "Missing or invalid field");
    char *port_end = NULL;
    long port = strtol(port_text, &port_end, 10);
    if (!port_text[0] || !port_end || *port_end || port < 1 || port > 65535)
        return send_error(request, "Port must be 1..65535");
    config.proxmox_port = (uint16_t)port;
    if (!normalize_host(config.proxmox_host, &config.proxmox_port))
        return send_error(request, "Invalid Proxmox host or URL");
    char validation_error[64];
    if (!runtime_config_validate(&config, validation_error, sizeof(validation_error)))
        return send_error(request, validation_error);
    esp_err_t err = runtime_config_save(&config);
    memset(&config, 0, sizeof(config));
    memset(body, 0, sizeof(body));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Configuration save failed: %s", esp_err_to_name(err));
        return send_error(request, "Could not save configuration");
    }
    httpd_resp_set_type(request, "text/html; charset=utf-8");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    esp_err_t response_err = send_html(request, success_html);
    if (saved_callback) saved_callback();
    return response_err;
}

static esp_err_t start_server(setup_saved_callback_t callback, bool wifi_only)
{
    if (server) return ESP_ERR_INVALID_STATE;
    saved_callback = callback;
    wifi_setup = wifi_only;
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_uri_handlers = 4;
    config.stack_size = 6144;
    esp_err_t err = httpd_start(&server, &config);
    if (err != ESP_OK) return err;
    const httpd_uri_t root = {.uri = "/", .method = HTTP_GET, .handler = root_get};
    const httpd_uri_t save = {.uri = "/save", .method = HTTP_POST, .handler = save_post};
    err = httpd_register_uri_handler(server, &root);
    if (err == ESP_OK) err = httpd_register_uri_handler(server, &save);
    if (err != ESP_OK) {
        httpd_stop(server);
        server = NULL;
        return err;
    }
    ESP_LOGI(TAG, "Setup server started (%s)", wifi_only ? "Wi-Fi" : "Proxmox");
    return ESP_OK;
}

esp_err_t setup_server_start(setup_saved_callback_t callback)
{
    return start_server(callback, false);
}

esp_err_t setup_server_start_wifi(setup_saved_callback_t callback)
{
    return start_server(callback, true);
}
