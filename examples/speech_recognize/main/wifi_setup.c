#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "lwip/sockets.h"
#include "cJSON.h"
#include "net.h"
#include "wifi_setup.h"

static const char *TAG = "wifi_setup";

#define SETUP_URL "http://192.168.4.1/setup"

/* ---------- name lookups: every name is the Watcher ---------- */

static volatile bool dns_on, dns_running;

static void dns_task(void *arg)
{
    int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    struct sockaddr_in addr = { .sin_family = AF_INET, .sin_port = htons(53), .sin_addr.s_addr = htonl(INADDR_ANY) };
    struct timeval tv = { .tv_sec = 0, .tv_usec = 500000 };
    if (s < 0 || bind(s, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        ESP_LOGE(TAG, "Could not answer name lookups");
        if (s >= 0) {
            close(s);
        }
        dns_running = false;
        vTaskDelete(NULL);
    }
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    uint8_t buf[512];
    while (dns_on) {
        struct sockaddr_in from;
        socklen_t from_len = sizeof(from);
        int n = recvfrom(s, buf, sizeof(buf) - 16, 0, (struct sockaddr *)&from, &from_len);
        if (n < 12 || (buf[2] & 0x80) || buf[4] != 0 || buf[5] != 1) {
            continue;  // not a question, or not one question
        }
        int q = 12;  // skip the name
        while (q < n && buf[q] != 0) {
            q += buf[q] + 1;
        }
        if (q + 5 > n) {
            continue;
        }
        bool a = buf[q + 1] == 0 && buf[q + 2] == 1;  // type A
        int end = q + 5;
        buf[2] = 0x81 | (buf[2] & 0x01);  // an answer, recursion as asked
        buf[3] = 0x80;
        buf[6] = 0, buf[7] = a ? 1 : 0;   // answers
        buf[8] = buf[9] = buf[10] = buf[11] = 0;
        if (a) {
            const uint8_t answer[16] = { 0xC0, 0x0C, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 192, 168, 4, 1 };
            memcpy(buf + end, answer, sizeof(answer));
            end += sizeof(answer);
        }
        sendto(s, buf, end, 0, (struct sockaddr *)&from, from_len);
    }
    close(s);
    dns_running = false;
    vTaskDelete(NULL);
}

void wifi_setup_dns(bool on)
{
    dns_on = on;
    if (on && !dns_running) {
        dns_running = true;
        xTaskCreateWithCaps(dns_task, "setup_dns", 4096, NULL, 4, NULL, MALLOC_CAP_SPIRAM);
    }
}

/* ---------- the page ---------- */

// Only while setting up, and only for phones on the hotspot.
static bool from_hotspot(httpd_req_t *req)
{
    if (!net_setup_active()) {
        return false;
    }
    struct sockaddr_storage local;
    socklen_t len = sizeof(local);
    if (getsockname(httpd_req_to_sockfd(req), (struct sockaddr *)&local, &len) != 0) {
        return false;
    }
    const uint8_t *ip4;
    if (local.ss_family == AF_INET) {
        ip4 = (const uint8_t *)&((struct sockaddr_in *)&local)->sin_addr.s_addr;
    } else {
        ip4 = &((struct sockaddr_in6 *)&local)->sin6_addr.s6_addr[12];  // IPv4 in IPv6
    }
    return ip4[0] == 192 && ip4[1] == 168 && ip4[2] == 4 && ip4[3] == 1;
}

static const char PAGE[] =
    "<!doctype html><html lang=en><head><meta charset=utf-8>"
    "<meta name=viewport content='width=device-width,initial-scale=1'><title>Porthole Wi-Fi</title><style>"
    ":root{color-scheme:light dark;--bg:#f4f5f7;--card:#fff;--text:#16181d;--dim:#5d6470;--line:#d9dde3;--accent:#e53935}"
    "@media(prefers-color-scheme:dark){:root{--bg:#0f1114;--card:#1a1d22;--text:#eceef1;--dim:#9aa1ab;--line:#30353d}}"
    "body{margin:0;background:var(--bg);color:var(--text);font:17px/1.4 -apple-system,system-ui,sans-serif}"
    "main{max-width:420px;margin:0 auto;padding:28px 16px}h1{font-size:26px;margin:0 0 4px}p{color:var(--dim);margin:0 0 20px}"
    "form{background:var(--card);border-radius:16px;padding:18px;display:grid;gap:14px}"
    "label{font-size:14px;color:var(--dim);display:grid;gap:6px}"
    "select,input{font:inherit;color:inherit;background:transparent;border:1px solid var(--line);border-radius:10px;padding:12px}"
    ".row{display:flex;gap:8px;align-items:center;font-size:15px}.row input{width:20px;height:20px;padding:0}"
    "button{font:inherit;font-weight:600;border:0;border-radius:12px;padding:14px;background:var(--accent);color:#fff}"
    "button.second{background:transparent;color:var(--text);border:1px solid var(--line)}"
    "button:disabled{opacity:.5}#msg{min-height:24px;margin-top:16px;text-align:center}.ok{color:#2e9d4f}.bad{color:var(--accent)}"
    ".note{font-size:14px;color:var(--dim);margin:14px 4px 0}[hidden]{display:none!important}"
    "</style></head><body><main><h1>Wi-Fi for Porthole</h1>"
    "<p>Choose your network and type its password. It stays on the Watcher.</p>"
    "<form id=f><label id=listbox>Network<select id=net></select></label>"
    "<label class=row><input id=hidden type=checkbox>My network is hidden or not listed</label>"
    "<label id=namebox hidden>Network name<input id=name autocomplete=off autocapitalize=off></label>"
    "<label>Password<input id=pw type=password autocomplete=off autocapitalize=off></label>"
    "<label class=row><input id=show type=checkbox>Show the password</label>"
    "<button id=go>Join</button><button id=later type=button class=second>Save for later</button></form>"
    "<div id=msg></div>"
    "<p class=note>Setting up your phone's own hotspot? Your phone cannot share it while it is on this page's Wi-Fi, "
    "so tap Save for later. The Watcher joins it once you turn the hotspot on again.</p></main><script>"
    "const $=id=>document.getElementById(id);let busy=false;"
    "function opt(v,t){const o=document.createElement('option');o.value=v;o.textContent=t;return o}"
    "async function state(){return (await fetch('/setup/state',{cache:'no-store'})).json()}"
    "function hide(){const h=$('hidden').checked;$('namebox').hidden=!h;$('listbox').hidden=h}"
    "async function load(){const s=await state(),n=$('net');n.textContent='';"
    "s.networks.forEach(a=>n.append(opt(a.ssid,a.ssid+(a.locked?'':' (open)'))));"
    "if(s.chosen&&![...n.options].some(o=>o.value===s.chosen))n.prepend(opt(s.chosen,s.chosen));"
    "if(s.chosen)n.value=s.chosen;$('hidden').checked=!s.chosen||!n.options.length;hide()}"
    "$('hidden').onchange=hide;$('show').onchange=()=>$('pw').type=$('show').checked?'text':'password';"
    "function say(t,c){$('msg').textContent=t;$('msg').className=c||''}"
    "function chosen(){return $('hidden').checked?$('name').value.trim():$('net').value}"
    "async function send(save){if(busy)return;const ssid=chosen();"
    "if(!ssid){say('Choose a network first.','bad');return}busy=true;$('go').disabled=$('later').disabled=true;"
    "say(save?'Saving '+ssid+'...':'Joining '+ssid+'...');"
    "try{await fetch('/setup/join',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({ssid,password:$('pw').value,save})});"
    "for(let i=0;i<40;i++){await new Promise(r=>setTimeout(r,1000));const s=await state();"
    "if(s.join==='done'||s.join==='saved'){say(s.message+' You can close this page.','ok');return}"
    "if(s.join==='failed'){say(s.message+' Check the password, or tap Save for later.','bad');break}}}"
    "catch(x){say('The Watcher stopped answering. If it worked, you can close this page.','bad')}"
    "busy=false;$('go').disabled=$('later').disabled=false}"
    "$('f').onsubmit=e=>{e.preventDefault();send(false)};$('later').onclick=()=>send(true);load()"
    "</script></body></html>";

static esp_err_t get_page(httpd_req_t *req)
{
    if (!from_hotspot(req)) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, NULL);
    }
    net_setup_page_seen();
    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, PAGE, sizeof(PAGE) - 1);
}

