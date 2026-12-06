#define _GNU_SOURCE
#include "netalive.h"

#include <dirent.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
	char *name;
	char *device;
	int up;
} UbusIface;

typedef struct {
	UbusIface *items;
	int n;
} UbusDump;

static void ubus_dump_free(UbusDump *d)
{
	int i;

	for (i = 0; i < d->n; i++) {
		free(d->items[i].name);
		free(d->items[i].device);
	}
	free(d->items);
	d->items = NULL;
	d->n = 0;
}

static UbusDump ubus_dump_interfaces(void)
{
	char *argv[] = { "ubus", "call", "network.interface", "dump", NULL };
	StrBuf out;
	int code = -1;
	UbusDump dump = { NULL, 0 };
	JVal *doc;
	JVal *list;
	int i;

	sb_init(&out);
	if (run_cmd(argv, NULL, 0, &out, 0, &code) != 0 || code != 0) {
		sb_free(&out);
		return dump;
	}
	doc = json_parse(out.data ? out.data : "");
	sb_free(&out);
	if (!doc)
		return dump;
	list = json_get(doc, "interface");
	if (list && list->type == J_ARR) {
		dump.items = xcalloc((size_t)list->n, sizeof(*dump.items));
		for (i = 0; i < list->n; i++) {
			JVal *item = json_at(list, i);
			const char *name;
			const char *l3;
			const char *device;

			if (!item || item->type != J_OBJ)
				continue;
			name = json_str(item, "interface", NULL);
			if (!name || !*name)
				continue;
			l3 = json_str(item, "l3_device", NULL);
			device = json_str(item, "device", NULL);
			dump.items[dump.n].name = xstrdup(name);
			dump.items[dump.n].device =
				xstrdup(l3 && *l3 ? l3 : (device ? device : ""));
			dump.items[dump.n].up = json_bool(item, "up", 0);
			dump.n++;
		}
	}
	json_free(doc);
	return dump;
}

/* Names currently present in /sys/class/net. Returns NULL on failure. */
static char **sys_netdev(int *out_n)
{
	DIR *dir;
	struct dirent *de;
	char **names = NULL;
	int n = 0;
	int cap = 0;

	*out_n = 0;
	dir = opendir("/sys/class/net");
	if (!dir)
		return NULL;
	while ((de = readdir(dir))) {
		if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
			continue;
		if (n == cap) {
			cap = cap ? cap * 2 : 16;
			names = xrealloc(names,
					 (size_t)cap * sizeof(*names));
		}
		names[n++] = xstrdup(de->d_name);
	}
	closedir(dir);
	*out_n = n;
	return names;
}

static int name_in(char **names, int n, const char *key)
{
	int i;

	for (i = 0; i < n; i++) {
		if (!strcmp(names[i], key))
			return 1;
	}
	return 0;
}

char **netdev_resolve(char *const *entries, int n, int *out_n)
{
	UbusDump dump = ubus_dump_interfaces();
	char **devices = NULL;
	int dev_n = 0;
	int dev_cap = 0;
	int i;
	int sys_n = 0;
	char **sys_names;
	char **result;

	for (i = 0; i < n; i++) {
		char *entry = str_trim_dup(entries[i]);
		int j;
		int matched = 0;

		if (!*entry) {
			free(entry);
			continue;
		}
		for (j = 0; j < dump.n; j++) {
			if (!strcmp(dump.items[j].name, entry)) {
				const char *dev = dump.items[j].device;

				if (*dev) {
					if (dev_n == dev_cap) {
						dev_cap = dev_cap ?
								  dev_cap * 2 :
								  8;
						devices = xrealloc(
							devices,
							(size_t)dev_cap *
								sizeof(*devices));
					}
					devices[dev_n++] = xstrdup(dev);
				}
				matched = 1;
				break;
			}
		}
		if (!matched) {
			if (dev_n == dev_cap) {
				dev_cap = dev_cap ? dev_cap * 2 : 8;
				devices = xrealloc(devices,
						   (size_t)dev_cap *
							   sizeof(*devices));
			}
			devices[dev_n++] = xstrdup(entry);
		}
		free(entry);
	}
	ubus_dump_free(&dump);

	sys_names = sys_netdev(&sys_n);

	/* Deduplicate, keep only devices present in /sys/class/net. */
	result = xcalloc((size_t)(dev_n ? dev_n : 1), sizeof(char *));
	int res_n = 0;
	for (i = 0; i < dev_n; i++) {
		if (name_in(result, res_n, devices[i])) {
			free(devices[i]);
			continue;
		}
		if (sys_names && !name_in(sys_names, sys_n, devices[i])) {
			free(devices[i]);
			continue;
		}
		result[res_n++] = devices[i];
	}
	free(devices);
	for (i = 0; i < sys_n; i++)
		free(sys_names[i]);
	free(sys_names);

	/* Lexicographic order. */
	for (i = 1; i < res_n; i++) {
		char *key = result[i];
		int j = i - 1;

		while (j >= 0 && strcmp(result[j], key) > 0) {
			result[j + 1] = result[j];
			j--;
		}
		result[j + 1] = key;
	}
	*out_n = res_n;
	return result;
}

void netdev_free_names(char **names, int n)
{
	int i;

	for (i = 0; i < n; i++)
		free(names[i]);
	free(names);
}

static int iface_cmp(const void *pa, const void *pb)
{
	const NaIface *a = pa;
	const NaIface *b = pb;
	int c = strcmp(a->name, b->name);

	if (c)
		return c;
	return strcmp(a->device, b->device);
}

NaIface *netdev_candidates(int *out_n)
{
	UbusDump dump = ubus_dump_interfaces();
	NaIface *out = NULL;
	int n = 0;
	int cap = 0;
	int i;
	int sys_n = 0;
	char **sys_names;

	for (i = 0; i < dump.n; i++) {
		int j;
		int seen = 0;

		if (!*dump.items[i].device)
			continue;
		for (j = 0; j < n; j++) {
			if (!strcmp(out[j].device, dump.items[i].device)) {
				seen = 1;
				break;
			}
		}
		if (seen)
			continue;
		if (n == cap) {
			cap = cap ? cap * 2 : 8;
			out = xrealloc(out, (size_t)cap * sizeof(*out));
		}
		out[n].name = xstrdup(dump.items[i].name);
		out[n].device = xstrdup(dump.items[i].device);
		out[n].proto = NULL;
		out[n].up = dump.items[i].up;
		out[n].present = 1;
		n++;
	}
	ubus_dump_free(&dump);

	sys_names = sys_netdev(&sys_n);
	for (i = 0; i < sys_n; i++) {
		int seen = 0;
		int j;

		for (j = 0; j < n; j++) {
			if (!strcmp(out[j].device, sys_names[i])) {
				seen = 1;
				break;
			}
		}
		if (seen)
			continue;
		if (n == cap) {
			cap = cap ? cap * 2 : 8;
			out = xrealloc(out, (size_t)cap * sizeof(*out));
		}
		out[n].name = xstrdup("");
		out[n].device = xstrdup(sys_names[i]);
		out[n].proto = NULL;
		/* Go uses present[device] here, which is always true. */
		out[n].up = 1;
		out[n].present = 1;
		n++;
	}
	for (i = 0; i < sys_n; i++)
		free(sys_names[i]);
	free(sys_names);

	qsort(out, (size_t)n, sizeof(*out), iface_cmp);
	*out_n = n;
	return out;
}

void netdev_free_ifaces(NaIface *items, int n)
{
	int i;

	for (i = 0; i < n; i++) {
		free(items[i].name);
		free(items[i].device);
		free(items[i].proto);
	}
	free(items);
}
