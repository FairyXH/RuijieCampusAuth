#include "net.h"

#include "json.h"
#include "proto.h"
#include "util.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

/* ---- command execution --------------------------------------------- */

static char *command_path(const char *name)
{
    const char *path = getenv("PATH");
    static const char *fallbacks[] = {"/sbin", "/usr/sbin", "/bin",
                                      "/usr/bin"};

    if (path) {
        const char *p = path;

        while (*p) {
            const char *colon = strchr(p, ':');
            size_t len = colon ? (size_t)(colon - p) : strlen(p);
            sbuf candidate;

            if (len > 0) {
                sbuf_init(&candidate);
                sbuf_addn(&candidate, p, len);
                sbuf_addc(&candidate, '/');
                sbuf_add(&candidate, name);
                if (access(candidate.data, X_OK) == 0)
                    return candidate.data;
                sbuf_free(&candidate);
            }
            if (!colon)
                break;
            p = colon + 1;
        }
    }
    {
        size_t i;

        for (i = 0; i < sizeof fallbacks / sizeof fallbacks[0]; i++) {
            sbuf candidate;

            sbuf_init(&candidate);
            sbuf_addf(&candidate, "%s/%s", fallbacks[i], name);
            if (access(candidate.data, X_OK) == 0)
                return candidate.data;
            sbuf_free(&candidate);
        }
    }
    return NULL;
}

/* Runs argv, capturing stdout+stderr. Returns the exit status, or -1 with
 * errno set when the process cannot be started. */
static int run_capture(char *const argv[], char **output, size_t *outlen)
{
    int fds[2];
    pid_t pid;
    int status;
    sbuf buffer;

    *output = NULL;
    *outlen = 0;
    if (pipe(fds) != 0)
        return -1;
    pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        return -1;
    }
    if (pid == 0) {
        dup2(fds[1], STDOUT_FILENO);
        dup2(fds[1], STDERR_FILENO);
        close(fds[0]);
        close(fds[1]);
        execv(argv[0], argv);
        _exit(127);
    }
    close(fds[1]);
    sbuf_init(&buffer);
    for (;;) {
        char chunk[1024];
        ssize_t got = read(fds[0], chunk, sizeof chunk);

        if (got < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (got == 0)
            break;
        sbuf_addn(&buffer, chunk, (size_t)got);
    }
    close(fds[0]);
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
        ;
    if (!buffer.data)
        buffer.data = xstrdup("");
    *output = buffer.data;
    *outlen = buffer.len;
    if (WIFEXITED(status))
        return WEXITSTATUS(status);
    if (WIFSIGNALED(status))
        return 128 + WTERMSIG(status);
    return 1;
}

/* run mirrors netcfg.run: builds "name arg arg" error text on failure. */
static int run_command(const char *name, char *const args[], char *err,
                       size_t errcap)
{
    char *path = command_path(name);
    char **argv;
    size_t argc = 0;
    char *output;
    size_t outlen;
    int status;
    int i;

    if (!path) {
        set_error(err, errcap, "找不到命令 %s", name);
        return -1;
    }
    while (args && args[argc])
        argc++;
    argv = xmalloc((argc + 2) * sizeof *argv);
    argv[0] = path;
    for (i = 0; i < (int)argc; i++)
        argv[i + 1] = args[i];
    argv[argc + 1] = NULL;
    status = run_capture(argv, &output, &outlen);
    free(argv);
    free(path);
    if (status == 0) {
        free(output);
        return 0;
    }
    {
        sbuf text;
        char *trimmed;

        sbuf_init(&text);
        sbuf_addf(&text, "%s", name);
        for (i = 0; i < (int)argc; i++)
            sbuf_addf(&text, " %s", args[i]);
        trimmed = str_trim_dup(output ? output : "");
        sbuf_addf(&text, ": exit status %d: %s", status, trimmed);
        set_error(err, errcap, "%s", text.data);
        free(trimmed);
        sbuf_free(&text);
    }
    free(output);
    return -1;
}

