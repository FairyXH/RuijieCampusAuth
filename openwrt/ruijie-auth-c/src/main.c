/*
 * ruijie-auth command line: a direct port of cmd/ruijie-auth/main.go.
 */
#include "authmode.h"
#include "cli_args.h"
#include "config.h"
#include "connectivity.h"
#include "control.h"
#include "daemon.h"
#include "dircomm.h"
#include "gbk_encode.h"
#include "net.h"
#include "profile.h"
#include "proto.h"
#include "privateprops.h"
#include "servers.h"
#include "status.h"
#include "util.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef RJ_VERSION
#define RJ_VERSION "0.15.0-c1"
#endif
#ifndef RJ_COMMIT
#define RJ_COMMIT "dev"
#endif
#ifndef RJ_PLATFORM
#define RJ_PLATFORM "linux/unknown"
#endif

#define DEFAULT_DATA_DIR "/etc/ruijie-auth"
#define DEFAULT_PROFILE_DIRS \
    "/etc/ruijie-auth/profiles:/usr/share/ruijie-auth/profiles"

static void usage(void)
{
    printf("用法: ruijie-auth <command>\n"
           "\n"
           "命令:\n"
           "  version          打印版本\n"
           "  daemon           常驻认证守护进程（procd 使用）\n"
           "  status --json    读取 /var/run/ruijie-auth/status.json\n"
           "  log [--lines N]  输出认证日志末尾（默认 300 行）\n"
           "  probe            运行 TCP 多目标 + HTTP 回退外网探测\n"
           "  auth|logoff|pause|resume|reload\n"
           "                   通过控制 socket 操作守护进程\n"
           "  accounts         查看 UCI 账号池（不输出密码）\n"
           "  servers list|lock|unlock|remove|rename\n"
           "                   查看/管理已学习认证服务器\n"
           "  discovery show|clear\n"
           "                   查看/清除探测缓存\n"
           "  mac show|set|random|clear\n"
           "                   查看/修改 WAN MAC（写 network UCI 并 ifup）\n"
           "  interfaces --json\n"
           "                   列出可用的 WAN 候选接口（LuCI 下拉框）\n"
           "  profile list|show|import\n"
           "                   查看/导入学校配置档案\n"
           "  tail             生成 569 字节私有尾（调试）\n"
           "  selftest         跑算法层自检向量\n"
           "  help             显示帮助\n");
}

/* ---- flag helpers --------------------------------------------------- */

static void flag_usage(const char *name)
{
    fprintf(stderr, "Usage of %s:\n", name);
}

static void parse_flags_or_exit(flagset *set, char **args, int count)
{
    char err[256];
    int rc = flagset_parse(set, args, count, err, sizeof err);

    if (rc == 2) {
        flag_usage(flagset_name(set)[0] ? flagset_name(set) : "");
        flagset_print_defaults(set, stderr);
        exit(0);
    }
    if (rc == 1) {
        fprintf(stderr, "%s\n", err);
        flag_usage(flagset_name(set)[0] ? flagset_name(set) : "");
        flagset_print_defaults(set, stderr);
        exit(2);
    }
}

static void print_json(const sbuf *out)
{
    if (out->data)
        fwrite(out->data, 1, out->len, stdout);
    putchar('\n');
}

/* ---- status -------------------------------------------------------- */

static const char *state_text(const char *state)
{
    if (str_eq(state, "starting"))
        return "启动中";
    if (str_eq(state, "authenticating"))
        return "认证中";
    if (str_eq(state, "authenticated"))
        return "已认证";
    if (str_eq(state, "retrying"))
        return "重试中";
    if (str_eq(state, "paused"))
        return "已暂停";
    if (str_eq(state, "idle"))
        return "已注销";
    if (str_eq(state, "disabled"))
        return "已停用";
    if (str_eq(state, "error"))
        return "错误";
    if (str_eq(state, "stopped"))
        return "已停止";
    return state;
}

static void run_status(char **args, int count)
{
    flagset *set = flagset_new("status");
    int as_json = 0;
    char *path = NULL;
    status_snapshot snapshot;
    int rc;

    flagset_bool(set, "json", "输出 JSON", 0, &as_json);
    flagset_string(set, "file", "状态文件路径", STATUS_DEFAULT_PATH, &path);
    parse_flags_or_exit(set, args, count);
    status_read_or_default(path, &snapshot);
    if (as_json) {
        sbuf out;

        sbuf_init(&out);
        status_write_json(&snapshot, &out);
        print_json(&out);
        sbuf_free(&out);
        status_snapshot_free(&snapshot);
        flagset_free(set);
        return;
    }
    printf("%s | %s | %s | %s | %s | %s\n", state_text(snapshot.state),
           snapshot.message, snapshot.account, snapshot.interface,
           snapshot.server,
           auth_method_display(auth_method_parse(snapshot.auth_mode)));
    rc = 0;
    (void)rc;
    status_snapshot_free(&snapshot);
    flagset_free(set);
}

/* ---- log ----------------------------------------------------------- */

