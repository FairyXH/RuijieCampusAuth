#include "test.h"

#include "config.h"
#include "util.h"

#include <stdlib.h>

static const char *sample =
    "config auth 'main'\n"
    "\toption enabled '1'\n"
    "\toption device 'wan eth0'\n"
    "\tlist device 'eth1'\n"
    "\toption retries '7'\n"
    "\toption timeout '12.5'\n"
    "\toption quiet_window '0'\n"
    "\toption heartbeat 'yes'\n"
    "\toption connectivity_targets '1.1.1.1:53, 8.8.8.8:53'\n"
    "\toption connectivity_fallbacks 'https://a.example/ https://b.example/'\n"
    "\toption profile_name 'it'\\''s'\n"
    "config account 'one'\n"
    "\toption username 'alice'\n"
    "\toption password 'secret'\n"
    "\toption note 'n'\n"
    "config account 'two'\n"
    "\toption username 'bob'\n"
    "\toption password 'pw'\n"
    "\toption active '1'\n"
    "\toption enabled '0'\n"
    "config account 'three'\n"
    "\toption username 'carol'\n"
    "\toption password 'pw'\n";

static void test_parse_sample(void)
{
    config cfg;
    const config_account *active;
    const config_account *enabled[CONFIG_MAX_ACCOUNTS];
    int count;

    config_init(&cfg);
    config_free(&cfg);
    config_init(&cfg);
    config_parse(sample, &cfg);

    T_INT(cfg.enabled, 1);
    T_INT(cfg.device_count, 3);
    T_STREQ(cfg.devices[0], "wan");
    T_STREQ(cfg.devices[1], "eth0");
    T_STREQ(cfg.devices[2], "eth1");
    T_INT(cfg.retries, 7);
    T_CHECK(cfg.timeout > 12.49 && cfg.timeout < 12.51);
    T_INT(cfg.quiet_window, 0);
    T_INT(cfg.heartbeat, 1);
    T_INT(cfg.connectivity_target_count, 2);
    T_STREQ(cfg.connectivity_targets[1], "8.8.8.8:53");
    T_INT(cfg.connectivity_fallback_count, 2);
    T_STREQ(cfg.connectivity_fallbacks[0], "https://a.example/");
    T_STREQ(cfg.profile_name, "it's");
    T_INT(cfg.account_count, 3);
    T_STREQ(cfg.accounts[0].section, "one");
    T_STREQ(cfg.accounts[0].username, "alice");
    T_STREQ(cfg.accounts[0].note, "n");
    T_INT(cfg.accounts[1].enabled, 0);
    T_INT(cfg.accounts[1].active, 1);

    active = config_active_account(&cfg);
    T_CHECK(active != NULL);
    T_STREQ(active->username, "alice");

    count = config_enabled_accounts(&cfg, enabled, CONFIG_MAX_ACCOUNTS);
    T_INT(count, 2);
    T_STREQ(enabled[0]->username, "alice");
    T_STREQ(enabled[1]->username, "carol");
    T_INT(enabled[1]->active, 0);
    config_free(&cfg);
}

static void test_defaults(void)
{
    config cfg;
    char **devices;
    int count;

    config_init(&cfg);
    T_INT(cfg.enabled, 1);
    devices = config_device_list(&cfg, &count);
    T_INT(count, 1);
    T_STREQ(devices[0], "auto");
    free(devices);
    T_INT(cfg.connectivity_target_count, 4);
    T_STREQ(cfg.auth_mode, "EAPMD5");
    T_CHECK(cfg.quiet_window == 1 && cfg.quiet_start == 0 &&
            cfg.quiet_end == 360);
    T_INT(cfg.retries, 4);
    T_INT(cfg.repeats, 3);
    T_CHECK(cfg.response_delay > 0.039 && cfg.response_delay < 0.041);
    config_free(&cfg);

    /* A document with no auth section keeps the defaults. */
    config_init(&cfg);
    config_parse("config account 'x'\n\toption username 'u'\n", &cfg);
    devices = config_device_list(&cfg, &count);
    T_INT(count, 1);
    T_STREQ(devices[0], "auto");
    free(devices);
    T_INT(cfg.connectivity_target_count, 4);
    config_free(&cfg);
}

static void test_values(void)
{
    config cfg;

    config_init(&cfg);
    config_parse("config auth 'main'\n"
                 "\toption enabled 'false'\n"
                 "\toption retries 'bogus'\n"
                 "\toption timeout 'bogus'\n"
                 "\toption note 'unterminated\n",
                 &cfg);
    T_INT(cfg.enabled, 0);
    T_INT(cfg.retries, 4);   /* fallback keeps the default */
    T_CHECK(cfg.timeout == 20);
    config_free(&cfg);
}

static void test_load_missing(void)
{
    config cfg;
    char err[128];

    memset(&cfg, 0, sizeof cfg);
    T_INT(config_load("/tmp/ruijie-auth-c-no-such-config", &cfg, err,
                      sizeof err),
          0);
    T_STREQ(cfg.auth_mode, "EAPMD5");
    config_free(&cfg);
}

void test_config_run(void)
{
    test_parse_sample();
    test_defaults();
    test_values();
    test_load_missing();
}