static int run_ignore(const char *name, char *const args[])
{
    char *path = command_path(name);
    char **argv;
    size_t argc = 0;
    char *output;
    size_t outlen;
    int i;

    if (!path)
        return -1;
    while (args && args[argc])
        argc++;
    argv = xmalloc((argc + 2) * sizeof *argv);
    argv[0] = path;
    for (i = 0; i < (int)argc; i++)
        argv[i + 1] = args[i];
    argv[argc + 1] = NULL;
    run_capture(argv, &output, &outlen);
    free(output);
    free(argv);
    free(path);
    return 0;
}

static int interface_exists(const char *name)
{
    return name && *name && if_nametoindex(name) != 0;
}

static char *uci_get(const char *section, const char *option)
{
    char *args[5];
    char *path = command_path("uci");
    char **argv;
    char *output;
    size_t outlen;
    int status;

    if (!path)
        return NULL;
    args[0] = "-q";
    args[1] = "get";
    {
        sbuf key;

        sbuf_init(&key);
        sbuf_addf(&key, "network.%s.%s", section, option);
        args[2] = key.data;
        argv = xmalloc(5 * sizeof *argv);
        argv[0] = path;
        argv[1] = args[0];
        argv[2] = args[1];
        argv[3] = args[2];
        argv[4] = NULL;
        status = run_capture(argv, &output, &outlen);
        free(argv);
        sbuf_free(&key);
    }
    free(path);
    if (status != 0) {
        free(output);
        return NULL;
    }
    {
        char *trimmed = str_trim_dup(output);

        free(output);
        return trimmed;
    }
}

/* ---- ubus ---------------------------------------------------------- */

static int read_small_file(const char *path, char *out, size_t cap)
{
    FILE *file = fopen(path, "rb");
    size_t got;

    if (!file)
        return -1;
    got = fread(out, 1, cap - 1, file);
    fclose(file);
    out[got] = '\0';
    return 0;
}

static int interface_flags(const char *name)
{
    struct ifreq ifr;
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    int flags = 0;

    if (fd < 0)
        return 0;
    memset(&ifr, 0, sizeof ifr);
    snprintf(ifr.ifr_name, sizeof ifr.ifr_name, "%s", name);
    if (ioctl(fd, SIOCGIFFLAGS, &ifr) == 0)
        flags = ifr.ifr_flags;
    close(fd);
    return flags;
}

static int carrier_up(const char *name)
{
    char path[256];
    char text[16];

    snprintf(path, sizeof path, "/sys/class/net/%.200s/carrier", name);
    if (read_small_file(path, text, sizeof text) == 0) {
        char *trimmed = str_trim_dup(text);
        int up = trimmed[0] == '1';

        free(trimmed);
        return up;
    }
    return (interface_flags(name) & IFF_RUNNING) != 0;
}

static int is_wan_logical(const char *name)
{
    static const char *names[] = {"wan",   "wan6", "wan_6", "usbwan",
                                  "wwan",  "modem", "lte"};
    size_t i;

    if (!name)
        return 0;
    for (i = 0; i < sizeof names / sizeof names[0]; i++) {
        if (str_eq_ci(name, names[i]))
            return 1;
    }
    return str_starts_with_ci(name, "wan");
}

static char *default_route_interface(void)
{
    FILE *file = fopen("/proc/net/route", "r");
    char line[512];
    int first = 1;

    if (!file)
        return NULL;
    while (fgets(line, sizeof line, file)) {
        char name[64], destination[64];

        if (first) {
            first = 0;
            continue;
        }
        if (sscanf(line, "%63s %63s", name, destination) != 2)
            continue;
        if (!str_eq(destination, "00000000"))
            continue;
        fclose(file);
        return xstrdup(name);
    }
    fclose(file);
    return NULL;
}