static void run_log(char **args, int count)
{
    flagset *set = flagset_new("log");
    int lines = 300;
    char *path = NULL;
    uint8_t *data;
    size_t len;
    char *text;
    int total = 0;
    int start;
    int i;

    flagset_int(set, "lines", "输出最后 N 行", 300, &lines);
    flagset_string(set, "file", "日志文件", "/var/log/ruijie-auth.log", &path);
    parse_flags_or_exit(set, args, count);
    if (read_file(path, &data, &len) != 0) {
        fprintf(stderr, "open %s: %s\n", path, go_errno_text(errno));
        exit(1);
    }
    text = xmalloc(len + 1);
    memcpy(text, data, len);
    text[len] = '\0';
    free(data);
    while (len > 0 && text[len - 1] == '\n')
        text[--len] = '\0';
    /* Split on '\n'. */
    {
        char **lines_out = xmalloc(sizeof *lines_out);
        size_t start_offset = 0;
        size_t index;

        for (index = 0; index <= len; index++) {
            if (index == len || text[index] == '\n') {
                lines_out = xrealloc(lines_out,
                                     (size_t)(total + 1) * sizeof *lines_out);
                lines_out[total++] =
                    xstrndup(text + start_offset, index - start_offset);
                start_offset = index + 1;
            }
        }
        start = total - lines;
        if (start < 0)
            start = 0;
        for (i = start; i < total; i++)
            printf("%s\n", lines_out[i]);
        for (i = 0; i < total; i++)
            free(lines_out[i]);
        free(lines_out);
    }
    free(text);
    flagset_free(set);
}

/* ---- probe --------------------------------------------------------- */

static const char *online_text(int ok)
{
    return ok ? "在线" : "离线";
}

static void run_probe(char **args, int count)
{
    flagset *set = flagset_new("probe");
    char *device = NULL;
    config cfg;
    char err[256];
    double timeout;
    int dns_ok;
    int tcp_ok = 0;
    int ok;
    int i;

    flagset_string(set, "device", "bind probe sockets to this egress device (e.g. eth0.2)",
                   "", &device);
    parse_flags_or_exit(set, args, count);
    if (config_load(CONFIG_DEFAULT_PATH, &cfg, err, sizeof err) != 0) {
        fprintf(stderr, "%s\n", err);
        exit(1);
    }
    timeout = cfg.connectivity_timeout;
    if (timeout <= 0)
        timeout = 2;
    dns_ok = conn_dns_on(device, cfg.connectivity_targets,
                         cfg.connectivity_target_count, cfg.connectivity_domain,
                         (int)(timeout * 1000));
    if (!dns_ok)
        tcp_ok = conn_tcp_on(device, cfg.connectivity_targets,
                             cfg.connectivity_target_count,
                             (int)(timeout * 1000));
    {
        sbuf joined;
        int first = 1;

        sbuf_init(&joined);
        for (i = 0; i < cfg.connectivity_target_count; i++) {
            if (!first)
                sbuf_add(&joined, ", ");
            sbuf_add(&joined, cfg.connectivity_targets[i]);
            first = 0;
        }
        printf("DNS 目标: %s\n", joined.data ? joined.data : "");
        sbuf_free(&joined);
    }
    printf("DNS 域名: %s\n", cfg.connectivity_domain);
    if (device && device[0])
        printf("出口设备: %s\n", device);
    printf("DNS 探测: %s\n", online_text(dns_ok));
    if (!dns_ok)
        printf("TCP 53 回退: %s\n", online_text(tcp_ok));
    ok = dns_ok || tcp_ok;
    if (!ok) {
        char **urls = NULL;
        int url_count = 0;

        if (str_starts_with(cfg.connectivity_url, "http://") ||
            str_starts_with(cfg.connectivity_url, "https://")) {
            urls = xrealloc(urls, (size_t)(url_count + 1) * sizeof *urls);
            urls[url_count++] = cfg.connectivity_url;
        }
        for (i = 0; i < cfg.connectivity_fallback_count; i++) {
            urls = xrealloc(urls, (size_t)(url_count + 1) * sizeof *urls);
            urls[url_count++] = cfg.connectivity_fallbacks[i];
        }
        ok = conn_http_any_on(device, urls, url_count, (int)(timeout * 1000));
        free(urls);
        printf("HTTP 二次确认: %s\n", online_text(ok));
    }
    config_free(&cfg);
    flagset_free(set);
    if (!ok)
        exit(1);
}

/* ---- accounts ------------------------------------------------------ */

static void run_accounts(char **args, int count)
{
    flagset *set = flagset_new("accounts");
    int as_json = 0;
    char *path = NULL;
    config cfg;
    char err[256];
    int i;

    flagset_bool(set, "json", "输出 JSON", 0, &as_json);
    flagset_string(set, "config", "UCI 配置路径", CONFIG_DEFAULT_PATH, &path);
    parse_flags_or_exit(set, args, count);
    if (config_load(path, &cfg, err, sizeof err) != 0) {
        fprintf(stderr, "%s\n", err);
        exit(1);
    }
    if (as_json) {
        sbuf out;
        jw w;

        sbuf_init(&out);
        jw_init(&w, &out);
        jw_begin_array(&w);
        for (i = 0; i < cfg.account_count; i++) {
            const config_account *account = &cfg.accounts[i];

            jw_elem(&w);
            jw_begin_object(&w);
            jw_key(&w, "section");
            jw_string(&w, account->section);
            jw_key(&w, "username");
            jw_string(&w, account->username);
            jw_key(&w, "note");
            jw_string(&w, account->note);
            jw_key(&w, "enabled");
            jw_bool(&w, account->enabled);
            jw_key(&w, "active");
            jw_bool(&w, account->active);
            jw_end_object(&w);
        }
        jw_end_array(&w);
        print_json(&out);
        sbuf_free(&out);
    } else {
        for (i = 0; i < cfg.account_count; i++) {
            const config_account *account = &cfg.accounts[i];
            const char *flags = "已停用";
            sbuf text;

            if (account->enabled)
                flags = "已启用";
            sbuf_init(&text);
            sbuf_add(&text, flags);
            if (account->active)
                sbuf_add(&text, "，当前");
            printf("%s | %s | %s | %s\n", account->section, account->username,
                   account->note, text.data);
            sbuf_free(&text);
        }
    }
    config_free(&cfg);
    flagset_free(set);
}

