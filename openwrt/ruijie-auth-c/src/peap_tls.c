#include "peap_tls.h"

#include "proto.h"
#include "util.h"

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/error.h>
#include <mbedtls/entropy.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EAP_SUCCESS 3
#define EAP_FAILURE 4

#define TUNNEL_FLAG_LENGTH 0x80
#define TUNNEL_FLAG_MORE 0x40

#define MSCHAP_V2 26
#define MSCHAP_CHALLENGE_OPCODE 1
#define MSCHAP_SUCCESS_OPCODE 3

typedef struct {
    peap_transport *transport;
    const peap_options *options;
    sbuf inbound;
    mbedtls_ssl_context ssl;
    int ssl_ready;
    double deadline;
    char error[256];
    int failed;
} peap_session;

void peap_result_init(peap_result *result)
{
    memset(result, 0, sizeof *result);
}

void peap_result_free(peap_result *result)
{
    int i;

    for (i = 0; i < result->step_count; i++)
        free(result->steps[i]);
    free(result->steps);
    memset(result, 0, sizeof *result);
}

static void add_step(peap_result *result, const char *fmt, ...)
{
    char text[256];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    result->steps = xrealloc(result->steps,
                             (size_t)(result->step_count + 1) *
                                 sizeof *result->steps);
    result->steps[result->step_count++] = xstrdup(text);
}

static const char *dash_if_empty(const char *value)
{
    return value && *value ? value : "-";
}

/* ---- tunnel transport helpers -------------------------------------- */

/* Assembles one server payload, ACKing fragments while the more flag is set.
 * `first` stays owned by the caller; packets received from Exchange are
 * owned here and freed before the function returns. */
static int receive_server_payload(peap_session *session, uint8_t *first,
                                  size_t first_len, sbuf *assembled)
{
    const peap_options *options = session->options;
    uint8_t *packet = first;
    size_t packet_len = first_len;
    int owns_packet = 0;

    sbuf_init(assembled);
    for (;;) {
        uint8_t flags = 0;
        const uint8_t *data = NULL;
        size_t data_len = 0;

        if (!try_parse_tunnel(packet, packet_len, options->mode, &flags, &data,
                              &data_len)) {
            if (owns_packet)
                free(packet);
            sbuf_free(assembled);
            return -1;
        }
        sbuf_addn(assembled, data, data_len);
        if (owns_packet) {
            free(packet);
            packet = NULL;
            owns_packet = 0;
        }
        if (!(flags & TUNNEL_FLAG_MORE))
            return 0;
        {
            uint8_t ack = 0x00;
            uint8_t eap[16];
            size_t eap_len = 0;
            uint8_t *next = NULL;
            size_t next_len = 0;
            char err[256];

            if (build_tunnel_response(options->mode, &ack, 1, eap, sizeof eap,
                                      &eap_len) != 0) {
                sbuf_free(assembled);
                return -1;
            }
            if (session->transport->exchange(
                    session->transport->ctx, eap, eap_len,
                    options->identity_tail, options->identity_tail_len, &next,
                    &next_len, err, sizeof err) != 0) {
                snprintf(session->error, sizeof session->error, "%s", err);
                sbuf_free(assembled);
                return -1;
            }
            if (session->transport->outer_success(session->transport->ctx) ||
                (session->transport->outer_failure(session->transport->ctx) &&
                 session->transport->outer_failure(
                     session->transport->ctx)[0])) {
                free(next);
                sbuf_free(assembled);
                return -1;
            }
            if (!next) {
                sbuf_free(assembled);
                return -1;
            }
            packet = next;
            packet_len = next_len;
            owns_packet = 1;
        }
    }
}