static char *default_gateway(const char *iface)
{
    FILE *file = fopen("/proc/net/route", "r");
    char line[512];
    int first = 1;

    if (!file)
        return NULL;
    while (fgets(line, sizeof line, file)) {
        char name[64], destination[64], gateway[64];

        if (first) {
            first = 0;
            continue;
        }
        if (sscanf(line, "%63s %63s %63s", name, destination, gateway) != 3)
            continue;
        if (!str_eq(name, iface) || !str_eq(destination, "00000000"))
            continue;
        {
            unsigned long value = strtoul(gateway, NULL, 16);
            char text[32];
            sbuf out;

            if (value == 0 || value > 0xFFFFFFFFUL)
                continue;
            sbuf_init(&out);
            sbuf_addf(&out, "%lu.%lu.%lu.%lu", value & 0xFF,
                      (value >> 8) & 0xFF, (value >> 16) & 0xFF,
                      (value >> 24) & 0xFF);
            fclose(file);
            snprintf(text, sizeof text, "%s", out.data);
            sbuf_free(&out);
            return xstrdup(text);
        }
    }
    fclose(file);
    return NULL;
}

/* ---- interface list ------------------------------------------------ */

void iface_list_init(iface_list *list)
{
    memset(list, 0, sizeof *list);
}

static void iface_info_free(iface_info *item)
{
    free(item->name);
    free(item->logical);
    free(item->mac);
    free(item->description);
}

void iface_list_free(iface_list *list)
{
    int i;

    for (i = 0; i < list->count; i++)
        iface_info_free(&list->items[i]);
    free(list->items);
    list->items = NULL;
    list->count = 0;
}

void iface_info_array_free(iface_info *items, int count)
{
    int i;

    for (i = 0; i < count; i++)
        iface_info_free(&items[i]);
    free(items);
}

static char *describe_interface(const char *name, const char *logical,
                                int carrier, int is_wan)
{
    sbuf out;

    sbuf_init(&out);
    if (logical && logical[0] && !str_eq(logical, name))
        sbuf_addf(&out, "%s（%s）", name, logical);
    else
        sbuf_add(&out, name);
    if (is_wan)
        sbuf_add(&out, " 校园网 WAN");
    sbuf_add(&out, carrier ? " 已连接" : " 无链路");
    return out.data;
}

static int compare_iface_order(const void *a, const void *b)
{
    const iface_info *left = a;
    const iface_info *right = b;

    return left->order - right->order;
}

static int compare_iface_display(const void *a, const void *b)
{
    const iface_info *left = a;
    const iface_info *right = b;

    if (left->is_wan != right->is_wan)
        return left->is_wan ? -1 : 1;
    if (left->carrier != right->carrier)
        return left->carrier ? -1 : 1;
    {
        int rc = strcmp(left->name, right->name);

        if (rc)
            return rc;
    }
    return left->order - right->order;
}

typedef struct {
    char *device;
    char *logical;
} logical_entry;

typedef struct {
    logical_entry *items;
    int count;
} logical_map;

static void logical_map_add(logical_map *map, const char *device,
                            const char *logical)
{
    int i;

    for (i = 0; i < map->count; i++) {
        if (str_eq(map->items[i].device, device)) {
            free(map->items[i].logical);
            map->items[i].logical = xstrdup(logical);
            return;
        }
    }
    map->items = xrealloc(map->items,
                          (size_t)(map->count + 1) * sizeof *map->items);
    map->items[map->count].device = xstrdup(device);
    map->items[map->count].logical = xstrdup(logical);
    map->count++;
}

static const char *logical_for(logical_map *map, const char *device)
{
    int i;

    for (i = 0; i < map->count; i++) {
        if (str_eq(map->items[i].device, device))
            return map->items[i].logical;
    }
    return NULL;
}

static void logical_map_free(logical_map *map)
{
    int i;

    for (i = 0; i < map->count; i++) {
        free(map->items[i].device);
        free(map->items[i].logical);
    }
    free(map->items);
    memset(map, 0, sizeof *map);
}

/* Loads network.interface dump into the logical map / WAN set. Failures are
 * silently ignored, exactly like the Go code. */