/* ---- servers ------------------------------------------------------- */

static void run_servers(char **args, int count)
{
    const char *action;
    flagset *set;
    int as_json = 0;
    char *dir = NULL;
    char *path;
    server_store store;
    char err[256];
    int rest_count = 0;
    char **rest;

    if (count == 0) {
        fprintf(stderr, "用法: servers list|lock|unlock|remove|rename\n");
        exit(2);
    }
    action = args[0];
    set = flagset_new("servers");
    flagset_bool(set, "json", "输出 JSON", 0, &as_json);
    flagset_string(set, "dir", "数据目录", DEFAULT_DATA_DIR, &dir);
    parse_flags_or_exit(set, args + 1, count - 1);
    path = xmalloc(strlen(dir) + 16);
    snprintf(path, strlen(dir) + 16, "%s/%s", dir, SERVERS_FILE);
    if (server_store_load(path, &store, err, sizeof err) != 0) {
        fprintf(stderr, "%s\n", err);
        free(path);
        flagset_free(set);
        exit(1);
    }
    rest = flagset_args(set, &rest_count);
    if (str_eq(action, "list")) {
        if (as_json) {
            sbuf out;
            jw w;
            int i;

            sbuf_init(&out);
            jw_init(&w, &out);
            jw_begin_array(&w);
            for (i = 0; i < store.count; i++) {
                const server_record *record = &store.servers[i];

                jw_elem(&w);
                jw_begin_object(&w);
                jw_key(&w, "mac");
                jw_string(&w, record->mac);
                jw_key(&w, "name");
                jw_string(&w, record->name);
                jw_key(&w, "note");
                jw_string(&w, record->note);
                jw_key(&w, "interface");
                jw_string(&w, record->interface);
                jw_key(&w, "description");
                jw_string(&w, record->description);
                jw_key(&w, "first_seen");
                jw_string(&w, record->first_seen);
                jw_key(&w, "last_seen");
                jw_string(&w, record->last_seen);
                jw_key(&w, "last_success");
                jw_string(&w, record->last_success);
                jw_key(&w, "success_count");
                jw_int(&w, record->success_count);
                jw_key(&w, "locked");
                jw_bool(&w, record->locked);
                jw_end_object(&w);
            }
            jw_end_array(&w);
            print_json(&out);
            sbuf_free(&out);
        } else {
            int i;

            for (i = 0; i < store.count; i++) {
                const server_record *record = &store.servers[i];

                printf("%s | %s | %s | 成功=%d%s\n", record->mac,
                       record->name, record->description, record->success_count,
                       record->locked ? " 已锁定" : "");
            }
        }
    } else if (str_eq(action, "lock")) {
        if (rest_count < 1 || !server_store_lock(&store, rest[0])) {
            fprintf(stderr, "服务器不存在或 MAC 无效\n");
            exit(1);
        }
        if (server_store_save(path, &store) != 0) {
            fprintf(stderr, "open %s.tmp: %s\n", path, go_errno_text(errno));
            exit(1);
        }
        printf("已锁定 %s\n", rest[0]);
    } else if (str_eq(action, "unlock")) {
        server_store_unlock(&store);
        if (server_store_save(path, &store) != 0) {
            fprintf(stderr, "open %s.tmp: %s\n", path, go_errno_text(errno));
            exit(1);
        }
        printf("已解锁\n");
    } else if (str_eq(action, "remove")) {
        if (rest_count < 1 || !server_store_remove(&store, rest[0])) {
            fprintf(stderr, "服务器不存在或 MAC 无效\n");
            exit(1);
        }
        if (server_store_save(path, &store) != 0) {
            fprintf(stderr, "open %s.tmp: %s\n", path, go_errno_text(errno));
            exit(1);
        }
        printf("已删除 %s\n", rest[0]);
    } else if (str_eq(action, "rename")) {
        char *name;

        if (rest_count < 2) {
            fprintf(stderr, "用法: servers rename <mac> <name>\n");
            exit(2);
        }
        name = str_join(rest + 1, rest_count - 1, " ");
        if (!server_store_rename(&store, rest[0], name)) {
            free(name);
            fprintf(stderr, "用法: servers rename <mac> <name>\n");
            exit(2);
        }
        free(name);
        if (server_store_save(path, &store) != 0) {
            fprintf(stderr, "open %s.tmp: %s\n", path, go_errno_text(errno));
            exit(1);
        }
        printf("已重命名 %s\n", rest[0]);
    } else {
        fprintf(stderr, "用法: servers list|lock|unlock|remove|rename\n");
        exit(2);
    }
    server_store_free(&store);
    free(path);
    flagset_free(set);
}

/* ---- discovery ----------------------------------------------------- */

static void run_discovery(char **args, int count)
{
    const char *action;
    flagset *set;
    int as_json = 0;
    char *dir = NULL;
    char *path;
    server_discovery discovery;
    int present = 0;
    char err[256];

    if (count == 0) {
        fprintf(stderr, "用法: discovery show|clear\n");
        exit(2);
    }
    action = args[0];
    set = flagset_new("discovery");
    flagset_bool(set, "json", "输出 JSON", 0, &as_json);
    flagset_string(set, "dir", "数据目录", DEFAULT_DATA_DIR, &dir);
    parse_flags_or_exit(set, args + 1, count - 1);
    path = xmalloc(strlen(dir) + 16);
    sprintf(path, "%s/%s", dir, DISCOVERY_FILE);
    if (str_eq(action, "show")) {
        if (server_discovery_load(path, &discovery, &present, err,
                                  sizeof err) != 0) {
            fprintf(stderr, "%s\n", err);
            exit(1);
        }
        if (as_json) {
            sbuf out;

            sbuf_init(&out);
            if (present)
                server_discovery_write_json(&discovery, &out);
            else
                sbuf_add(&out, "{}");
            print_json(&out);
            sbuf_free(&out);
        } else if (!present) {
            printf("无缓存\n");
        } else {
            printf("%s | %s | %s -> %s | %s\n", discovery.interface,
                   discovery.description, discovery.mac,
                   discovery.server_mac, discovery.updated_at);
        }
        server_discovery_free(&discovery);
    } else if (str_eq(action, "clear")) {
        if (server_discovery_clear(path) != 0) {
            fprintf(stderr, "remove %s: %s\n", path, go_errno_text(errno));
            exit(1);
        }
        printf("已清除\n");
    } else {
        fprintf(stderr, "用法: discovery show|clear\n");
        exit(2);
    }
    free(path);
    flagset_free(set);
}