static esp_err_t get_state(httpd_req_t *req)
{
    if (!from_hotspot(req)) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, NULL);
    }
    net_setup_page_seen();
    char hotspot[33], pass[16], chosen[33], message[120];
    net_setup_info(hotspot, sizeof(hotspot), pass, sizeof(pass), chosen, sizeof(chosen));
    net_join_state_t js = net_join_state(message, sizeof(message));
    net_ap_t *aps = heap_caps_malloc(NET_SCAN_MAX * sizeof(net_ap_t), MALLOC_CAP_SPIRAM);
    int n = aps ? net_scan_results(aps, NET_SCAN_MAX) : 0;

    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "chosen", chosen);
    static const char *const names[] = { "none", "trying", "done", "failed", "saved" };
    cJSON_AddStringToObject(o, "join", names[js]);
    cJSON_AddStringToObject(o, "message", message);
    cJSON *list = cJSON_AddArrayToObject(o, "networks");
    for (int i = 0; i < n; i++) {
        cJSON *a = cJSON_CreateObject();
        cJSON_AddStringToObject(a, "ssid", aps[i].ssid);
        cJSON_AddBoolToObject(a, "locked", aps[i].locked);
        cJSON_AddNumberToObject(a, "rssi", aps[i].rssi);
        cJSON_AddItemToArray(list, a);
    }
    heap_caps_free(aps);
    char *s = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = httpd_resp_sendstr(req, s ? s : "{}");
    cJSON_free(s);
    return err;
}

