#include "webui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct webui_callbacks g_cb;

static const char k_page[] =
"<!doctype html><html><head><meta charset=\"utf-8\">"
"<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
"<title>D1s AirDrop</title>"
"<style>body{font-family:system-ui,sans-serif;margin:2rem;max-width:760px}"
"button{padding:.5rem 1rem}li{margin:.4rem 0}.ok{color:#087f23}.err{color:#b00020}"
"</style></head><body><h1>D1s AirDrop</h1>"
"<p>Send a file to a nearby Apple device.</p>"
"<h2>Devices</h2><ul id=\"peers\"><li>Scanning...</li></ul>"
"<h2>Send from PC</h2><input id=\"file\" type=\"file\"> "
"<button id=\"send\">Send</button><p id=\"status\"></p>"
"<script>let sel=null;"
"async function peers(){try{const r=await fetch('/api/peers');const a=await r.json();"
"const ul=document.getElementById('peers');ul.innerHTML='';"
"if(!a.length){ul.innerHTML='<li>No Apple devices yet</li>';return;}"
"for(const p of a){const li=document.createElement('li');"
"li.textContent=p.name+' ('+p.addr+') '+p.rssi+' dBm';"
"li.style.cursor='pointer';li.onclick=()=>{sel=p.addr;"
"for(const c of ul.children)c.style.fontWeight='normal';li.style.fontWeight='bold';};"
"ul.appendChild(li);}}catch(e){}}"
"peers();setInterval(peers,2000);"
"document.getElementById('send').onclick=async()=>{"
"const f=document.getElementById('file').files[0];const st=document.getElementById('status');"
"if(!sel){st.textContent='Pick a device first';st.className='err';return;}"
"if(!f){st.textContent='Pick a file first';st.className='err';return;}"
"st.textContent='Sending '+f.name+'...';st.className='';"
"const r=await fetch('/api/send?peer='+encodeURIComponent(sel)+'&name='+encodeURIComponent(f.name),"
"{method:'POST',headers:{'Content-Type':'application/octet-stream'},body:f});"
"if(r.ok){st.textContent='Sent '+f.name;st.className='ok';}"
"else{st.textContent='Send failed ('+r.status+')';st.className='err';}};"
"</script></body></html>";

static const char *status_text(int status)
{
    switch (status) {
    case 200: return "OK";
    case 400: return "Bad Request";
    case 404: return "Not Found";
    case 411: return "Length Required";
    case 413: return "Payload Too Large";
    case 500: return "Internal Server Error";
    default: return "Error";
    }
}