/* ---- mac ----------------------------------------------------------- */

static void run_mac(char **args, int count)
{
    const char *action;
    flagset *set;
    char *section = NULL;
    int as_json = 0;
    int rest_count = 0;
    char **rest;

    if (count == 0) {
        fprintf(stderr, "用法: mac show|set|random|clear\n");
        exit(2);
    }
    action = args[0];
    set = flagset_new("mac");
    flagset_string(set, "section", "网络配置节", "wan", &section);
    flagset_bool(set, "json", "输出 JSON", 0, &as_json);
    parse_flags_or_exit(set, args + 1, count - 1);
    rest = flagset_args(set, &rest_count);

    if (str_eq(action, "show")) {
        mac_info info;
        char err[256];

        if (net_mac_show(section, &info, err, sizeof err) != 0) {
            fprintf(stderr, "%s\n", err);
            exit(1);
        }
        if (as_json) {
            sbuf out;
            jw w;

            sbuf_init(&out);
            jw_init(&w, &out);
            jw_begin_object(&w);
            jw_key(&w, "section");
            jw_string(&w, info.section);
            jw_key(&w, "device");
            jw_string(&w, info.device);
            jw_key(&w, "configured");
            jw_string(&w, info.configured);
            jw_key(&w, "effective");
            jw_string(&w, info.effective);
            jw_end_object(&w);
            print_json(&out);
            sbuf_free(&out);
        } else {
            printf("section=%s device=%s configured=%s effective=%s\n",
                   info.section, info.device, info.configured,
                   info.effective);
        }
        mac_info_free(&info);
    } else if (str_eq(action, "set")) {
        char err[256];

        if (rest_count < 1) {
            fprintf(stderr, "用法: mac set [--section wan] <mac>\n");
            exit(2);
        }
        if (net_mac_set(section, rest[0], err, sizeof err) != 0) {
            fprintf(stderr, "%s\n", err);
            exit(1);
        }
        control_send(CONTROL_DEFAULT_SOCKET, "reload", NULL, 0);
        printf("MAC 已设置: %s\n", rest[0]);
    } else if (str_eq(action, "random")) {
        char *mac = NULL;
        char err[256];

        if (net_mac_random(&mac, err, sizeof err) != 0) {
            fprintf(stderr, "%s\n", err);
            exit(1);
        }
        if (net_mac_set(section, mac, err, sizeof err) != 0) {
            free(mac);
            fprintf(stderr, "%s\n", err);
            exit(1);
        }
        control_send(CONTROL_DEFAULT_SOCKET, "reload", NULL, 0);
        printf("%s\n", mac);
        free(mac);
    } else if (str_eq(action, "clear")) {
        char err[256];

        if (net_mac_clear(section, err, sizeof err) != 0) {
            fprintf(stderr, "%s\n", err);
            exit(1);
        }
        control_send(CONTROL_DEFAULT_SOCKET, "reload", NULL, 0);
        printf("MAC 已清除\n");
    } else {
        fprintf(stderr, "用法: mac show|set|random|clear\n");
        exit(2);
    }
    flagset_free(set);
}

/* ---- interfaces ---------------------------------------------------- */

static void write_iface_json(const iface_info *items, int count, sbuf *out)
{
    jw w;
    int i;

    jw_init(&w, out);
    jw_begin_array(&w);
    for (i = 0; i < count; i++) {
        jw_elem(&w);
        jw_begin_object(&w);
        jw_key(&w, "name");
        jw_string(&w, items[i].name);
        jw_key(&w, "logical");
        jw_string(&w, items[i].logical);
        jw_key(&w, "mac");
        jw_string(&w, items[i].mac);
        jw_key(&w, "carrier");
        jw_bool(&w, items[i].carrier);
        jw_key(&w, "is_wan");
        jw_bool(&w, items[i].is_wan);
        jw_key(&w, "description");
        jw_string(&w, items[i].description);
        jw_end_object(&w);
    }
    jw_end_array(&w);
}

static void run_interfaces(char **args, int count)
{
    flagset *set = flagset_new("interfaces");
    int as_json = 0;
    int auto_only = 0;
    iface_list list;
    iface_info *auto_items = NULL;
    int auto_count = 0;
    int i;

    flagset_bool(set, "json", "输出 JSON", 0, &as_json);
    flagset_bool(set, "auto", "只输出自动识别会选择的接口", 0, &auto_only);
    parse_flags_or_exit(set, args, count);
    if (auto_only) {
        char *configured[1];

        configured[0] = "auto";
        iface_resolve_candidates(configured, 1, &auto_items, &auto_count);
    } else {
        iface_collect(&list);
    }
    if (as_json) {
        sbuf out;

        sbuf_init(&out);
        if (auto_only)
            write_iface_json(auto_items, auto_count, &out);
        else
            write_iface_json(list.items, list.count, &out);
        print_json(&out);
        sbuf_free(&out);
    } else {
        int total = auto_only ? auto_count : list.count;
        iface_info *items = auto_only ? auto_items : list.items;

        for (i = 0; i < total; i++) {
            printf("%s %s | %s | 链路=%s | %s\n",
                   items[i].is_wan ? "*" : " ", items[i].name, items[i].mac,
                   items[i].carrier ? "已连接" : "无链路",
                   items[i].description);
        }
    }
    if (auto_only)
        iface_info_array_free(auto_items, auto_count);
    else
        iface_list_free(&list);
    flagset_free(set);
}

