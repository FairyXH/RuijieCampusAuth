#include "transport.h"

#include "net.h"
#include "util.h"

#include <arpa/inet.h>
#include <errno.h>
#include <linux/if_ether.h>
#include <linux/if_packet.h>
#include <net/if.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

struct transport {
    int fd;
    int ifindex;
    char *mac;
};

char *transport_error_text(int saved_errno)
{
    return xstrdup(strerror(saved_errno));
}

static char *hardware_address(const char *name)
{
    struct ifreq ifr;
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    char text[32];

    if (fd < 0)
        return NULL;
    memset(&ifr, 0, sizeof ifr);
    snprintf(ifr.ifr_name, sizeof ifr.ifr_name, "%s", name);
    if (ioctl(fd, SIOCGIFHWADDR, &ifr) != 0) {
        close(fd);
        return NULL;
    }
    close(fd);
    snprintf(text, sizeof text, "%02x:%02x:%02x:%02x:%02x:%02x",
             (unsigned char)ifr.ifr_hwaddr.sa_data[0],
             (unsigned char)ifr.ifr_hwaddr.sa_data[1],
             (unsigned char)ifr.ifr_hwaddr.sa_data[2],
             (unsigned char)ifr.ifr_hwaddr.sa_data[3],
             (unsigned char)ifr.ifr_hwaddr.sa_data[4],
             (unsigned char)ifr.ifr_hwaddr.sa_data[5]);
    return xstrdup(text);
}

transport *transport_open(const char *device, char **err)
{
    char *resolved = NULL;
    char resolve_err[256];
    transport *t;
    struct sockaddr_ll address;
    int protocol;

    *err = NULL;
    if (net_resolve_device(device, &resolved, resolve_err,
                           sizeof resolve_err) != 0) {
        *err = xstrdup(resolve_err);
        return NULL;
    }
    t = xcalloc(1, sizeof *t);
    t->fd = -1;
    t->ifindex = (int)if_nametoindex(resolved);
    if (t->ifindex == 0) {
        sbuf text;

        sbuf_init(&text);
        sbuf_addf(&text, "接口 \"%s\": no such network interface", resolved);
        *err = text.data;
        free(resolved);
        free(t);
        return NULL;
    }
    protocol = htons(ETH_P_PAE);
    t->fd = socket(AF_PACKET, SOCK_RAW | SOCK_CLOEXEC, protocol);
    if (t->fd < 0) {
        sbuf text;

        sbuf_init(&text);
        sbuf_addf(&text, "创建 AF_PACKET 套接字失败: %s", go_errno_text(errno));
        *err = text.data;
        free(resolved);
        free(t);
        return NULL;
    }
    memset(&address, 0, sizeof address);
    address.sll_family = AF_PACKET;
    address.sll_protocol = (uint16_t)protocol;
    address.sll_ifindex = t->ifindex;
    if (bind(t->fd, (struct sockaddr *)&address, sizeof address) != 0) {
        sbuf text;

        sbuf_init(&text);
        sbuf_addf(&text, "绑定 %s 失败: %s", resolved, go_errno_text(errno));
        *err = text.data;
        close(t->fd);
        free(resolved);
        free(t);
        return NULL;
    }
    {
        struct packet_mreq mreq;

        memset(&mreq, 0, sizeof mreq);
        mreq.mr_ifindex = t->ifindex;
        mreq.mr_type = PACKET_MR_PROMISC;
        if (setsockopt(t->fd, SOL_PACKET, PACKET_ADD_MEMBERSHIP, &mreq,
                       sizeof mreq) != 0) {
            int promisc_errno = errno;

            memset(&mreq, 0, sizeof mreq);
            mreq.mr_ifindex = t->ifindex;
            mreq.mr_type = PACKET_MR_MULTICAST;
            mreq.mr_alen = 6;
            mreq.mr_address[0] = 0x01;
            mreq.mr_address[1] = 0x80;
            mreq.mr_address[2] = 0xC2;
            mreq.mr_address[3] = 0x00;
            mreq.mr_address[4] = 0x00;
            mreq.mr_address[5] = 0x03;
            if (setsockopt(t->fd, SOL_PACKET, PACKET_ADD_MEMBERSHIP, &mreq,
                           sizeof mreq) != 0) {
                sbuf text;

                sbuf_init(&text);
                sbuf_addf(&text,
                          "启用混杂模式失败: %s；加入 PAE 组播失败: %s",
                          strerror(promisc_errno), go_errno_text(errno));
                *err = text.data;
                close(t->fd);
                free(resolved);
                free(t);
                return NULL;
            }
        }
    }
    t->mac = hardware_address(resolved);
    if (!t->mac)
        t->mac = xstrdup("");
    free(resolved);
    return t;
}

int transport_send(transport *t, const uint8_t *frame, size_t len)
{
    struct sockaddr_ll address;

    if (!t || t->fd < 0)
        return -1;
    memset(&address, 0, sizeof address);
    address.sll_family = AF_PACKET;
    address.sll_ifindex = t->ifindex;
    if (sendto(t->fd, frame, len, 0, (struct sockaddr *)&address,
               sizeof address) < 0)
        return -1;
    return 0;
}

int transport_recv(transport *t, uint8_t *buffer, size_t cap, size_t *len,
                   int timeout_ms)
{
    struct pollfd pfd;
    int ready;
    struct sockaddr_ll from;
    socklen_t fromlen = sizeof from;
    ssize_t got;

    if (!t || t->fd < 0)
        return -1;
    pfd.fd = t->fd;
    pfd.events = POLLIN;
    ready = poll(&pfd, 1, timeout_ms);
    if (ready < 0)
        return errno == EINTR ? 0 : -1;
    if (ready == 0)
        return 0;
    got = recvfrom(t->fd, buffer, cap, 0, (struct sockaddr *)&from, &fromlen);
    if (got < 0)
        return errno == EINTR || errno == EAGAIN ? 0 : -1;
    if (got == 0)
        return 0;
    if (from.sll_pkttype == PACKET_OUTGOING)
        return 0;
    *len = (size_t)got;
    return 1;
}

int transport_fd(const transport *t)
{
    return t ? t->fd : -1;
}

const char *transport_mac(const transport *t)
{
    return t && t->mac ? t->mac : "";
}

void transport_close(transport *t)
{
    if (!t)
        return;
    if (t->fd >= 0)
        close(t->fd);
    free(t->mac);
    free(t);
}
