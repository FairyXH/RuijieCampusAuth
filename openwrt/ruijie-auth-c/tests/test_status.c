#include "test.h"

#include "status.h"
#include "util.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void test_json_shape(void)
{
    status_snapshot snapshot;
    sbuf out;

    status_snapshot_init(&snapshot);
    free(snapshot.time);
    snapshot.time = xstrdup("2026-12-06T00:00:00+08:00");
    free(snapshot.state);
    snapshot.state = xstrdup("authenticated");
    free(snapshot.message);
    snapshot.message = xstrdup("认证成功");
    free(snapshot.account);
    snapshot.account = xstrdup("u");
    free(snapshot.interface);
    snapshot.interface = xstrdup("wan");
    free(snapshot.server);
    snapshot.server = xstrdup("00:11:22:33:44:55");
    free(snapshot.auth_mode);
    snapshot.auth_mode = xstrdup("EAPMD5");
    free(snapshot.profile);
    snapshot.profile = xstrdup("p");
    snapshot.reauth_interval = 60;
    snapshot.devices = xmalloc(2 * sizeof *snapshot.devices);
    snapshot.devices[0] = xstrdup("wan");
    snapshot.devices[1] = xstrdup("eth0");
    snapshot.device_count = 2;
    snapshot.messages = xmalloc(sizeof *snapshot.messages);
    snapshot.messages[0] = xstrdup("hi");
    snapshot.message_count = 1;
    snapshot.properties = xcalloc(1, sizeof *snapshot.properties);
    snapshot.properties[0].name = xstrdup("X");
    snapshot.properties[0].type = 5;
    snapshot.properties[0].value = xstrdup("1");
    snapshot.properties[0].hex = xstrdup("01");
    snapshot.property_count = 1;

    sbuf_init(&out);
    status_write_json(&snapshot, &out);
    T_STREQ(out.data,
            "{\n"
            "  \"time\": \"2026-12-06T00:00:00+08:00\",\n"
            "  \"state\": \"authenticated\",\n"
            "  \"message\": \"认证成功\",\n"
            "  \"account\": \"u\",\n"
            "  \"interface\": \"wan\",\n"
            "  \"devices\": [\n"
            "    \"wan\",\n"
            "    \"eth0\"\n"
            "  ],\n"
            "  \"server\": \"00:11:22:33:44:55\",\n"
            "  \"auth_mode\": \"EAPMD5\",\n"
            "  \"profile\": \"p\",\n"
            "  \"reauth_interval\": 60,\n"
            "  \"server_messages\": [\n"
            "    \"hi\"\n"
            "  ],\n"
            "  \"properties\": [\n"
            "    {\n"
            "      \"name\": \"X\",\n"
            "      \"type\": 5,\n"
            "      \"value\": \"1\",\n"
            "      \"hex\": \"01\"\n"
            "    }\n"
            "  ]\n"
            "}");
    sbuf_free(&out);
    status_snapshot_free(&snapshot);
}

static void test_omitempty(void)
{
    status_snapshot snapshot;
    sbuf out;

    status_snapshot_init(&snapshot);
    free(snapshot.time);
    snapshot.time = xstrdup("T");
    free(snapshot.state);
    snapshot.state = xstrdup("stopped");
    free(snapshot.message);
    snapshot.message = xstrdup("服务未运行");
    sbuf_init(&out);
    status_write_json(&snapshot, &out);
    T_STREQ(out.data,
            "{\n"
            "  \"time\": \"T\",\n"
            "  \"state\": \"stopped\",\n"
            "  \"message\": \"服务未运行\",\n"
            "  \"account\": \"\",\n"
            "  \"interface\": \"\",\n"
            "  \"server\": \"\"\n"
            "}");
    sbuf_free(&out);
    status_snapshot_free(&snapshot);
}

static void test_roundtrip(void)
{
    char directory[] = "/tmp/rjstatusXXXXXX";
    char *path;
    status_snapshot snapshot;
    status_snapshot loaded;

    T_CHECK(mkdtemp(directory) != NULL);
    path = xmalloc(strlen(directory) + 32);
    sprintf(path, "%s/status.json", directory);

    status_snapshot_init(&snapshot);
    free(snapshot.time);
    snapshot.time = xstrdup("T");
    free(snapshot.state);
    snapshot.state = xstrdup("authenticating");
    free(snapshot.message);
    snapshot.message = xstrdup("尝试账号: u");
    free(snapshot.account);
    snapshot.account = xstrdup("u");
    T_INT(status_write(path, &snapshot), 0);
    status_snapshot_free(&snapshot);

    T_INT(status_read(path, &loaded), 0);
    T_STREQ(loaded.state, "authenticating");
    T_STREQ(loaded.message, "尝试账号: u");
    T_STREQ(loaded.account, "u");
    T_INT(loaded.property_count, 0);
    status_snapshot_free(&loaded);

    unlink(path);
    rmdir(directory);
    free(path);
}

static void test_default(void)
{
    status_snapshot snapshot;

    status_read_or_default("/tmp/ruijie-auth-c-no-status.json", &snapshot);
    T_STREQ(snapshot.state, "stopped");
    T_STREQ(snapshot.message, "服务未运行");
    T_CHECK(snapshot.time[0] != '\0');
    status_snapshot_free(&snapshot);
}

static void test_tz_parse(void)
{
    T_INT(util_posix_tz_offset("CST-8"), 8 * 3600);
    T_INT(util_posix_tz_offset("UTC0"), 0);
    T_INT(util_posix_tz_offset("EST5"), -5 * 3600);
    T_INT(util_posix_tz_offset("CST-8:30"), 8 * 3600 + 30 * 60);
    T_INT(util_posix_tz_offset("<+08>-8"), 8 * 3600);
    T_INT(util_posix_tz_offset(""), 0);
}

void test_status_run(void)
{
    test_json_shape();
    test_omitempty();
    test_roundtrip();
    test_default();
    test_tz_parse();
}