static int send_client_payload(peap_session *session, const uint8_t *data,
                               size_t len)
{
    const peap_options *options = session->options;
    int max = options->max_fragment_bytes;
    size_t offset = 0;
    int first = 1;
    uint8_t *last_server = NULL;
    size_t last_server_len = 0;
    int rc = 0;

    if (max < 200)
        max = 200;
    while (offset < len) {
        size_t chunk = len - offset;
        int last;
        uint8_t flags = 0;
        size_t header;
        uint8_t *payload;
        uint8_t *eap;
        size_t eap_len = 0;
        uint8_t *next = NULL;
        size_t next_len = 0;
        char err[256];

        if (chunk > (size_t)max)
            chunk = (size_t)max;
        last = offset + chunk >= len;
        if (first)
            flags |= TUNNEL_FLAG_LENGTH;
        if (!last)
            flags |= TUNNEL_FLAG_MORE;
        header = first ? 4 : 0;
        payload = xmalloc(1 + header + chunk);
        payload[0] = flags;
        if (first) {
            payload[1] = (uint8_t)(len >> 24);
            payload[2] = (uint8_t)(len >> 16);
            payload[3] = (uint8_t)(len >> 8);
            payload[4] = (uint8_t)len;
        }
        memcpy(payload + 1 + header, data + offset, chunk);
        eap = xmalloc(5 + 1 + header + chunk);
        if (build_tunnel_response(options->mode, payload, 1 + header + chunk,
                                  eap, 5 + 1 + header + chunk, &eap_len) != 0) {
            free(payload);
            free(eap);
            free(last_server);
            return -1;
        }
        free(payload);
        if (session->transport->exchange(
                session->transport->ctx, eap, eap_len, options->identity_tail,
                options->identity_tail_len, &next, &next_len, err,
                sizeof err) != 0) {
            free(eap);
            free(last_server);
            snprintf(session->error, sizeof session->error, "%s", err);
            session->failed = 1;
            return -1;
        }
        free(eap);
        free(last_server);
        last_server = next;
        last_server_len = next_len;
        offset += chunk;
        first = 0;
        if (session->transport->outer_success(session->transport->ctx) ||
            (session->transport->outer_failure(session->transport->ctx) &&
             session->transport->outer_failure(session->transport->ctx)[0])) {
            free(last_server);
            return 0;
        }
    }
    if (last_server) {
        sbuf payload;
        sbuf_init(&payload);
        if (receive_server_payload(session, last_server, last_server_len,
                                   &payload) == 0 &&
            payload.len > 0)
            sbuf_addn(&session->inbound, payload.data, payload.len);
        sbuf_free(&payload);
        free(last_server);
    }
    return rc;
}

static int tls_send(void *ctx, const unsigned char *buf, size_t len)
{
    peap_session *session = ctx;

    if (send_client_payload(session, buf, len) != 0)
        return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    return (int)len;
}

static int tls_recv(void *ctx, unsigned char *buf, size_t len)
{
    peap_session *session = ctx;

    if (session->inbound.len == 0)
        return MBEDTLS_ERR_SSL_WANT_READ;
    if (len > session->inbound.len)
        len = session->inbound.len;
    memcpy(buf, session->inbound.data, len);
    memmove(session->inbound.data, session->inbound.data + len,
            session->inbound.len - len);
    session->inbound.len -= len;
    session->inbound.data[session->inbound.len] = '\0';
    return (int)len;
}

static int feed_first_payload(peap_session *session, const uint8_t *packet,
                              size_t packet_len, peap_result *result)
{
    sbuf payload;

    if (receive_server_payload(session, (uint8_t *)packet, packet_len,
                               &payload) == 0 &&
        payload.len > 0) {
        add_step(result, "server-tls-fragment=%d", (int)payload.len);
        sbuf_addn(&session->inbound, payload.data, payload.len);
        sbuf_free(&payload);
        return 0;
    }
    sbuf_free(&payload);
    add_step(result, "server-start");
    return 0;
}

/* ---- TLS ----------------------------------------------------------- */