/* ---- profile ------------------------------------------------------- */

static void run_profile(char **args, int count)
{
    const char *action;
    flagset *set;
    int as_json = 0;
    char *dirs = NULL;
    char *file = NULL;
    char *config_path = NULL;

    if (count == 0) {
        fprintf(stderr, "用法: profile list|show|import\n");
        exit(2);
    }
    action = args[0];
    set = flagset_new("profile");
    flagset_bool(set, "json", "输出 JSON", 0, &as_json);
    flagset_string(set, "dir", "档案目录（冒号分隔）", DEFAULT_PROFILE_DIRS,
                   &dirs);
    flagset_string(set, "file", "档案文件", "", &file);
    flagset_string(set, "config", "UCI 配置路径", CONFIG_DEFAULT_PATH,
                   &config_path);
    parse_flags_or_exit(set, args + 1, count - 1);

    if (str_eq(action, "list")) {
        char **entries_path = NULL;
        char **entries_name = NULL;
        int entry_count = 0;
        char *cursor = xstrdup(dirs);
        char *save = NULL;
        char *directory;

        for (directory = strtok_r(cursor, ":", &save); directory;
             directory = strtok_r(NULL, ":", &save)) {
            int file_count = 0;
            char **files = profile_list(directory, &file_count);
            int i;

            for (i = 0; i < file_count; i++) {
                profile loaded;
                char err[256];
                char *name;

                if (profile_load(files[i], &loaded, err, sizeof err) == 0) {
                    name = xstrdup(loaded.name);
                    profile_free(&loaded);
                } else {
                    const char *base = strrchr(files[i], '/');

                    base = base ? base + 1 : files[i];
                    name = xstrdup(base);
                }
                entries_path = xrealloc(
                    entries_path,
                    (size_t)(entry_count + 1) * sizeof *entries_path);
                entries_name = xrealloc(
                    entries_name,
                    (size_t)(entry_count + 1) * sizeof *entries_name);
                entries_path[entry_count] = files[i];
                entries_name[entry_count] = name;
                entry_count++;
            }
            /* The path strings were moved into entries_path; only the
             * container is released. */
            if (files)
                free(files);
        }
        free(cursor);
        if (as_json) {
            sbuf out;
            jw w;
            int i;

            sbuf_init(&out);
            jw_init(&w, &out);
            jw_begin_array(&w);
            for (i = 0; i < entry_count; i++) {
                jw_elem(&w);
                jw_begin_object(&w);
                jw_key(&w, "name");
                jw_string(&w, entries_name[i]);
                jw_key(&w, "path");
                jw_string(&w, entries_path[i]);
                jw_end_object(&w);
            }
            jw_end_array(&w);
            print_json(&out);
            sbuf_free(&out);
        } else {
            int i;

            for (i = 0; i < entry_count; i++)
                printf("%s | %s\n", entries_path[i], entries_name[i]);
        }
        {
            int i;

            for (i = 0; i < entry_count; i++) {
                free(entries_path[i]);
                free(entries_name[i]);
            }
            free(entries_path);
            free(entries_name);
        }
    } else if (str_eq(action, "show")) {
        profile loaded;
        char err[256];
        sbuf out;

        if (!file || !file[0]) {
            fprintf(stderr, "用法: profile show --file <path>\n");
            exit(2);
        }
        if (profile_load(file, &loaded, err, sizeof err) != 0) {
            fprintf(stderr, "%s\n", err);
            exit(1);
        }
        sbuf_init(&out);
        profile_write_json(&loaded, &out);
        print_json(&out);
        sbuf_free(&out);
        profile_free(&loaded);
    } else if (str_eq(action, "import")) {
        profile loaded;
        char err[256];
        profile_import_result result;
        char cwd[1024];
        char *absolute = NULL;

        if (!file || !file[0]) {
            fprintf(stderr, "用法: profile import --file <path> [--config path]\n");
            exit(2);
        }
        if (profile_load(file, &loaded, err, sizeof err) != 0) {
            fprintf(stderr, "%s\n", err);
            exit(1);
        }
        if (file[0] == '/') {
            absolute = xstrdup(file);
        } else if (getcwd(cwd, sizeof cwd)) {
            sbuf path;

            sbuf_init(&path);
            sbuf_addf(&path, "%s/%s", cwd, file);
            absolute = path.data;
        } else {
            absolute = xstrdup(file);
        }
        if (profile_import(&loaded, config_path, absolute, &result, err,
                           sizeof err) != 0) {
            fprintf(stderr, "%s\n", err);
            free(absolute);
            profile_free(&loaded);
            exit(1);
        }
        control_send(CONTROL_DEFAULT_SOCKET, "reload", NULL, 0);
        if (as_json) {
            sbuf out;
            jw w;
            int i;

            sbuf_init(&out);
            jw_init(&w, &out);
            jw_begin_object(&w);
            jw_key(&w, "profile_name");
            jw_string(&w, result.profile_name);
            jw_key(&w, "config_path");
            jw_string(&w, result.config_path);
            if (result.backup_path && result.backup_path[0]) {
                jw_key(&w, "backup_path");
                jw_string(&w, result.backup_path);
            }
            jw_key(&w, "applied");
            jw_begin_array(&w);
            for (i = 0; i < result.applied_count; i++) {
                jw_elem(&w);
                jw_string(&w, result.applied[i]);
            }
            jw_end_array(&w);
            jw_end_object(&w);
            print_json(&out);
            sbuf_free(&out);
        } else {
            printf("已导入 %s -> %s（应用 %d 个字段）\n", result.profile_name,
                   result.config_path, result.applied_count);
            if (result.backup_path && result.backup_path[0])
                printf("备份: %s\n", result.backup_path);
        }
        profile_import_result_free(&result);
        free(absolute);
        profile_free(&loaded);
    } else {
        fprintf(stderr, "用法: profile list|show|import\n");
        exit(2);
    }
    flagset_free(set);
}

