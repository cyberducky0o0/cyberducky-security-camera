#include "web_config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_http_server.h"
#include "esp_log.h"
#include "settings.h"

static const char *TAG = "web_config";

#define MAX_BODY_LEN 256

static const char INDEX_HTML[] =
    "<!doctype html><html><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<title>ESP32-CAM settings</title><style>"
    "body{font-family:sans-serif;max-width:420px;margin:1em auto;padding:0 1em;background:#111;color:#eee}"
    "label{display:block;margin:.9em 0 .2em}select,input[type=range]{width:100%}"
    "button{margin-top:1.5em;padding:.5em 1em}#msg{color:#f88;min-height:1.2em}"
    "</style></head><body><h2>ESP32-CAM</h2>"
    "<p>Video and the face appear on the device's LCD only.</p><div id='f'></div>"
    "<button onclick=\"send('reset=1')\">Reset to defaults</button><p id='msg'></p>"
    "<script>"
    "const S=[{h:'Robot'},"
    "{k:'mode',l:'Display mode',o:['Camera','Face','Face + motion tracking']},"
    "{k:'eye_color',l:'Eye color',o:['Blue','Green','Amber','Red','Purple','Cyan']},"
    "{h:'Display'},"
    "{k:'rotation',l:'Rotation',o:['0','90','180','270']},"
    "{k:'mirror',l:'Mirror',b:1},{k:'invert',l:'Invert colors',b:1},"
    "{h:'Camera'},"
    "{k:'brightness',l:'Brightness',r:1},{k:'contrast',l:'Contrast',r:1},"
    "{k:'saturation',l:'Saturation',r:1},{k:'ae_level',l:'Exposure',r:1},"
    "{k:'hmirror',l:'Mirror horizontally',b:1},{k:'vflip',l:'Flip vertically',b:1},"
    "{k:'special_effect',l:'Effect',o:['None','Negative','Grayscale','Red tint','Green tint','Blue tint','Sepia']},"
    "{k:'wb_mode',l:'White balance',o:['Auto','Sunny','Cloudy','Office','Home']}];"
    "const H={'X-Config':'1','Content-Type':'application/x-www-form-urlencoded'};"
    "const f=document.getElementById('f'),m=document.getElementById('msg');"
    "for(const s of S){if(s.h){f.append(Object.assign(document.createElement('h3'),{textContent:s.h}));continue}"
    "const l=document.createElement('label'),t=document.createElement('span');t.textContent=s.l;"
    "let e;if(s.o){e=document.createElement('select');"
    "s.o.forEach((n,i)=>e.add(new Option(n,i)))}"
    "else{e=document.createElement('input');if(s.b)e.type='checkbox';"
    "else{e.type='range';e.min=-2;e.max=2;e.step=1}}"
    "e.id=s.k;if(s.r)e.oninput=()=>t.textContent=s.l+': '+e.value;"
    "e.onchange=()=>send(s.k+'='+(s.b?(e.checked?1:0):e.value));"
    "l.append(t,e);f.append(l)}"
    "function show(d){for(const s of S){if(!s.k)continue;const e=document.getElementById(s.k);"
    "if(s.b)e.checked=!!d[s.k];else e.value=d[s.k];"
    "if(s.r)e.previousSibling.textContent=s.l+': '+d[s.k]}}"
    "async function send(b){try{const r=await fetch('/api/settings',{method:'POST',headers:H,body:b});"
    "if(!r.ok)throw new Error(await r.text());show(await r.json());m.textContent=''}"
    "catch(x){m.textContent='Error: '+x.message}}"
    "fetch('/api/settings').then(r=>r.json()).then(show);"
    "</script></body></html>";