static const char *tls_version_name(const char *version)
{
    if (!version)
        return "";
    if (str_eq(version, "TLSv1.0"))
        return "Tls10";
    if (str_eq(version, "TLSv1.1"))
        return "Tls11";
    if (str_eq(version, "TLSv1.2"))
        return "Tls12";
    if (str_eq(version, "TLSv1.3"))
        return "Tls13";
    return version;
}

static int tls_handshake(peap_session *session)
{
    for (;;) {
        int ret = mbedtls_ssl_handshake(&session->ssl);

        if (ret == 0)
            return 0;
        if (ret == MBEDTLS_ERR_SSL_WANT_READ ||
            ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
            if (now_monotonic() >= session->deadline) {
                snprintf(session->error, sizeof session->error, "TLS 握手超时");
                return -1;
            }
            sleep_ms(10);
            continue;
        }
        {
            char text[256];

            mbedtls_strerror(ret, text, sizeof text);
            snprintf(session->error, sizeof session->error, "%s", text);
        }
        return -1;
    }
}

static int tls_read_exact(peap_session *session, uint8_t *buf, size_t len)
{
    size_t used = 0;

    while (used < len) {
        int ret = mbedtls_ssl_read(&session->ssl, buf + used, len - used);

        if (ret == MBEDTLS_ERR_SSL_WANT_READ ||
            ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
            if (now_monotonic() >= session->deadline)
                return -1;
            sleep_ms(10);
            continue;
        }
        if (ret <= 0)
            return -1;
        used += (size_t)ret;
    }
    return 0;
}

static int tls_write_all(peap_session *session, const uint8_t *buf, size_t len)
{
    size_t used = 0;

    while (used < len) {
        int ret = mbedtls_ssl_write(&session->ssl, buf + used, len - used);

        if (ret == MBEDTLS_ERR_SSL_WANT_READ ||
            ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
            if (now_monotonic() >= session->deadline)
                return -1;
            sleep_ms(10);
            continue;
        }
        if (ret <= 0)
            return -1;
        used += (size_t)ret;
    }
    return 0;
}

/* ---- phase 2 ------------------------------------------------------- */

static int is_mschap_success(const uint8_t *packet, size_t len)
{
    return len >= 6 && packet[4] == MSCHAP_V2 && packet[5] == MSCHAP_SUCCESS_OPCODE;
}

static int parse_mschap_challenge(const uint8_t *packet, size_t len,
                                  mschap_challenge *challenge,
                                  const char **error)
{
    const uint8_t *data;

    if (len < 5 + 21 || packet[0] != EAP_REQUEST || packet[4] != EAP_MSCHAPV2) {
        *error = "不是 EAP-MSCHAPv2 报文";
        return -1;
    }
    data = packet + 5;
    if (data[0] != MSCHAP_CHALLENGE_OPCODE || data[4] != 16) {
        *error = "不是 MSCHAPv2 Challenge";
        return -1;
    }
    challenge->identifier = packet[1];
    challenge->mschap_identifier = data[1];
    memcpy(challenge->challenge, data + 5, 16);
    return 0;
}