static void load_ubus_interfaces(logical_map *map, char ***wan_devices,
                                 int *wan_count)
{
    char *path = command_path("ubus");
    char *argv[5];
    char *output;
    size_t outlen;
    int status;
    char parse_err[256];
    jval *root;

    *wan_devices = NULL;
    *wan_count = 0;
    if (!path)
        return;
    argv[0] = path;
    argv[1] = "call";
    argv[2] = "network.interface";
    argv[3] = "dump";
    argv[4] = NULL;
    status = run_capture(argv, &output, &outlen);
    free(path);
    if (status != 0) {
        free(output);
        return;
    }
    root = json_parse(output, outlen, parse_err, sizeof parse_err);
    free(output);
    if (!root)
        return;
    if (root->type == JSON_OBJECT) {
        jval *interfaces = json_get(root, "interface");

        if (interfaces && interfaces->type == JSON_ARRAY) {
            size_t i;

            for (i = 0; i < interfaces->count; i++) {
                jval *item = interfaces->items[i];
                char *logical = NULL;
                char *device = NULL;
                char *text;

                if (item->type != JSON_OBJECT)
                    continue;
                if (!json_get_string(item, "interface", &logical))
                    logical = NULL;
                if (json_get_string(item, "l3_device", &text) && text[0])
                    device = xstrdup(text);
                else if (json_get_string(item, "device", &text) && text[0])
                    device = xstrdup(text);
                if (!device)
                    continue;
                logical_map_add(map, device, logical ? logical : "");
                if (is_wan_logical(logical)) {
                    *wan_devices = xrealloc(
                        *wan_devices,
                        (size_t)(*wan_count + 1) * sizeof **wan_devices);
                    (*wan_devices)[*wan_count] = xstrdup(device);
                    (*wan_count)++;
                }
                free(device);
            }
        }
    }
    json_free(root);
}

static int wan_device_contains(char **devices, int count, const char *name)
{
    int i;

    for (i = 0; i < count; i++) {
        if (str_eq(devices[i], name))
            return 1;
    }
    return 0;
}

void iface_collect(iface_list *list)
{
    logical_map map;
    char **wan_devices = NULL;
    int wan_count = 0;
    char *default_route;
    DIR *dir;
    struct dirent *entry;

    iface_list_init(list);
    memset(&map, 0, sizeof map);
    load_ubus_interfaces(&map, &wan_devices, &wan_count);
    default_route = default_route_interface();

    dir = opendir("/sys/class/net");
    if (!dir)
        goto done;
    while ((entry = readdir(dir)) != NULL) {
        char path[512];
        char address[64];
        char index_text[32];
        int flags;
        int index;
        iface_info item;
        const char *logical;
        char *mac;

        if (entry->d_name[0] == '.')
            continue;
        flags = interface_flags(entry->d_name);
        if (flags & IFF_LOOPBACK)
            continue;
        snprintf(path, sizeof path, "/sys/class/net/%.200s/address", entry->d_name);
        if (read_small_file(path, address, sizeof address) != 0)
            continue;
        snprintf(path, sizeof path, "/sys/class/net/%.200s/ifindex", entry->d_name);
        if (read_small_file(path, index_text, sizeof index_text) != 0)
            continue;
        index = atoi(index_text);
        {
            char *trimmed = str_trim_dup(address);

            mac = str_lower_dup(trimmed);
            free(trimmed);
        }
        if (strlen(mac) != 17) {
            free(mac);
            continue;
        }
        logical = logical_for(&map, entry->d_name);
        memset(&item, 0, sizeof item);
        item.name = xstrdup(entry->d_name);
        item.logical = xstrdup(logical ? logical : "");
        item.mac = mac;
        item.carrier = carrier_up(entry->d_name);
        item.is_wan = wan_device_contains(wan_devices, wan_count, entry->d_name) ||
                      (default_route && str_eq(entry->d_name, default_route)) ||
                      is_wan_logical(entry->d_name) ||
                      is_wan_logical(logical) ||
                      str_starts_with(entry->d_name, "wan");
        item.description = describe_interface(entry->d_name, item.logical,
                                              item.carrier, item.is_wan);
        item.order = index;
        list->items = xrealloc(list->items,
                               (size_t)(list->count + 1) * sizeof *list->items);
        list->items[list->count++] = item;
    }
    closedir(dir);

    if (list->count > 1) {
        qsort(list->items, (size_t)list->count, sizeof *list->items,
              compare_iface_order);
        {
            int i;

            for (i = 0; i < list->count; i++)
                list->items[i].order = i;
        }
        qsort(list->items, (size_t)list->count, sizeof *list->items,
              compare_iface_display);
    }

done:
    free(default_route);
    {
        int i;

        for (i = 0; i < wan_count; i++)
            free(wan_devices[i]);
        free(wan_devices);
    }
    logical_map_free(&map);
}

