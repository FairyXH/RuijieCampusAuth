/*
 * Network device discovery, WAN candidate resolution, IPv4 collection and
 * WAN MAC management: a direct port of internal/netcfg and internal/network.
 */
#ifndef RUIJIE_NET_H
#define RUIJIE_NET_H

#include <stddef.h>

typedef struct {
    char *name;
    char *logical;
    char *mac;
    char *description;
    int carrier;
    int is_wan;
    int order;
} iface_info;

typedef struct {
    iface_info *items;
    int count;
} iface_list;

void iface_list_init(iface_list *list);
void iface_list_free(iface_list *list);
/* Interfaces enumerates usable EAPOL candidates (WAN first, then carrier). */
void iface_collect(iface_list *list);

/* ResolveCandidates maps the configured device list onto netdevs. */
int iface_resolve_candidates(char *const *configured, int count,
                             iface_info **out, int *out_count);
void iface_info_array_free(iface_info *items, int count);

/* ResolveDevice maps a UCI logical interface to its Linux netdev. */
int net_resolve_device(const char *device, char **out, char *err,
                       size_t errcap);

typedef struct {
    char ip[16];
    char netmask[16];
    char gateway[16];
    char dhcp[16];
    char ip_string[16];
} network_info;

/* Collect reads the IPv4 fields used in the private header. */
void net_collect(const char *device, network_info *info);

typedef struct {
    char *section;
    char *device;
    char *configured;
    char *effective;
} mac_info;

void mac_info_free(mac_info *info);
int net_mac_show(const char *section, mac_info *info, char *err,
                 size_t errcap);
int net_mac_set(const char *section, const char *mac, char *err,
                size_t errcap);
int net_mac_clear(const char *section, char *err, size_t errcap);
/* Random returns a locally administered unicast MAC. */
int net_mac_random(char **out, char *err, size_t errcap);

#endif /* RUIJIE_NET_H */