static int run_phase2(peap_session *session, const peap_options *options,
                      peap_result *result)
{
    while (now_monotonic() < session->deadline) {
        uint8_t header[4];
        uint8_t *packet;
        size_t length;

        if (tls_read_exact(session, header, 4) != 0)
            return 0;
        length = (size_t)(header[2] << 8 | header[3]);
        if (length < 4)
            length = 4;
        packet = xmalloc(length);
        memcpy(packet, header, 4);
        if (length > 4 && tls_read_exact(session, packet + 4, length - 4) != 0) {
            free(packet);
            return 0;
        }
        if (packet[0] == EAP_SUCCESS) {
            add_step(result, "phase2-eap-success");
            free(packet);
            return 1;
        }
        if (packet[0] == EAP_FAILURE) {
            add_step(result, "phase2-eap-failure");
            free(packet);
            return 0;
        }
        if (packet[0] != EAP_REQUEST || length < 5) {
            add_step(result, "phase2-unexpected-code=%d", packet[0]);
            free(packet);
            return 0;
        }
        switch (packet[4]) {
        case EAP_IDENTITY: {
            uint8_t response[512];
            size_t response_len = identity_response(
                packet[1], (const uint8_t *)options->user_name,
                strlen(options->user_name), response, sizeof response);

            if (response_len == 0 ||
                tls_write_all(session, response, response_len) != 0) {
                free(packet);
                return 0;
            }
            add_step(result, "phase2-identity");
            break;
        }
        case EAP_MSCHAPV2: {
            mschap_challenge challenge;
            const char *error = NULL;
            uint8_t peer[16];
            uint8_t response[512];
            size_t response_len = 0;

            if (parse_mschap_challenge(packet, length, &challenge, &error) !=
                0) {
                if (is_mschap_success(packet, length)) {
                    add_step(result, "phase2-mschap-success");
                    break;
                }
                add_step(result, "phase2-mschap-error=%s", error);
                free(packet);
                return 0;
            }
            {
                if (random_bytes(peer, sizeof peer) != 0) {
                    add_step(result, "phase2-mschap-error=random");
                    free(packet);
                    return 0;
                }
            }
            if (build_mschap_response(&challenge, options->user_name,
                                      options->password, peer, response,
                                      sizeof response, &response_len) != 0) {
                add_step(result, "phase2-mschap-error=Peer Challenge 必须为 16 字节");
                free(packet);
                return 0;
            }
            if (tls_write_all(session, response, response_len) != 0) {
                free(packet);
                return 0;
            }
            add_step(result, "phase2-mschap-response");
            break;
        }
        default:
            add_step(result, "phase2-unsupported-eap-type=%d", packet[4]);
            free(packet);
            return 0;
        }
        free(packet);
    }
    return 0;
}

static void wait_outer_success(peap_session *session)
{
    while (now_monotonic() < session->deadline &&
           !session->transport->outer_success(session->transport->ctx) &&
           !(session->transport->outer_failure(session->transport->ctx) &&
             session->transport->outer_failure(session->transport->ctx)[0]))
        sleep_ms(50);
}

/* ---- entry point --------------------------------------------------- */