/* ---- control ------------------------------------------------------- */

static void run_control(const char *command, char **args, int count)
{
    flagset *set = flagset_new(command);
    char *socket = NULL;
    char err[256];

    flagset_string(set, "socket", "控制套接字", CONTROL_DEFAULT_SOCKET, &socket);
    parse_flags_or_exit(set, args, count);
    if (control_send(socket, command, err, sizeof err) != 0) {
        fprintf(stderr, "%s\n", err);
        exit(1);
    }
    printf("成功\n");
    flagset_free(set);
}

/* ---- daemon -------------------------------------------------------- */

static void run_daemon(char **args, int count)
{
    daemon_paths defaults;
    daemon_paths paths;
    flagset *set = flagset_new("daemon");
    char *config_path;
    char *socket_path;
    char *status_path;
    char *data_dir;
    char *log_path;

    daemon_default_paths(&defaults);
    config_path = defaults.config;
    socket_path = defaults.socket;
    status_path = defaults.status;
    data_dir = defaults.data_dir;
    log_path = defaults.log;
    flagset_string(set, "config", "UCI 配置路径", defaults.config, &config_path);
    flagset_string(set, "socket", "控制套接字", defaults.socket, &socket_path);
    flagset_string(set, "status", "状态文件", defaults.status, &status_path);
    flagset_string(set, "data-dir", "服务器/缓存目录", defaults.data_dir,
                   &data_dir);
    flagset_string(set, "log", "日志文件", defaults.log, &log_path);
    parse_flags_or_exit(set, args, count);
    paths.config = xstrdup(config_path);
    paths.socket = xstrdup(socket_path);
    paths.status = xstrdup(status_path);
    paths.data_dir = xstrdup(data_dir);
    paths.log = xstrdup(log_path);
    daemon_paths_free(&defaults);
    if (daemon_run(&paths) != 0) {
        daemon_paths_free(&paths);
        flagset_free(set);
        exit(1);
    }
    daemon_paths_free(&paths);
    flagset_free(set);
}

/* ---- tail ---------------------------------------------------------- */

static int hex_decode(const char *text, uint8_t *out, size_t cap)
{
    size_t len = strlen(text);
    size_t i;

    if (len == 0 || len % 2 != 0 || len / 2 > cap)
        return -1;
    for (i = 0; i < len; i += 2) {
        int hi;
        int lo;
        char a = text[i];
        char b = text[i + 1];

        if (a >= '0' && a <= '9')
            hi = a - '0';
        else if (a >= 'a' && a <= 'f')
            hi = a - 'a' + 10;
        else if (a >= 'A' && a <= 'F')
            hi = a - 'A' + 10;
        else
            return -1;
        if (b >= '0' && b <= '9')
            lo = b - '0';
        else if (b >= 'a' && b <= 'f')
            lo = b - 'a' + 10;
        else if (b >= 'A' && b <= 'F')
            lo = b - 'A' + 10;
        else
            return -1;
        out[i / 2] = (uint8_t)((hi << 4) | lo);
    }
    return (int)(len / 2);
}

