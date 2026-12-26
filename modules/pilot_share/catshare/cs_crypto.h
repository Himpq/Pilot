/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 * Research: https://github.com/Himpq/FireHydrant (see Pilot NOTICE.md)
 */
#ifndef PILOT_SHARE_CS_CRYPTO_H
#define PILOT_SHARE_CS_CRYPTO_H

#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    SSL_CTX *ssl_ctx;
    char     sender_id[5];
    char     task_id[16];
} CsSession;

static inline int cs_session_init(CsSession *s)
{
    memset(s, 0, sizeof(*s));
    EVP_PKEY *key = EVP_PKEY_Q_keygen(NULL, NULL, "EC", "prime256v1");
    X509 *cert = X509_new();
    s->ssl_ctx = SSL_CTX_new(TLS_server_method());
    unsigned int ids[2] = {0, 0};
    int ok = s->ssl_ctx && key && cert &&
        RAND_bytes((unsigned char *)ids, sizeof(ids)) == 1 &&
        X509_set_version(cert, 2) && ASN1_INTEGER_set(X509_get_serialNumber(cert), 1) &&
        X509_gmtime_adj(X509_getm_notBefore(cert), -86400) &&
        X509_gmtime_adj(X509_getm_notAfter(cert), 86400) &&
        X509_set_pubkey(cert, key) &&
        X509_NAME_add_entry_by_txt(X509_get_subject_name(cert), "CN", MBSTRING_ASC,
                                   (const unsigned char *)"Pilot", -1, -1, 0) &&
        X509_set_issuer_name(cert, X509_get_subject_name(cert)) &&
        X509_sign(cert, key, EVP_sha256()) > 0 &&
        SSL_CTX_use_certificate(s->ssl_ctx, cert) == 1 &&
        SSL_CTX_use_PrivateKey(s->ssl_ctx, key) == 1;
    if (ok) {
        (void)SSL_CTX_set_ciphersuites(s->ssl_ctx, "TLS_AES_128_GCM_SHA256:TLS_CHACHA20_POLY1305_SHA256");
        (void)SSL_CTX_set_cipher_list(s->ssl_ctx, "ECDHE-ECDSA-AES128-GCM-SHA256:ECDHE-ECDSA-CHACHA20-POLY1305");
        snprintf(s->sender_id, sizeof(s->sender_id), "%04x", ids[0] & 65535u);
        snprintf(s->task_id, sizeof(s->task_id), "%u", ids[1] & 0x7fffffffu);
    } else {
        SSL_CTX_free(s->ssl_ctx);
        s->ssl_ctx = NULL;
    }
    EVP_PKEY_free(key);
    X509_free(cert);
    return ok ? 0 : -1;
}

static inline void cs_session_free(CsSession *s)
{
    if (!s) return;
    if (s->ssl_ctx) { SSL_CTX_free(s->ssl_ctx); s->ssl_ctx = NULL; }
}

static inline int cs_encode_field(const uint8_t *key, const char *text, char *encoded)
{
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    int n = 0, m = 0;
    uint8_t encrypted[96];
    int ok = c && strlen(text) <= 64 &&
        EVP_EncryptInit_ex(c, EVP_aes_256_ctr(), NULL, key, (const uint8_t *)"0102030405060708") == 1 &&
        EVP_EncryptUpdate(c, encrypted, &n, (const unsigned char *)text, (int)strlen(text)) == 1 &&
        EVP_EncryptFinal_ex(c, encrypted + n, &m) == 1 &&
        EVP_EncodeBlock((unsigned char *)encoded, encrypted, n + m) > 0;
    EVP_CIPHER_CTX_free(c);
    return ok;
}

static inline int cs_parse_status_pubkey(const char *json, char *key_out, size_t cap)
{
    if (!json || !strstr(json, "\"state\":0")) return -1;
    const char *p = strstr(json, "\"key\":\"");
    if (!p) return -2;
    p += 7;
    size_t out_n = 0;
    while (*p && *p != '"') {
        if (*p == '\\' && p[1] == '/') ++p;
        if (out_n + 1 >= cap) return -4;
        key_out[out_n++] = *p++;
    }
    if (*p != '"' || out_n != 124) return -4;
    key_out[out_n] = '\0';
    return 0;
}

static inline int cs_build_envelope(const CsSession *s, const char *remote_key,
                                    const char *ssid, const char *psk,
                                    const char *mac, int port,
                                    char *out, size_t cap)
{
    unsigned char der[128], pub[128], pub64[180], secret[32];
    const unsigned char *p = der;
    unsigned char *q = pub;
    if (strlen(remote_key) != 124 ||
        EVP_DecodeBlock(der, (const unsigned char *)remote_key, 124) != 93)
        return -1;
    EVP_PKEY *peer = d2i_PUBKEY(NULL, &p, 91);
    EVP_PKEY *local = EVP_PKEY_Q_keygen(NULL, NULL, "EC", "prime256v1");
    EVP_PKEY_CTX *k = local ? EVP_PKEY_CTX_new(local, NULL) : NULL;
    size_t n = sizeof(secret);
    char a[100], b[100], c[100];
    int ok = peer && k &&
        EVP_PKEY_derive_init(k) > 0 && EVP_PKEY_derive_set_peer(k, peer) > 0 &&
        EVP_PKEY_derive(k, secret, &n) > 0 && n == 32 &&
        i2d_PUBKEY(local, &q) == 91 && EVP_EncodeBlock(pub64, pub, 91) == 124 &&
        cs_encode_field(secret, ssid, a) && cs_encode_field(secret, psk, b) &&
        cs_encode_field(secret, mac, c);
    if (ok) {
        int len = snprintf(out, cap,
                           "{\"id\":\"%s\",\"ssid\":\"%s\",\"psk\":\"%s\",\"mac\":\"%s\",\"port\":%d,\"key\":\"%s\"}",
                           s->sender_id, a, b, c, port, pub64);
        ok = (len > 0 && (size_t)len < cap);
    }
    OPENSSL_cleanse(secret, sizeof(secret));
    EVP_PKEY_CTX_free(k);
    EVP_PKEY_free(local);
    EVP_PKEY_free(peer);
    return ok ? 0 : -2;
}

#endif
