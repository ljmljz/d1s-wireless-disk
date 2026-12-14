#include <stdio.h>
#include <string.h>

#include "platform.h"
#include "opendrop_tls.h"

static struct opendrop_tls_transport g_airdrop_transport;
static int g_airdrop_transport_init;
static uint8_t g_cert[16384];
static uint8_t g_key[16384];
static size_t g_cert_len;
static size_t g_key_len;
static int g_identity_loaded;

static void load_identity(void)
{
    if (g_identity_loaded)
        return;
    g_identity_loaded = 1;
    FILE *f = fopen("/mnt/airdrop/airdrop_cert.pem", "rb");
    if (f) {
        g_cert_len = fread(g_cert, 1, sizeof(g_cert), f);
        fclose(f);
    }
    f = fopen("/mnt/airdrop/airdrop_key.pem", "rb");
    if (f) {
        g_key_len = fread(g_key, 1, sizeof(g_key), f);
        fclose(f);
    }
}

void platform_airdrop_server_config(struct opendrop_server_config *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->port = 8771;
    load_identity();
    if (g_cert_len && g_key_len) {
        cfg->cert = g_cert;
        cfg->cert_len = g_cert_len;
        cfg->key = g_key;
        cfg->key_len = g_key_len;
        cfg->enable_tls = true;
    } else {
        /* Without an identity fall back to plain TCP for bring-up tooling;
         * an iPhone needs the TLS cert/key copied to /mnt/airdrop/. */
        cfg->enable_tls = false;
    }
}

const struct opendrop_transport_ops *platform_airdrop_transport(void)
{
    if (!g_airdrop_transport_init) {
        struct opendrop_tls_config cfg;
        memset(&cfg, 0, sizeof(cfg));
        cfg.hostname = "airdrop.local";
        cfg.iface_name = "awdl0";
        cfg.enable_tls = true;
        cfg.authmode = 0; /* Apple devices use self-signed certs */
        load_identity();
        if (g_cert_len && g_key_len) {
            cfg.client_cert = g_cert;
            cfg.client_cert_len = g_cert_len;
            cfg.client_key = g_key;
            cfg.client_key_len = g_key_len;
        }
        if (opendrop_tls_transport_init(&g_airdrop_transport, &cfg) != 0)
            return NULL;
        g_airdrop_transport_init = 1;
    }
    return &g_airdrop_transport.ops;
}