static void run_tail(char **args, int count)
{
    flagset *set = flagset_new("tail");
    char *username = NULL;
    char *password = NULL;
    char *mac = NULL;
    char *ip = NULL;
    char *netmask = NULL;
    char *gateway = NULL;
    char *dhcp = NULL;
    char *ip_string = NULL;
    char *service = NULL;
    char *static_id = NULL;
    char *iv_hex = NULL;
    uint8_t iv[16];
    uint8_t *service_bytes = NULL;
    size_t service_len = 0;
    const char *dhcp_value;
    net_info net;
    tail_options options;
    uint8_t *nonce;
    size_t nonce_len;
    uint8_t *fingerprint;
    size_t fingerprint_len;
    uint8_t *tail;
    size_t tail_len = 0;
    char err[256];
    char normalized[18];

    flagset_string(set, "username", "校园网用户名", "", &username);
    flagset_string(set, "password", "校园网密码", "", &password);
    flagset_string(set, "mac", "本机 MAC", "", &mac);
    flagset_string(set, "ip", "IPv4 地址", "0.0.0.0", &ip);
    flagset_string(set, "netmask", "子网掩码", "0.0.0.0", &netmask);
    flagset_string(set, "gateway", "网关", "0.0.0.0", &gateway);
    flagset_string(set, "dhcp", "DHCP 服务器（默认同网关）", "", &dhcp);
    flagset_string(set, "ip-string", "0x76 IP 字符串（默认同 IP）", "",
                   &ip_string);
    flagset_string(set, "service-name", "0x39 服务名（档案提供）", "", &service);
    flagset_string(set, "static-id", "0x54 静态 ID（档案提供）", "", &static_id);
    flagset_string(set, "iv", "16 字节 IV 的 hex，默认全零", "", &iv_hex);
    parse_flags_or_exit(set, args, count);

    if (!username[0] || !password[0] || !mac[0]) {
        fprintf(stderr, "tail 需要 --username --password --mac\n");
        exit(2);
    }
    memset(iv, 0, sizeof iv);
    if (iv_hex[0]) {
        if (hex_decode(iv_hex, iv, sizeof iv) != 16) {
            fprintf(stderr, "--iv 必须是 16 字节 hex\n");
            exit(2);
        }
    }
    {
        size_t len = strlen(service ? service : "");

        service_bytes = xmalloc(len + 8);
        if (gbk_encode(service ? service : "", len, service_bytes, len + 8,
                       &service_len) != 0) {
            fprintf(stderr, "服务名 GB18030 编码失败: %s\n",
                    gbk_encode_error());
            exit(1);
        }
    }
    dhcp_value = dhcp[0] ? dhcp : gateway;
    memset(&net, 0, sizeof net);
    net.ip = ip;
    net.netmask = netmask;
    net.gateway = gateway;
    net.dhcp = dhcp_value;
    net.ip_string = ip_string;
    net.static_id = (const uint8_t *)static_id;
    net.static_id_len = strlen(static_id);
    nonce = random_hex(16, &nonce_len);
    fingerprint = random_hex(64, &fingerprint_len);
    memset(&options, 0, sizeof options);
    options.header_flag = 1;
    options.nonce = nonce;
    options.nonce_len = nonce_len;
    options.fingerprint = fingerprint;
    options.fingerprint_len = fingerprint_len;
    options.service_name = service_bytes;
    options.service_name_len = service_len;
    tail = xmalloc(1024);
    if (!normalize_mac(mac, normalized)) {
        fprintf(stderr, "生成私有尾失败: MAC 地址无效: %s\n", mac);
        exit(1);
    }
    if (build_tail((const uint8_t *)username, strlen(username),
                   (const uint8_t *)password, strlen(password), mac, &net, iv,
                   &options, tail, 1024, &tail_len) != 0) {
        fprintf(stderr, "生成私有尾失败: %s\n", "私有属性过长");
        exit(1);
    }
    printf("len=%d\n", (int)tail_len);
    {
        char *hex = hex_encode_lower(tail, tail_len);

        printf("%s\n", hex);
        free(hex);
    }
    free(tail);
    free(nonce);
    free(fingerprint);
    free(service_bytes);
    flagset_free(set);
    (void)err;
}

/* ---- selftest ------------------------------------------------------ */

typedef struct {
    int failures;
} selftest_state;

static void check(selftest_state *state, const char *name, int ok,
                  const char *detail)
{
    printf("%-28s %s %s\n", name, ok ? "通过" : "失败", detail);
    if (!ok)
        state->failures++;
}

static void selftest_build_block(uint8_t reauth_seconds, uint8_t *out,
                                 size_t cap, size_t *outlen)
{
    uint8_t plain[15] = {0x00, 0x00, 0x13, 0x11, 0x0A, 0x00, 0x19, 0x59,
                         0x4C, 0x7A, 0x00, 0x00, 0x00, 0x14, 0x00};
    size_t used = 0;

    (void)cap;
    out[used++] = 0x00;
    out[used++] = 0x00;
    out[used++] = 0x13;
    out[used++] = 0x11;
    out[used++] = 0x00;
    out[used++] = 0x02;
    out[used++] = 'O';
    out[used++] = 'K';
    out[used++] = 0x00;
    out[used++] = 0x00;
    out[used++] = 0x13;
    out[used++] = 0x11;
    out[used++] = 0x00;
    out[used++] = 0x00;
    out[used++] = 0x00;
    out[used++] = 0x00;
    out[used++] = 0x00;
    out[used++] = 0x00;
    {
        int i;

        for (i = 0; i < 0x64; i++)
            out[used++] = 0x00;
    }
    out[used++] = 0x00;
    out[used++] = 0x00;
    out[used++] = 0x00;
    out[used++] = 0x13;
    out[used++] = 0x11;
    out[used++] = 0x01;
    out[used++] = 0x00;
    out[used++] = 0x00;
    out[used++] = 0x00;
    out[used++] = 0x13;
    out[used++] = 0x11;
    out[used++] = 0x01;
    out[used++] = 0x01;
    obfuscate(plain, 15);
    memcpy(out + used, plain, 15);
    used += 15;
    out[used++] = 0x00;
    out[used++] = 0x00;
    out[used++] = 0x13;
    out[used++] = 0x11;
    out[used++] = 0x56;
    out[used++] = 0x06;
    out[used++] = 0x00;
    out[used++] = 0x00;
    out[used++] = 0x00;
    out[used++] = reauth_seconds;
    *outlen = used;
}

