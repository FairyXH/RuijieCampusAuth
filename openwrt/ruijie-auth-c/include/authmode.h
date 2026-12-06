/*
 * auth_mode parsing shared by the daemon, status output and selftest:
 * a direct port of protocol.AuthMethodKind (Go).
 */
#ifndef RUIJIE_AUTHMODE_H
#define RUIJIE_AUTHMODE_H

enum {
    AUTH_EAPMD5 = 0,
    AUTH_PEAPV0,
    AUTH_PEAPV1,
    AUTH_EAPTLS
};

int auth_method_parse(const char *value);
const char *auth_method_display(int kind);
int auth_method_tunnel_mode(int kind);

#endif /* RUIJIE_AUTHMODE_H */