static size_t http_resp(uint8_t *resp, size_t cap, int status,
                        const char *ctype, const void *body, size_t blen)
{
    char head[256];
    int n = snprintf(head, sizeof(head),
                     "HTTP/1.1 %d %s\r\nContent-Type: %s\r\n"
                     "Content-Length: %zu\r\nConnection: close\r\n"
                     "Cache-Control: no-store\r\n\r\n",
                     status, status_text(status), ctype, blen);
    if (n < 0 || (size_t)n + blen > cap)
        return 0;
    memcpy(resp, head, (size_t)n);
    if (blen)
        memcpy(resp + n, body, blen);
    return (size_t)n + blen;
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int parse_mac(const char *s, uint8_t out[6])
{
    if (!s)
        return -1;
    if (strlen(s) == 17) {
        for (int i = 0; i < 6; i++) {
            int hi = hexval(s[i * 3]);
            int lo = hexval(s[i * 3 + 1]);
            if (hi < 0 || lo < 0)
                return -1;
            out[i] = (uint8_t)((hi << 4) | lo);
            if (i < 5 && s[i * 3 + 2] != ':')
                return -1;
        }
        return 0;
    }
    if (strlen(s) == 12) {
        for (int i = 0; i < 6; i++) {
            int hi = hexval(s[i * 2]);
            int lo = hexval(s[i * 2 + 1]);
            if (hi < 0 || lo < 0)
                return -1;
            out[i] = (uint8_t)((hi << 4) | lo);
        }
        return 0;
    }
    return -1;
}

static void url_decode(const char *src, size_t slen, char *dst, size_t cap)
{
    size_t o = 0;
    for (size_t i = 0; i < slen && o + 1 < cap; i++) {
        if (src[i] == '%' && i + 2 < slen) {
            int hi = hexval(src[i + 1]);
            int lo = hexval(src[i + 2]);
            if (hi >= 0 && lo >= 0) {
                dst[o++] = (char)((hi << 4) | lo);
                i += 2;
                continue;
            }
        }
        dst[o++] = src[i] == '+' ? ' ' : src[i];
    }
    dst[o] = 0;
}

static int query_param(const char *query, const char *key, char *out,
                       size_t cap)
{
    size_t kl = strlen(key);
    const char *p = query;
    while (p && *p) {
        const char *amp = strchr(p, '&');
        size_t seg = amp ? (size_t)(amp - p) : strlen(p);
        if (seg > kl && memcmp(p, key, kl) == 0 && p[kl] == '=') {
            url_decode(p + kl + 1, seg - kl - 1, out, cap);
            return 0;
        }
        p = amp ? amp + 1 : NULL;
    }
    return -1;
}

int webui_parse_send_target(const char *target, uint8_t peer[6], char *name,
                            size_t name_cap)
{
    if (!target || !peer || !name || name_cap == 0)
        return -1;
    const char *q = strchr(target, '?');
    if (!q)
        return -1;
    q++;
    char peer_s[32] = { 0 };
    char name_s[256] = { 0 };
    if (query_param(q, "peer", peer_s, sizeof(peer_s)) ||
        query_param(q, "name", name_s, sizeof(name_s)) ||
        parse_mac(peer_s, peer) || !name_s[0])
        return -1;
    size_t n = strlen(name_s);
    if (n >= name_cap)
        n = name_cap - 1;
    memcpy(name, name_s, n);
    name[n] = 0;
    return 0;
}

int webui_has_send_path(void)
{
    return g_cb.on_send_path != NULL;
}

int webui_dispatch_send_path(const char *target, const char *path,
                             uint64_t size)
{
    uint8_t peer[6];
    char name[256];
    if (!g_cb.on_send_path || !path || !target ||
        webui_parse_send_target(target, peer, name, sizeof(name)) != 0)
        return -1;
    return g_cb.on_send_path(peer, name, path, size);
}

static size_t build_peers_json(uint8_t *body, size_t cap)
{
    struct webui_peer peers[WEBUI_MAX_PEERS];
    int n = 0;
    if (g_cb.get_peers)
        n = g_cb.get_peers(peers, WEBUI_MAX_PEERS);
    if (n < 0)
        n = 0;
    if (n > WEBUI_MAX_PEERS)
        n = WEBUI_MAX_PEERS;
    size_t p = 0;
    if (cap < 4)
        return 0;
    p += (size_t)snprintf((char *)body + p, cap - p, "[");
    for (int i = 0; i < n && p < cap; i++) {
        char name[160];
        size_t o = 0;
        const char *nm = peers[i].name[0] ? peers[i].name : "Apple Device";
        for (size_t j = 0; nm[j] && o + 7 < sizeof(name); j++) {
            unsigned char c = (unsigned char)nm[j];
            if (c == '"' || c == '\\') {
                name[o++] = '\\';
                name[o++] = (char)c;
            } else if (c < 0x20) {
                continue;
            } else {
                name[o++] = (char)c;
            }
        }
        name[o] = 0;
        p += (size_t)snprintf((char *)body + p, cap - p,
                              "%s{\"addr\":\"%02x:%02x:%02x:%02x:%02x:%02x\","
                              "\"name\":\"%s\",\"port\":%u,\"rssi\":%d}",
                              i ? "," : "", peers[i].addr[0], peers[i].addr[1],
                              peers[i].addr[2], peers[i].addr[3],
                              peers[i].addr[4], peers[i].addr[5], name,
                              peers[i].port, (int)peers[i].rssi);
    }
    p += (size_t)snprintf((char *)body + p, cap - p, "]");
    return p < cap ? p : 0;
}

int webui_init(const struct webui_callbacks *cb)
{
    memset(&g_cb, 0, sizeof(g_cb));
    if (cb)
        g_cb = *cb;
    return 0;
}

int webui_handle_http(const void *req, size_t len, void *resp, size_t cap,
                      size_t *resp_len)
{
    if (!req || !resp || !resp_len || len < 16 || cap < 64)
        return -1;
    const char *r = req;
    size_t hdr_end = 0;
    for (size_t i = 0; i + 4 <= len; i++) {
        if (memcmp(&r[i], "\r\n\r\n", 4) == 0) {
            hdr_end = i + 4;
            break;
        }
    }
    if (!hdr_end)
        return -1;
    char method[8] = { 0 };
    char target[512] = { 0 };
    if (sscanf(r, "%7s %511s", method, target) != 2)
        return -1;
    char original_target[512];
    memcpy(original_target, target, sizeof(original_target));
    char *query = strchr(target, '?');
    if (query)
        *query++ = 0;
    const void *body = r + hdr_end;
    size_t body_len = len - hdr_end;

    if (strcmp(method, "GET") == 0 && strcmp(target, "/") == 0) {
        *resp_len = http_resp(resp, cap, 200, "text/html; charset=utf-8",
                              k_page, sizeof(k_page) - 1);
        return *resp_len ? 0 : -1;
    }
    if (strcmp(method, "GET") == 0 &&
        (strcmp(target, "/api/peers") == 0 ||
         strcmp(target, "/api/status") == 0)) {
        uint8_t json[4096];
        size_t n = build_peers_json(json, sizeof(json));
        if (!n)
            return -1;
        *resp_len = http_resp(resp, cap, 200, "application/json", json, n);
        return *resp_len ? 0 : -1;
    }
    if (strcmp(method, "POST") == 0 && strcmp(target, "/api/send") == 0) {
        uint8_t peer[6];
        char name[256];
        if (!query ||
            webui_parse_send_target(original_target, peer, name,
                                    sizeof(name)) != 0) {
            *resp_len = http_resp(resp, cap, 400, "application/json",
                                  "{\"ok\":false}", 11);
            return *resp_len ? 0 : -1;
        }
        if (body_len == 0) {
            *resp_len = http_resp(resp, cap, 400, "application/json",
                                  "{\"ok\":false}", 11);
            return *resp_len ? 0 : -1;
        }
        int rc = g_cb.on_send ? g_cb.on_send(peer, name, body, body_len) : -1;
        if (rc != 0) {
            *resp_len = http_resp(resp, cap, 500, "application/json",
                                  "{\"ok\":false}", 11);
            return *resp_len ? 0 : -1;
        }
        *resp_len = http_resp(resp, cap, 200, "application/json",
                              "{\"ok\":true}", 11);
        return *resp_len ? 0 : -1;
    }
    *resp_len = http_resp(resp, cap, 404, "text/plain", "not found", 9);
    return *resp_len ? 0 : -1;
}