static esp_err_t send_settings_json(httpd_req_t *req)
{
    app_settings_t s;
    char json[320];

    settings_get(&s);
    snprintf(json, sizeof(json),
             "{\"rotation\":%u,\"mirror\":%d,\"invert\":%d,"
             "\"brightness\":%d,\"contrast\":%d,\"saturation\":%d,\"ae_level\":%d,"
             "\"hmirror\":%d,\"vflip\":%d,\"special_effect\":%u,\"wb_mode\":%u,"
             "\"mode\":%u,\"eye_color\":%u}",
             s.rotation, s.mirror, s.invert,
             s.brightness, s.contrast, s.saturation, s.ae_level,
             s.hmirror, s.vflip, s.special_effect, s.wb_mode,
             s.mode, s.eye_color);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, json, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t root_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_send(req, INDEX_HTML, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t get_settings_handler(httpd_req_t *req)
{
    return send_settings_json(req);
}

/* Returns 0 if the key is absent, 1 if parsed into *out, -1 if invalid. */
static int parse_field(const char *body, const char *key, int min, int max, int *out)
{
    char value[8];
    if (httpd_query_key_value(body, key, value, sizeof(value)) != ESP_OK) {
        return 0;
    }
    char *end = NULL;
    long v = strtol(value, &end, 10);
    if (end == value || *end != '\0' || v < min || v > max) {
        return -1;
    }
    *out = (int)v;
    return 1;
}

static esp_err_t post_settings_handler(httpd_req_t *req)
{
    /* A custom header forces a CORS preflight, so other websites cannot change settings. */
    if (httpd_req_get_hdr_value_len(req, "X-Config") == 0) {
        httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Missing X-Config header");
        return ESP_FAIL;
    }
    if (req->content_len == 0 || req->content_len >= MAX_BODY_LEN) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid body size");
        return ESP_FAIL;
    }

    char body[MAX_BODY_LEN];
    size_t received = 0;
    while (received < req->content_len) {
        int n = httpd_req_recv(req, body + received, req->content_len - received);
        if (n <= 0) {
            return ESP_FAIL;
        }
        received += n;
    }
    body[received] = '\0';

    app_settings_t s;
    char reset[4];
    if (httpd_query_key_value(body, "reset", reset, sizeof(reset)) == ESP_OK) {
        settings_defaults(&s);
        settings_set(&s);
        return send_settings_json(req);
    }

    settings_get(&s);

    static const struct {
        const char *key;
        int min, max;
        size_t offset;
        size_t size;
        bool is_bool;
    } fields[] = {
        {"rotation", 0, 3, offsetof(app_settings_t, rotation), sizeof(uint8_t), false},
        {"mirror", 0, 1, offsetof(app_settings_t, mirror), sizeof(bool), true},
        {"invert", 0, 1, offsetof(app_settings_t, invert), sizeof(bool), true},
        {"brightness", -2, 2, offsetof(app_settings_t, brightness), sizeof(int8_t), false},
        {"contrast", -2, 2, offsetof(app_settings_t, contrast), sizeof(int8_t), false},
        {"saturation", -2, 2, offsetof(app_settings_t, saturation), sizeof(int8_t), false},
        {"ae_level", -2, 2, offsetof(app_settings_t, ae_level), sizeof(int8_t), false},
        {"hmirror", 0, 1, offsetof(app_settings_t, hmirror), sizeof(bool), true},
        {"vflip", 0, 1, offsetof(app_settings_t, vflip), sizeof(bool), true},
        {"special_effect", 0, 6, offsetof(app_settings_t, special_effect), sizeof(uint8_t), false},
        {"wb_mode", 0, 4, offsetof(app_settings_t, wb_mode), sizeof(uint8_t), false},
        {"mode", 0, 2, offsetof(app_settings_t, mode), sizeof(uint8_t), false},
        {"eye_color", 0, SETTINGS_EYE_COLORS - 1, offsetof(app_settings_t, eye_color), sizeof(uint8_t), false},
    };

    int changed = 0;
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
        int value;
        int rc = parse_field(body, fields[i].key, fields[i].min, fields[i].max, &value);
        if (rc < 0) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid value");
            return ESP_FAIL;
        }
        if (rc == 0) {
            continue;
        }
        if (fields[i].size == sizeof(int8_t) && fields[i].min < 0) {
            *((int8_t *)((char *)&s + fields[i].offset)) = (int8_t)value;
        } else if (fields[i].is_bool) {
            *((bool *)((char *)&s + fields[i].offset)) = value != 0;
        } else {
            *((uint8_t *)((char *)&s + fields[i].offset)) = (uint8_t)value;
        }
        changed++;
    }

    if (!changed) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "No known settings");
        return ESP_FAIL;
    }

    settings_set(&s);
    return send_settings_json(req);
}

esp_err_t web_config_start(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_open_sockets = 4; /* the live view server on port 81 shares the lwIP socket pool */
    httpd_handle_t server = NULL;

    esp_err_t err = httpd_start(&server, &config);
    if (err != ESP_OK) {
        return err;
    }

    const httpd_uri_t uris[] = {
        {.uri = "/", .method = HTTP_GET, .handler = root_handler},
        {.uri = "/api/settings", .method = HTTP_GET, .handler = get_settings_handler},
        {.uri = "/api/settings", .method = HTTP_POST, .handler = post_settings_handler},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        err = httpd_register_uri_handler(server, &uris[i]);
        if (err != ESP_OK) {
            httpd_stop(server);
            return err;
        }
    }

    ESP_LOGI(TAG, "Settings server started on port 80");
    return ESP_OK;
}