int iface_resolve_candidates(char *const *configured, int count,
                             iface_info **out, int *out_count)
{
    iface_list all;
    iface_info *chosen = NULL;
    int chosen_count = 0;
    int explicit_name = 0;
    int i;
    int j;

    *out = NULL;
    *out_count = 0;
    iface_collect(&all);

    for (i = 0; i < count; i++) {
        char *name = str_trim_dup(configured[i]);
        iface_info match;
        int found = 0;

        if (name[0] == '\0') {
            free(name);
            continue;
        }
        if (str_eq_ci(name, "auto")) {
            for (j = 0; j < all.count; j++) {
                if (all.items[j].is_wan && all.items[j].carrier) {
                    int k;
                    int duplicate = 0;

                    for (k = 0; k < chosen_count; k++) {
                        if (str_eq(chosen[k].name, all.items[j].name))
                            duplicate = 1;
                    }
                    if (duplicate)
                        continue;
                    chosen = xrealloc(chosen,
                                      (size_t)(chosen_count + 1) *
                                          sizeof *chosen);
                    chosen[chosen_count] = all.items[j];
                    chosen[chosen_count].name = xstrdup(all.items[j].name);
                    chosen[chosen_count].logical =
                        xstrdup(all.items[j].logical);
                    chosen[chosen_count].mac = xstrdup(all.items[j].mac);
                    chosen[chosen_count].description =
                        xstrdup(all.items[j].description);
                    chosen_count++;
                }
            }
            free(name);
            continue;
        }
        explicit_name = 1;
        for (j = 0; j < all.count; j++) {
            if (str_eq(all.items[j].name, name) ||
                (all.items[j].logical[0] &&
                 str_eq(all.items[j].logical, name))) {
                match = all.items[j];
                found = 1;
                break;
            }
        }
        if (found) {
            int k;
            int duplicate = 0;

            for (k = 0; k < chosen_count; k++) {
                if (str_eq(chosen[k].name, match.name))
                    duplicate = 1;
            }
            if (!duplicate) {
                chosen = xrealloc(chosen, (size_t)(chosen_count + 1) *
                                              sizeof *chosen);
                chosen[chosen_count] = match;
                chosen[chosen_count].name = xstrdup(match.name);
                chosen[chosen_count].logical = xstrdup(match.logical);
                chosen[chosen_count].mac = xstrdup(match.mac);
                chosen[chosen_count].description = xstrdup(match.description);
                chosen_count++;
            }
        } else {
            chosen = xrealloc(chosen,
                              (size_t)(chosen_count + 1) * sizeof *chosen);
            memset(&chosen[chosen_count], 0, sizeof chosen[chosen_count]);
            chosen[chosen_count].name = xstrdup(name);
            chosen[chosen_count].logical = xstrdup("");
            chosen[chosen_count].mac = xstrdup("");
            chosen[chosen_count].description = xstrdup(name);
            chosen_count++;
        }
        free(name);
    }
    if (!explicit_name && chosen_count == 0) {
        for (j = 0; j < all.count; j++) {
            if (!all.items[j].is_wan)
                continue;
            chosen = xrealloc(chosen,
                              (size_t)(chosen_count + 1) * sizeof *chosen);
            chosen[chosen_count] = all.items[j];
            chosen[chosen_count].name = xstrdup(all.items[j].name);
            chosen[chosen_count].logical = xstrdup(all.items[j].logical);
            chosen[chosen_count].mac = xstrdup(all.items[j].mac);
            chosen[chosen_count].description = xstrdup(all.items[j].description);
            chosen_count++;
        }
    }
    if (chosen_count == 0) {
        for (j = 0; j < all.count; j++) {
            if (!(all.items[j].carrier && all.items[j].is_wan))
                continue;
            chosen = xrealloc(chosen,
                              (size_t)(chosen_count + 1) * sizeof *chosen);
            chosen[chosen_count] = all.items[j];
            chosen[chosen_count].name = xstrdup(all.items[j].name);
            chosen[chosen_count].logical = xstrdup(all.items[j].logical);
            chosen[chosen_count].mac = xstrdup(all.items[j].mac);
            chosen[chosen_count].description = xstrdup(all.items[j].description);
            chosen_count++;
        }
    }

    iface_list_free(&all);
    *out = chosen;
    *out_count = chosen_count;
    return 0;
}