static void run_selftest(void)
{
    selftest_state state;
    uint8_t buffer[256];
    size_t len;

    memset(&state, 0, sizeof state);

    {
        uint8_t out[16];
        int ok = rc4_transform((const uint8_t *)"Plaintext", 9,
                               (const uint8_t *)"Key", 3, out) &&
                 memcmp(out, (uint8_t[]){0xbb, 0xf3, 0x16, 0xe8, 0xd9, 0x40,
                                         0xaf, 0x0a, 0xd3}, 9) == 0;
        char hex[32];

        hex[0] = '\0';
        {
            char *encoded = hex_encode_lower(out, 9);

            snprintf(hex, sizeof hex, "%s", encoded);
            free(encoded);
        }
        check(&state, "rc4-vector", ok, hex);
    }
    {
        uint8_t digest[16];
        char *hex;

        md4_digest((const uint8_t *)"abc", 3, digest);
        hex = hex_encode_lower(digest, 16);
        check(&state, "md4-vector",
              str_eq(hex, "a448017aaf21d8525fc10ae87aa6729d"), hex);
        free(hex);
    }
    {
        uint8_t auth[16];
        uint8_t peer[16];
        uint8_t nt[24];
        char *hex;

        hex_decode("5B5D7C7D7B3F2F3E3C2C602132262628", auth, 16);
        hex_decode("21402324255E262A28295F2B3A337C7E", peer, 16);
        generate_nt_response(auth, peer, "User", "clientPass", nt);
        hex = hex_encode_lower(nt, 24);
        check(&state, "mschapv2-nt-response",
              str_eq(hex, "82309ecd8d708b5ea08faa3981cd83544233114a3d85d6df"),
              hex);
        free(hex);
    }
    {
        net_info net;
        tail_options options;
        uint8_t *nonce = xmalloc(32);
        uint8_t *fingerprint = xmalloc(128);
        uint8_t iv[16];
        uint8_t *tail = xmalloc(1024);
        size_t tail_len = 0;
        char detail[128];

        memset(nonce, 'A', 32);
        memset(fingerprint, 'B', 128);
        memset(iv, 0, sizeof iv);
        memset(&net, 0, sizeof net);
        net.ip = "192.0.2.100";
        net.netmask = "255.255.255.0";
        net.gateway = "192.0.2.1";
        net.dhcp = "192.0.2.1";
        net.ip_string = "192.0.2.100";
        net.ipv6 = xcalloc(1, 16);
        net.ipv6_len = 16;
        memset(&options, 0, sizeof options);
        options.header_flag = 1;
        options.nonce = nonce;
        options.nonce_len = 32;
        options.fingerprint = fingerprint;
        options.fingerprint_len = 128;
        {
            int rc = build_tail((const uint8_t *)"user", 4,
                                (const uint8_t *)"pass", 4, "aa:bb:cc:dd:ee:ff",
                                &net, iv, &options, tail, 1024, &tail_len);

            snprintf(detail, sizeof detail, "长度=%d 错误=%s", (int)tail_len,
                     rc == 0 ? "<nil>" : "非 nil");
            check(&state, "private-tail", rc == 0 && tail_len == 569, detail);
        }
        free((void *)net.ipv6);
        free(nonce);
        free(fingerprint);
        free(tail);
    }
    {
        uint8_t plain[6] = {0x00, 0x00, 0x13, 0x11, 0x0A, 0x00};
        uint8_t round_trip[6];
        char *hex;
        char *back;

        obfuscate(plain, 6);
        memcpy(round_trip, plain, 6);
        obfuscate(round_trip, 6);
        hex = hex_encode_lower(plain, 6);
        back = hex_encode_lower(round_trip, 6);
        check(&state, "obfuscate-involution",
              str_eq(hex, "ffff3777afff") && str_eq(back, "000013110a00"),
              hex);
        free(hex);
        free(back);
    }
    {
        private_props props;
        int interval_ok;
        int property_ok;

        selftest_build_block(60, buffer, sizeof buffer, &len);
        private_props_parse(buffer, len, &props);
        interval_ok = props.has_section5_interval &&
                      props.section5_interval_ms == 20000;
        property_ok = props.property_count == 1 &&
                      str_eq(props.properties[0].name, "SU_REAUTH_INTERV") &&
                      props.properties[0].has_number &&
                      props.properties[0].number == 60;
        {
            char detail[128];

            snprintf(detail, sizeof detail, "错误=%s 属性=%d",
                     props.error_count == 0 ? "[]" : "有", props.property_count);
            check(&state, "private-properties",
                  props.error_count == 0 && interval_ok && property_ok, detail);
        }
        private_props_free(&props);
    }
    if (state.failures > 0) {
        fprintf(stderr, "selftest 失败: %d\n", state.failures);
        exit(1);
    }
    printf("自检通过\n");
}

/* ---- version ------------------------------------------------------- */

static void run_version(void)
{
    printf("ruijie-auth %s commit=%s cc=%s %s\n", RJ_VERSION, RJ_COMMIT,
           __VERSION__, RJ_PLATFORM);
}

/* ---- main ---------------------------------------------------------- */

int main(int argc, char **argv)
{
    const char *command;

    if (argc < 2) {
        usage();
        return 2;
    }
    command = argv[1];
    if (str_eq(command, "version"))
        run_version();
    else if (str_eq(command, "status"))
        run_status(argv + 2, argc - 2);
    else if (str_eq(command, "log"))
        run_log(argv + 2, argc - 2);
    else if (str_eq(command, "probe"))
        run_probe(argv + 2, argc - 2);
    else if (str_eq(command, "tail"))
        run_tail(argv + 2, argc - 2);
    else if (str_eq(command, "selftest"))
        run_selftest();
    else if (str_eq(command, "daemon"))
        run_daemon(argv + 2, argc - 2);
    else if (str_eq(command, "auth") || str_eq(command, "logoff") ||
             str_eq(command, "pause") || str_eq(command, "resume") ||
             str_eq(command, "reload"))
        run_control(command, argv + 2, argc - 2);
    else if (str_eq(command, "accounts"))
        run_accounts(argv + 2, argc - 2);
    else if (str_eq(command, "servers"))
        run_servers(argv + 2, argc - 2);
    else if (str_eq(command, "discovery"))
        run_discovery(argv + 2, argc - 2);
    else if (str_eq(command, "mac"))
        run_mac(argv + 2, argc - 2);
    else if (str_eq(command, "interfaces"))
        run_interfaces(argv + 2, argc - 2);
    else if (str_eq(command, "profile"))
        run_profile(argv + 2, argc - 2);
    else if (str_eq(command, "help") || str_eq(command, "-h") ||
             str_eq(command, "--help")) {
        usage();
        return 0;
    } else {
        fprintf(stderr, "未知命令: %s\n", command);
        usage();
        return 2;
    }
    return 0;
}
