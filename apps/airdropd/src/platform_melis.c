#include "platform.h"
#include "opendrop_tls.h"

#include <stdio.h>
#include <string.h>
#include <time.h>
#include <rtthread.h>

#if defined(RTL8822CS_DRIVER)
static char g_save_dir[512] = "/ram/airdrop";
#else
static char g_save_dir[512] = "/mnt/E/airdrop";
#endif
static char g_iface[64] = "awdl0";
static char g_cert_path[768];
static char g_key_path[768];
static uint16_t g_airdrop_port = 8771;
static uint32_t g_ifindex;

static struct opendrop_tls_transport g_transport;
static int g_transport_init;
static uint8_t g_cert[32768];
static uint8_t g_key[32768];
static size_t g_cert_len;
static size_t g_key_len;
static int g_identity_loaded;

void platform_set_paths(const char *save_dir, const char *iface)
{
    if (save_dir && *save_dir)
        snprintf(g_save_dir, sizeof(g_save_dir), "%s", save_dir);
    if (iface && *iface)
        snprintf(g_iface, sizeof(g_iface), "%s", iface);
}

void platform_set_identity(const char *cert_path, const char *key_path)
{
    if (cert_path)
        snprintf(g_cert_path, sizeof(g_cert_path), "%s", cert_path);
    if (key_path)
        snprintf(g_key_path, sizeof(g_key_path), "%s", key_path);
    g_identity_loaded = 0;
}

void platform_set_airdrop_port(uint16_t port)
{
    if (port)
        g_airdrop_port = port;
}

uint16_t platform_airdrop_port(void)
{
    return g_airdrop_port;
}

void platform_set_ifindex(uint32_t ifindex)
{
    g_ifindex = ifindex;
}

uint32_t platform_get_ifindex(void)
{
    return g_ifindex;
}

static int read_file(const char *path, uint8_t *dst, size_t cap, size_t *len)
{
    if (!path || !*path)
        return -1;
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    if (cap < 2) {
        fclose(f);
        return -1;
    }
    size_t n = fread(dst, 1, cap - 1, f);
    fclose(f);
    if (!n)
        return -1;
    dst[n] = 0;
    /* mbedTLS PEM parsers require the NUL in the supplied length. */
    *len = n + 1;
    return 0;
}

static void load_identity(void)
{
    if (g_identity_loaded)
        return;
    g_identity_loaded = 1;
    g_cert_len = 0;
    g_key_len = 0;
    if (g_cert_path[0] || g_key_path[0]) {
        (void)read_file(g_cert_path, g_cert, sizeof(g_cert), &g_cert_len);
        (void)read_file(g_key_path, g_key, sizeof(g_key), &g_key_len);
    }
    char cert[768], key[768];
    if (!g_cert_len) {
        snprintf(cert, sizeof(cert), "%s/airdrop_cert.pem", g_save_dir);
        (void)read_file(cert, g_cert, sizeof(g_cert), &g_cert_len);
    }
    if (!g_key_len) {
        snprintf(key, sizeof(key), "%s/airdrop_key.pem", g_save_dir);
        (void)read_file(key, g_key, sizeof(g_key), &g_key_len);
    }
    if (!g_cert_len) {
        (void)read_file("/mnt/D/airdrop/airdrop_cert.pem", g_cert, sizeof(g_cert), &g_cert_len);
    }
    if (!g_key_len) {
        (void)read_file("/mnt/D/airdrop/airdrop_key.pem", g_key, sizeof(g_key), &g_key_len);
    }
    if (!g_cert_len) {
        (void)read_file("/mnt/airdrop/airdrop_cert.pem", g_cert, sizeof(g_cert), &g_cert_len);
    }
    if (!g_key_len) {
        (void)read_file("/mnt/airdrop/airdrop_key.pem", g_key, sizeof(g_key), &g_key_len);
    }
#ifdef AIRDROP_SOURCE_DIR
    if (!g_cert_len) {
        snprintf(cert, sizeof(cert), "%s/out/airdrop_identity/airdrop_cert.pem",
                 AIRDROP_SOURCE_DIR);
        (void)read_file(cert, g_cert, sizeof(g_cert), &g_cert_len);
    }
    if (!g_key_len) {
        snprintf(key, sizeof(key), "%s/out/airdrop_identity/airdrop_key.pem",
                 AIRDROP_SOURCE_DIR);
        (void)read_file(key, g_key, sizeof(g_key), &g_key_len);
    }
#endif
}

void platform_sleep_ms(unsigned int ms)
{
    rt_thread_mdelay(ms);
}

unsigned long long platform_uptime_ms(void)
{
    return (unsigned long long)rt_tick_get() * 1000ull / RT_TICK_PER_SECOND;
}

void platform_airdrop_server_config(struct opendrop_server_config *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->port = g_airdrop_port;
    load_identity();
    if (g_cert_len && g_key_len) {
        cfg->cert = g_cert;
        cfg->cert_len = g_cert_len;
        cfg->key = g_key;
        cfg->key_len = g_key_len;
#ifdef AIRDROP_USE_MBEDTLS
        cfg->enable_tls = true;
#else
        cfg->enable_tls = false;
        fprintf(stderr, "[airdropd] TLS disabled at build time; serving plain HTTP\n");
#endif
    } else {
        cfg->enable_tls = false;
        fprintf(stderr,
                "[airdropd] no TLS identity found (%s/airdrop_cert.pem); "
                "falling back to plain TCP for bring-up\n",
                g_save_dir);
    }
}

const struct opendrop_transport_ops *platform_airdrop_transport(void)
{
    if (!g_transport_init) {
        struct opendrop_tls_config cfg;
        memset(&cfg, 0, sizeof(cfg));
        cfg.hostname = "airdrop.local";
        cfg.iface_name = g_iface;
        cfg.scope_id = g_ifindex;
        cfg.enable_tls = true;
        cfg.authmode = 0;
        load_identity();
        if (g_cert_len && g_key_len) {
            cfg.client_cert = g_cert;
            cfg.client_cert_len = g_cert_len;
            cfg.client_key = g_key;
            cfg.client_key_len = g_key_len;
        }
#ifndef AIRDROP_USE_MBEDTLS
        cfg.enable_tls = false;
#endif
        if (opendrop_tls_transport_init(&g_transport, &cfg) != 0)
            return NULL;
        g_transport_init = 1;
    }
    return &g_transport.ops;
}
