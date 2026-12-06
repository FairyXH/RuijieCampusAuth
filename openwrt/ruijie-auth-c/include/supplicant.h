/*
 * Resident supplicant session: a direct port of internal/supplicant (Go).
 *
 * One Session runs one account until it fails, pauses, is reloaded or is
 * cancelled. EAP-MD5 keeps the frame-level state machine; PEAP / EAP-TLS run
 * the TLS tunnel path (peap_tls.c).
 */
#ifndef RUIJIE_SUPPLICANT_H
#define RUIJIE_SUPPLICANT_H

#include "control.h"
#include "net.h"
#include "privateprops.h"

enum {
    SUPP_FAILURE = 0,
    SUPP_TRANSPORT,
    SUPP_NOSERVER,
    SUPP_TIMEOUT,
    SUPP_PAUSED,
    SUPP_LOGOFF,
    SUPP_RELOAD,
    SUPP_CANCELED,
    SUPP_QUIET
};

typedef struct {
    int kind;
    char server_mac[18];
    char source_mac[18];
    int connected;
    int authenticated;
    char **messages;
    int message_count;
    private_props properties;
    int has_properties;
    int reauth_interval; /* seconds */
    char err[256];
} supp_result;

void supp_result_free(supp_result *result);

typedef struct {
    const char *device;
    const char *username;
    const char *password;
    const char *auth_mode;
    const char *service_name;
    const char *static_id;
    double timeout;
    double start_timeout;
    double response_delay;
    double check_interval;
    double heartbeat_interval;
    double reauth_interval; /* configured, already filtered by the daemon */
    int retries;
    int repeats;
    int proactive_reauth;
    int heartbeat;
    int disable_tail;
    int no_logoff_first;
    int preempt;
    int autoguard;
    int logoff_on_stop;
    const char *locked_server;
    control_queue *commands;
    int wake_fd;
    int cancel_fd;
    void (*collect)(void *ctx, network_info *info);
    int (*probe)(void *ctx);
    int (*quiet)(void *ctx);
    void (*status)(void *ctx, const char *state, const char *message,
                   const char *server);
    void (*log)(void *ctx, const char *message);
    void *ctx;
} supp_options;

void supp_run(const supp_options *options, supp_result *result);

#endif /* RUIJIE_SUPPLICANT_H */
