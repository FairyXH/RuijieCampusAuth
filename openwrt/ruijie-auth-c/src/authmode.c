#include "authmode.h"

#include "proto.h"
#include "util.h"

#include <stdlib.h>

int auth_method_parse(const char *value)
{
    char *trimmed = str_trim_dup(value);
    char *without_dashes = str_replace_all(trimmed, "-", "");
    char *without_underscores = str_replace_all(without_dashes, "_", "");
    char *upper;
    int kind = AUTH_EAPMD5;

    free(trimmed);
    free(without_dashes);
    if (without_underscores[0] == '\0') {
        free(without_underscores);
        return AUTH_EAPMD5;
    }
    upper = str_upper_dup(without_underscores);
    if (str_eq(upper, "EAPMD5") || str_eq(upper, "MD5"))
        kind = AUTH_EAPMD5;
    else if (str_eq(upper, "PEAP") || str_eq(upper, "PEAPV0") ||
             str_eq(upper, "PEAPMSCHAPV2"))
        kind = AUTH_PEAPV0;
    else if (str_eq(upper, "PEAPV1"))
        kind = AUTH_PEAPV1;
    else if (str_eq(upper, "EAPTLS") || str_eq(upper, "TLS"))
        kind = AUTH_EAPTLS;
    free(upper);
    free(without_underscores);
    return kind;
}

const char *auth_method_display(int kind)
{
    switch (kind) {
    case AUTH_PEAPV0:
        return "PEAPv0 + MSCHAPv2";
    case AUTH_PEAPV1:
        return "PEAPv1 + MSCHAPv2";
    case AUTH_EAPTLS:
        return "EAP-TLS";
    default:
        return "EAP-MD5";
    }
}

int auth_method_tunnel_mode(int kind)
{
    return kind == AUTH_EAPTLS ? TUNNEL_EAPTLS : TUNNEL_PEAP;
}