static esp_err_t post_join(httpd_req_t *req)
{
    if (!from_hotspot(req)) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, NULL);
    }
    char body[256] = "";
    int got = 0;
    while (got < (int)sizeof(body) - 1 && got < (int)req->content_len) {
        int r = httpd_req_recv(req, body + got, sizeof(body) - 1 - got);
        if (r <= 0) {
            break;
        }
        got += r;
    }
    body[got] = '\0';
    cJSON *j = cJSON_Parse(body);
    memset(body, 0, sizeof(body));
    const char *ssid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "ssid"));
    const char *pw = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "password"));
    bool save = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(j, "save"));
    bool ok = ssid && ssid[0] && strlen(ssid) <= 32 && (!pw || strlen(pw) <= 64);
    if (ok && save) {
        ESP_LOGI(TAG, "The phone saved a network for later");
        net_save(ssid, pw ? pw : "");
    } else if (ok) {
        ESP_LOGI(TAG, "The phone asked to join a network");
        net_join(ssid, pw ? pw : "");
    }
    if (pw) {
        memset((char *)pw, 0, strlen(pw));
    }
    cJSON_Delete(j);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, ok ? "{\"ok\":true}" : "{\"ok\":false}");
}

// Anything else, such as a phone checking for a sign in page, goes to the page.
static esp_err_t not_found(httpd_req_t *req, httpd_err_code_t err)
{
    if (!from_hotspot(req)) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, NULL);
    }
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", SETUP_URL);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, NULL, 0);
}

void wifi_setup_register(httpd_handle_t server)
{
    const httpd_uri_t routes[] = {
        { .uri = "/setup", .method = HTTP_GET, .handler = get_page },
        { .uri = "/setup/state", .method = HTTP_GET, .handler = get_state },
        { .uri = "/setup/join", .method = HTTP_POST, .handler = post_join },
    };
    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); i++) {
        httpd_register_uri_handler(server, &routes[i]);
    }
    httpd_register_err_handler(server, HTTPD_404_NOT_FOUND, not_found);
}