int net_resolve_device(const char *device, char **out, char *err, size_t errcap)
{
    char *path;
    char **argv;
    char *output;
    size_t outlen;
    int status;
    char parse_err[256];
    jval *root;
    char *name = NULL;

    *out = NULL;
    if (interface_exists(device)) {
        *out = xstrdup(device);
        return 0;
    }
    path = command_path("ubus");
    if (!path) {
        set_error(err, errcap, "接口 \"%s\" 不存在: 找不到命令 ubus", device);
        return -1;
    }
    argv = xmalloc(5 * sizeof *argv);
    argv[0] = path;
    argv[1] = "call";
    {
        sbuf key;

        sbuf_init(&key);
        sbuf_addf(&key, "network.interface.%s", device);
        argv[2] = key.data;
        argv[3] = "status";
        argv[4] = NULL;
        status = run_capture(argv, &output, &outlen);
        sbuf_free(&key);
    }
    free(argv);
    free(path);
    if (status != 0) {
        set_error(err, errcap, "接口 \"%s\" 不存在: exit status %d", device,
                  status);
        free(output);
        return -1;
    }
    root = json_parse(output, outlen, parse_err, sizeof parse_err);
    free(output);
    if (!root) {
        set_error(err, errcap, "解析 \"%s\" 的 ubus 状态失败: %s", device,
                  parse_err);
        return -1;
    }
    {
        char *text;

        if (root->type == JSON_OBJECT) {
            if (json_get_string(root, "l3_device", &text) && text[0])
                name = xstrdup(text);
            else if (json_get_string(root, "device", &text) && text[0])
                name = xstrdup(text);
        }
    }
    json_free(root);
    if (!name) {
        set_error(err, errcap, "接口 \"%s\" 没有 l3_device", device);
        return -1;
    }
    if (!interface_exists(name)) {
        set_error(err, errcap, "解析后的设备 \"%s\" 不可用: no such network interface",
                  name);
        free(name);
        return -1;
    }
    *out = name;
    return 0;
}

/* ---- IPv4 collection ----------------------------------------------- */

void net_collect(const char *device, network_info *info)
{
    char *resolved = NULL;
    char err[256];
    struct ifaddrs *addrs = NULL;
    struct ifaddrs *entry;
    char *gateway;

    memset(info, 0, sizeof *info);
    if (net_resolve_device(device, &resolved, err, sizeof err) != 0)
        return;
    if (getifaddrs(&addrs) != 0) {
        free(resolved);
        return;
    }
    for (entry = addrs; entry; entry = entry->ifa_next) {
        if (!entry->ifa_addr || entry->ifa_addr->sa_family != AF_INET)
            continue;
        if (!str_eq(entry->ifa_name, resolved))
            continue;
        inet_ntop(AF_INET, &((struct sockaddr_in *)entry->ifa_addr)->sin_addr,
                  info->ip, sizeof info->ip);
        if (entry->ifa_netmask)
            inet_ntop(AF_INET,
                      &((struct sockaddr_in *)entry->ifa_netmask)->sin_addr,
                      info->netmask, sizeof info->netmask);
        break;
    }
    freeifaddrs(addrs);
    gateway = default_gateway(resolved);
    if (gateway) {
        snprintf(info->gateway, sizeof info->gateway, "%s", gateway);
        snprintf(info->dhcp, sizeof info->dhcp, "%s", gateway);
        free(gateway);
    }
    snprintf(info->ip_string, sizeof info->ip_string, "%s", info->ip);
    free(resolved);
}