void peap_run(const peap_options *options, peap_transport *transport,
              peap_result *result)
{
    peap_session session;
    uint8_t *first = NULL;
    size_t first_len = 0;
    char err[256];
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_ssl_config conf;

    memset(&session, 0, sizeof session);
    session.transport = transport;
    session.options = options;
    session.deadline = now_monotonic() +
                       (options->timeout > 0 ? options->timeout : 5.0);
    sbuf_init(&session.inbound);

    if (transport->start(transport->ctx, options->user_name,
                         options->identity_tail, options->identity_tail_len,
                         &first, &first_len, err, sizeof err) != 0) {
        add_step(result, "server=%s", dash_if_empty(transport->server_mac(
                                                 transport->ctx)));
        snprintf(result->message, sizeof result->message, "%s", err);
        snprintf(result->outer_failure, sizeof result->outer_failure, "%s",
                 transport->outer_failure(transport->ctx));
        sbuf_free(&session.inbound);
        return;
    }
    add_step(result, "server=%s",
             dash_if_empty(transport->server_mac(transport->ctx)));
    if (!is_tunnel_request(first, first_len, options->mode)) {
        free(first);
        snprintf(result->message, sizeof result->message,
                 "服务器首个报文不是 PEAP/EAP-TLS 请求");
        snprintf(result->outer_failure, sizeof result->outer_failure, "%s",
                 transport->outer_failure(transport->ctx));
        sbuf_free(&session.inbound);
        return;
    }
    feed_first_payload(&session, first, first_len, result);
    free(first);

    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&drbg);
    mbedtls_ssl_config_init(&conf);
    mbedtls_ssl_init(&session.ssl);
    {
        const char *pers = "ruijie-auth-peap";
        int handshake_ok = 0;

        if (mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy,
                                  (const unsigned char *)pers,
                                  strlen(pers)) != 0 ||
            mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT,
                                        MBEDTLS_SSL_TRANSPORT_STREAM,
                                        MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
            snprintf(session.error, sizeof session.error, "TLS 初始化失败");
        } else {
            mbedtls_ssl_conf_max_tls_version(&conf, MBEDTLS_SSL_VERSION_TLS1_2);
            mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &drbg);
            /* VerifyServerCertificate is always false in the daemon path:
             * the official client pins nothing and the Go code's verify
             * callback returns nil in that case. */
            mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_NONE);
            if (mbedtls_ssl_setup(&session.ssl, &conf) == 0) {
                mbedtls_ssl_set_hostname(&session.ssl, "localhost");
                mbedtls_ssl_set_bio(&session.ssl, &session, tls_send, tls_recv,
                                    NULL);
                handshake_ok = tls_handshake(&session) == 0;
            } else {
                snprintf(session.error, sizeof session.error, "TLS 初始化失败");
            }
        }
        if (!handshake_ok) {
            snprintf(result->message, sizeof result->message, "%s",
                     session.error[0] ? session.error : "TLS 握手失败");
            snprintf(result->outer_failure, sizeof result->outer_failure, "%s",
                     transport->outer_failure(transport->ctx));
            goto done;
        }
    }
    {
        const char *version = tls_version_name(mbedtls_ssl_get_version(&session.ssl));
        const char *cipher = mbedtls_ssl_get_ciphersuite(&session.ssl);
        char subject[256] = "-";
        const mbedtls_x509_crt *peer = mbedtls_ssl_get_peer_cert(&session.ssl);

        if (peer) {
            char dn[256];

            if (mbedtls_x509_dn_gets(dn, sizeof dn, &peer->subject) > 0) {
                /* Go's Subject.String() joins RDNs with "," and no space. */
                char *p;

                snprintf(subject, sizeof subject, "%s", dn);
                for (p = subject; *p; p++) {
                    if (*p == ',' && p[1] == ' ') {
                        memmove(p + 1, p + 2, strlen(p + 2) + 1);
                    }
                }
            }
        }
        add_step(result, "tls=%s cipher=%s", version ? version : "",
                 cipher ? cipher : "");
        add_step(result, "server-cert=%s", subject);
        snprintf(result->tls_protocol, sizeof result->tls_protocol, "%s",
                 version ? version : "");
        snprintf(result->server_subject, sizeof result->server_subject, "%s",
                 subject);

        if (options->mode == TUNNEL_EAPTLS) {
            int ok;

            wait_outer_success(&session);
            ok = transport->outer_success(transport->ctx);
            result->ok = ok;
            snprintf(result->message, sizeof result->message, "%s",
                     ok ? "EAP-TLS 认证成功" : "EAP-TLS 未收到外层成功");
        } else {
            if (!run_phase2(&session, options, result)) {
                result->ok = 0;
                snprintf(result->message, sizeof result->message, "%s",
                         "PEAP phase2 失败");
            } else {
                int ok;

                wait_outer_success(&session);
                ok = transport->outer_success(transport->ctx);
                result->ok = ok;
                snprintf(result->message, sizeof result->message, "%s",
                         ok ? "PEAP/MSCHAPv2 认证成功" : "PEAP 未收到外层成功");
            }
        }
        snprintf(result->outer_failure, sizeof result->outer_failure, "%s",
                 transport->outer_failure(transport->ctx));
    }
done:
    mbedtls_ssl_free(&session.ssl);
    mbedtls_ssl_config_free(&conf);
    mbedtls_ctr_drbg_free(&drbg);
    mbedtls_entropy_free(&entropy);
    sbuf_free(&session.inbound);
}
