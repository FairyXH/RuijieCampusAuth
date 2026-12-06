/*
 * UCI configuration: a direct port of internal/config (Go).
 *
 * The parser covers exactly the subset the Go package understands; unknown
 * sections and options are ignored, values are unquoted the same way, and a
 * missing file yields the built-in defaults.
 */
#ifndef RUIJIE_CONFIG_H
#define RUIJIE_CONFIG_H

#include <stddef.h>

#define CONFIG_DEFAULT_PATH "/etc/config/ruijie-auth"
#define CONFIG_MAX_ACCOUNTS 5
#define CONFIG_AUTO_DEVICE "auto"

typedef struct {
    char *section;
    char *username;
    char *password;
    char *note;
    int enabled;
    int active;
} config_account;

typedef struct {
    int enabled;

    char **devices;
    int device_count;

    char *auth_mode;
    char *profile_name;
    char *profile_path;
    char *school_code;
    char *service_name;
    char *static_id;
    char *self_service_url;
    char *update_url;
    char *portal_url;
    char *sam_host;
    int sam_port;
    char *dhcp_mode;
    double dhcp_timeout;
    int dhcp_option82;
    char *ad_domain;
    double ad_timeout;
    char *engine_version;

    double timeout;
    int retries;
    int repeats;
    double start_timeout;
    double response_delay;
    int reauth_interval;
    int proactive_reauth;
    int quiet_window;
    int quiet_start;
    int quiet_end;
    double check_interval;
    double retry_interval;
    int heartbeat;
    double heartbeat_interval;
    int pause_on_home;
    char *connectivity_url;
    char **connectivity_targets;
    int connectivity_target_count;
    char *connectivity_domain;
    char **connectivity_fallbacks;
    int connectivity_fallback_count;
    double connectivity_timeout;
    char *disguise;
    char *log_level;
    int autoguard;
    int preempt;
    int discovery_cache;
    int logoff_on_stop;
    int private_tail;
    int logoff_first;

    config_account *accounts;
    int account_count;
    int account_cap;
} config;

void config_init(config *cfg);
void config_free(config *cfg);

/* Load reads the UCI file; a missing file returns defaults. */
int config_load(const char *path, config *cfg, char *err, size_t errcap);
/* Parse parses the subset of UCI used by this package. */
void config_parse(const char *data, config *cfg);

/* DeviceList returns the ordered candidate list (never empty). Caller frees
 * the returned array but not the strings, which belong to cfg. */
char **config_device_list(const config *cfg, int *count);
const config_account *config_active_account(const config *cfg);
int config_enabled_accounts(const config *cfg, const config_account **out,
                            int max);

#endif /* RUIJIE_CONFIG_H */