/* ---- MAC management ------------------------------------------------ */

void mac_info_free(mac_info *info)
{
    free(info->section);
    free(info->device);
    free(info->configured);
    free(info->effective);
    memset(info, 0, sizeof *info);
}

static const char *section_or_default(const char *section)
{
    const char *trimmed = section ? section : "";

    while (*trimmed == ' ' || *trimmed == '\t' || *trimmed == '\n' ||
           *trimmed == '\r')
        trimmed++;
    return *trimmed ? trimmed : "wan";
}

int net_mac_show(const char *section, mac_info *info, char *err, size_t errcap)
{
    const char *name = section_or_default(section);
    char path[512];
    char address[64];
    char *resolved = NULL;
    char resolve_err[256];

    memset(info, 0, sizeof *info);
    info->section = xstrdup(name);
    info->device = xstrdup(name);
    if (net_resolve_device(name, &resolved, resolve_err, sizeof resolve_err) ==
        0) {
        free(info->device);
        info->device = resolved;
    }
    info->configured = uci_get(name, "macaddr");
    if (!info->configured)
        info->configured = xstrdup("");
    info->effective = xstrdup("");
    snprintf(path, sizeof path, "/sys/class/net/%.200s/address", info->device);
    if (read_small_file(path, address, sizeof address) == 0) {
        char *trimmed = str_trim_dup(address);
        char *lower = str_lower_dup(trimmed);

        free(info->effective);
        info->effective = lower;
        free(trimmed);
    }
    (void)err;
    (void)errcap;
    return 0;
}

int net_mac_set(const char *section, const char *mac, char *err, size_t errcap)
{
    const char *name = section_or_default(section);
    char normalized[18];
    char *args[3];
    sbuf value;

    if (!normalize_mac(mac, normalized)) {
        set_error(err, errcap, "MAC 地址无效: %s", mac);
        return -1;
    }
    sbuf_init(&value);
    sbuf_addf(&value, "network.%s.macaddr=%s", name, normalized);
    args[0] = "set";
    args[1] = value.data;
    args[2] = NULL;
    if (run_command("uci", args, err, errcap) != 0) {
        sbuf_free(&value);
        return -1;
    }
    sbuf_free(&value);
    {
        char *commit[] = {"commit", "network", NULL};

        if (run_command("uci", commit, err, errcap) != 0)
            return -1;
    }
    {
        char *ifup[] = {"ifup", (char *)name, NULL};

        if (run_command("ifup", ifup, err, errcap) != 0)
            return -1;
    }
    return 0;
}

int net_mac_clear(const char *section, char *err, size_t errcap)
{
    const char *name = section_or_default(section);
    sbuf key;

    sbuf_init(&key);
    sbuf_addf(&key, "network.%s.macaddr", name);
    {
        char *args[] = {"-q", "delete", key.data, NULL};

        run_ignore("uci", args);
    }
    sbuf_free(&key);
    {
        char *commit[] = {"commit", "network", NULL};

        if (run_command("uci", commit, err, errcap) != 0)
            return -1;
    }
    {
        char *ifup[] = {"ifup", (char *)name, NULL};

        if (run_command("ifup", ifup, err, errcap) != 0)
            return -1;
    }
    return 0;
}

int net_mac_random(char **out, char *err, size_t errcap)
{
    uint8_t buffer[6];

    if (random_bytes(buffer, sizeof buffer) != 0) {
        set_error(err, errcap, "随机数生成失败");
        return -1;
    }
    buffer[0] = (uint8_t)((buffer[0] & 0xFC) | 0x02);
    {
        sbuf text;

        sbuf_init(&text);
        sbuf_addf(&text, "%02x:%02x:%02x:%02x:%02x:%02x", buffer[0], buffer[1],
                  buffer[2], buffer[3], buffer[4], buffer[5]);
        *out = text.data;
    }
    return 0;
}
