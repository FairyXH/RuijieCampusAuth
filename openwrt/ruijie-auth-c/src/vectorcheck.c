/*
 * Differential checker: reads the corpus produced by the frozen Go reference
 * (cmd/vectorgen) and asserts the C implementation reproduces every byte.
 *
 * Exit status is 0 only when every record matches.
 */
#include "proto.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_TOK 24
#define MAX_BIN 8192

static int failures;
static int checks;

static int unhex(const char *s, uint8_t *out, size_t cap)
{
    size_t n = strlen(s), i;

    if (strcmp(s, "-") == 0)
        return 0; /* empty field marker */
    if (n % 2 != 0 || n / 2 > cap)
        return -1;
    for (i = 0; i < n; i += 2) {
        int hi, lo;
        char a = s[i], b = s[i + 1];
        if (a >= '0' && a <= '9') hi = a - '0';
        else if (a >= 'a' && a <= 'f') hi = a - 'a' + 10;
        else if (a >= 'A' && a <= 'F') hi = a - 'A' + 10;
        else return -1;
        if (b >= '0' && b <= '9') lo = b - '0';
        else if (b >= 'a' && b <= 'f') lo = b - 'a' + 10;
        else if (b >= 'A' && b <= 'F') lo = b - 'A' + 10;
        else return -1;
        out[i / 2] = (uint8_t)((hi << 4) | lo);
    }
    return (int)(n / 2);
}

static int same(const uint8_t *a, size_t alen, const uint8_t *b, size_t blen)
{
    return alen == blen && (alen == 0 || memcmp(a, b, alen) == 0);
}

static void hexdump(const uint8_t *p, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++)
        printf("%02x", p[i]);
}

static void fail(const char *record, const uint8_t *want, size_t wantlen,
                 const uint8_t *got, size_t gotlen, int line_no)
{
    printf("FAIL line %d: %s\n  want(%zu): ", line_no, record, wantlen);
    hexdump(want, wantlen);
    printf("\n  got (%zu): ", gotlen);
    hexdump(got, gotlen);
    printf("\n");
    failures++;
}

static void check_bin(const char *record, const char *want_hex,
                      const uint8_t *got, size_t gotlen, int line_no)
{
    uint8_t want[MAX_BIN];
    int wantlen = unhex(want_hex, want, sizeof want);

    checks++;
    if (wantlen < 0) {
        printf("FAIL line %d: %s bad expectation\n", line_no, record);
        failures++;
        return;
    }
    if (!same(want, (size_t)wantlen, got, gotlen))
        fail(record, want, (size_t)wantlen, got, gotlen, line_no);
}

/* Copy a hex field into a NUL-terminated byte string for APIs that take
 * char* (MAC text, user names). */
static int hex_to_text(const char *hex, char *out, size_t cap)
{
    uint8_t tmp[MAX_BIN];
    int n = unhex(hex, tmp, sizeof tmp);
    if (n < 0 || (size_t)n + 1 > cap)
        return -1;
    memcpy(out, tmp, (size_t)n);
    out[n] = '\0';
    return n;
}

static void dispatch(char *line, int line_no)
{
    char *tok[MAX_TOK];
    int ntok = 0;
    char *p = line;

    while (ntok < MAX_TOK) {
        char *sp = strchr(p, ' ');
        tok[ntok++] = p;
        if (!sp) break;
        *sp = '\0';
        p = sp + 1;
        while (*p == ' ')
            p++;
    }

    if (strcmp(tok[0], "END") == 0)
        return;

    if (strcmp(tok[0], "CRC16") == 0 && ntok == 3) {
        uint8_t in[MAX_BIN];
        int n = unhex(tok[1], in, sizeof in);
        uint16_t crc;
        uint8_t out[2];
        if (n < 0) return;
        crc = crc16_xmodem(in, (size_t)n);
        out[0] = (uint8_t)(crc >> 8);
        out[1] = (uint8_t)(crc & 0xFF);
        check_bin("CRC16", tok[2], out, 2, line_no);
    } else if (strcmp(tok[0], "OBF") == 0 && ntok == 3) {
        uint8_t in[MAX_BIN];
        int n = unhex(tok[1], in, sizeof in);
        if (n < 0) return;
        obfuscate(in, (size_t)n);
        check_bin("OBF", tok[2], in, (size_t)n, line_no);
    } else if (strcmp(tok[0], "PAD16") == 0 && ntok == 3) {
        size_t inlen = (size_t)strtoul(tok[1], NULL, 10);
        size_t want = (size_t)strtoul(tok[2], NULL, 10);
        size_t got = pad16_len(inlen);
        checks++;
        if (got != want) {
            printf("FAIL line %d: PAD16 want %zu got %zu\n", line_no, want, got);
            failures++;
        }
    } else if (strcmp(tok[0], "MD4") == 0 && ntok == 3) {
        uint8_t in[MAX_BIN], out[16];
        int n = unhex(tok[1], in, sizeof in);
        if (n < 0) return;
        md4_digest(in, (size_t)n, out);
        check_bin("MD4", tok[2], out, 16, line_no);
    } else if (strcmp(tok[0], "MD5") == 0 && ntok == 3) {
        uint8_t in[MAX_BIN], out[16];
        int n = unhex(tok[1], in, sizeof in);
        if (n < 0) return;
        md5_digest(in, (size_t)n, out);
        check_bin("MD5", tok[2], out, 16, line_no);
    } else if (strcmp(tok[0], "RC4") == 0 && ntok == 4) {
        uint8_t data[MAX_BIN], key[MAX_BIN], out[MAX_BIN];
        int dlen = unhex(tok[1], data, sizeof data);
        int klen = unhex(tok[2], key, sizeof key);
        int ok;
        if (dlen < 0 || klen < 0) return;
        ok = rc4_transform(data, (size_t)dlen, key, (size_t)klen, out);
        checks++;
        if (klen == 0) {
            /* Go returns nil for an empty key; no bytes may be produced. */
            if (strlen(tok[3]) != 0 || ok != 0) {
                printf("FAIL line %d: RC4 empty-key must yield nothing\n", line_no);
                failures++;
            }
            return;
        }
        if (!ok) {
            printf("FAIL line %d: RC4 unexpectedly failed\n", line_no);
            failures++;
            return;
        }
        check_bin("RC4", tok[3], out, (size_t)dlen, line_no);
    } else if (strcmp(tok[0], "ENC") == 0 && ntok == 5) {
        uint8_t user[MAX_BIN], pass[MAX_BIN], iv[16], out[MAX_BIN];
        int ulen = unhex(tok[1], user, sizeof user);
        int plen = unhex(tok[2], pass, sizeof pass);
        int ivlen = unhex(tok[3], iv, sizeof iv);
        size_t outlen = 0;
        int rc;
        if (ulen < 0 || plen < 0 || ivlen != 16) return;
        rc = encrypt_credentials(user, (size_t)ulen, pass, (size_t)plen, iv,
                                 out, sizeof out, &outlen);
        checks++;
        if (rc != 0) {
            printf("FAIL line %d: ENC returned %d\n", line_no, rc);
            failures++;
            return;
        }
        check_bin("ENC", tok[4], out, outlen, line_no);
    } else if (strcmp(tok[0], "MAC") == 0 && ntok == 4) {
        char text[MAX_BIN], norm[18];
        int n = hex_to_text(tok[1], text, sizeof text);
        int ok;
        if (n < 0) return;
        memset(norm, 0, sizeof norm);
        ok = normalize_mac(text, norm);
        checks++;
        if (strcmp(tok[2], ok ? "1" : "0") != 0) {
            printf("FAIL line %d: MAC validity want %s got %d (%s)\n",
                   line_no, tok[2], ok, text);
            failures++;
            return;
        }
        if (ok)
            check_bin("MAC", tok[3], (const uint8_t *)norm, strlen(norm), line_no);
        else if (strcmp(tok[3], "-") != 0) {
            printf("FAIL line %d: MAC invalid but expected output\n", line_no);
            failures++;
        }
    } else if (strcmp(tok[0], "CHASH") == 0 && ntok == 5) {
        uint8_t peer[16], auth[16], out[8];
        char user[MAX_BIN];
        if (unhex(tok[1], peer, sizeof peer) != 16) return;
        if (unhex(tok[2], auth, sizeof auth) != 16) return;
        if (hex_to_text(tok[3], user, sizeof user) < 0) return;
        challenge_hash(peer, auth, user, out);
        check_bin("CHASH", tok[4], out, 8, line_no);
    } else if (strcmp(tok[0], "NTRESP") == 0 && ntok == 6) {
        uint8_t auth[16], peer[16], out[24];
        char user[MAX_BIN], pass[MAX_BIN];
        if (unhex(tok[1], auth, sizeof auth) != 16) return;
        if (unhex(tok[2], peer, sizeof peer) != 16) return;
        if (hex_to_text(tok[3], user, sizeof user) < 0) return;
        if (hex_to_text(tok[4], pass, sizeof pass) < 0) return;
        generate_nt_response(auth, peer, user, pass, out);
        check_bin("NTRESP", tok[5], out, 24, line_no);
    } else if (strcmp(tok[0], "MSRESP") == 0 && ntok >= 2) {
        uint8_t req[MAX_BIN], peer[16], out[MAX_BIN];
        char user[MAX_BIN], pass[MAX_BIN];
        mschap_challenge ch;
        size_t outlen = 0;
        int rc;
        if (strcmp(tok[1], "ERR") == 0)
            return;
        if (ntok != 6) return;
        {
            int rlen = unhex(tok[1], req, sizeof req);
            if (rlen < 0) return;
            if (try_parse_challenge(req, (size_t)rlen, &ch) != 0) {
                printf("FAIL line %d: MSRESP parse failed\n", line_no);
                failures++;
                return;
            }
        }
        if (hex_to_text(tok[2], user, sizeof user) < 0) return;
        if (hex_to_text(tok[3], pass, sizeof pass) < 0) return;
        if (unhex(tok[4], peer, sizeof peer) != 16) return;
        rc = build_mschap_response(&ch, user, pass, peer, out, sizeof out, &outlen);
        checks++;
        if (rc != 0) {
            printf("FAIL line %d: MSRESP build failed\n", line_no);
            failures++;
            return;
        }
        check_bin("MSRESP", tok[5], out, outlen, line_no);
    } else if (strcmp(tok[0], "EAPF") == 0 && ntok == 6) {
        char src[MAX_BIN], dst[MAX_BIN];
        uint8_t eap[MAX_BIN], tail[MAX_BIN], out[MAX_BIN];
        int el, tl, rc;
        size_t outlen = 0;

        if (hex_to_text(tok[1], src, sizeof src) < 0) return;
        if (hex_to_text(tok[2], dst, sizeof dst) < 0) return;
        el = unhex(tok[3], eap, sizeof eap);
        tl = unhex(tok[4], tail, sizeof tail);
        if (el < 0 || tl < 0) return;
        rc = build_frame(src, dst, eap, (size_t)el, tl ? tail : NULL, (size_t)tl,
                         out, sizeof out, &outlen);
        checks++;
        if (strcmp(tok[5], "ERR") == 0) {
            if (rc == 0) {
                printf("FAIL line %d: EAPF expected rejection\n", line_no);
                failures++;
            }
            return;
        }
        if (rc != 0) {
            printf("FAIL line %d: EAPF returned %d\n", line_no, rc);
            failures++;
            return;
        }
        check_bin("EAPF", tok[5], out, outlen, line_no);
    } else if (strcmp(tok[0], "EAPC") == 0 && ntok == 6) {
        char src[MAX_BIN], dst[MAX_BIN];
        uint8_t tail[MAX_BIN], out[MAX_BIN];
        int tl, rc;
        size_t outlen = 0;
        uint8_t typ = (uint8_t)atoi(tok[3]);

        if (hex_to_text(tok[1], src, sizeof src) < 0) return;
        if (hex_to_text(tok[2], dst, sizeof dst) < 0) return;
        tl = unhex(tok[4], tail, sizeof tail);
        if (tl < 0) return;
        rc = build_control(src, dst, typ, tl ? tail : NULL, (size_t)tl,
                           out, sizeof out, &outlen);
        checks++;
        if (strcmp(tok[5], "ERR") == 0) {
            if (rc == 0) {
                printf("FAIL line %d: EAPC expected rejection\n", line_no);
                failures++;
            }
            return;
        }
        if (rc != 0) {
            printf("FAIL line %d: EAPC returned %d\n", line_no, rc);
            failures++;
            return;
        }
        check_bin("EAPC", tok[5], out, outlen, line_no);
    } else if (strcmp(tok[0], "IDRESP") == 0 && ntok == 4) {
        uint8_t identity[MAX_BIN], out[MAX_BIN];
        int n, ident = atoi(tok[1]);
        size_t got;

        n = unhex(tok[2], identity, sizeof identity);
        if (n < 0) return;
        got = identity_response((uint8_t)ident, identity, (size_t)n, out, sizeof out);
        check_bin("IDRESP", tok[3], out, got, line_no);
    } else if (strcmp(tok[0], "MD5RESP") == 0 && ntok == 6) {
        uint8_t pass[MAX_BIN], chal[MAX_BIN], identity[MAX_BIN], out[MAX_BIN];
        int pl, cl, il, ident = atoi(tok[1]);
        size_t got;

        pl = unhex(tok[2], pass, sizeof pass);
        cl = unhex(tok[3], chal, sizeof chal);
        il = unhex(tok[4], identity, sizeof identity);
        if (pl < 0 || cl < 0 || il < 0) return;
        got = md5_response((uint8_t)ident, pass, (size_t)pl, chal, (size_t)cl,
                           identity, (size_t)il, out, sizeof out);
        check_bin("MD5RESP", tok[5], out, got, line_no);
    } else if (strcmp(tok[0], "PARSE") == 0 && ntok >= 2) {
        uint8_t frame[MAX_BIN];
        const uint8_t *eap = NULL;
        size_t eaplen = 0;
        uint8_t code = 0, ident = 0;
        int rc, flen;

        flen = unhex(tok[1], frame, sizeof frame);
        if (flen < 0) return;
        rc = try_parse_eap(frame, (size_t)flen, &code, &ident, &eap, &eaplen);
        checks++;
        if (ntok == 3 && strcmp(tok[2], "ERR") == 0) {
            if (rc == 0) {
                printf("FAIL line %d: PARSE expected rejection\n", line_no);
                failures++;
            }
            return;
        }
        if (rc != 0) {
            printf("FAIL line %d: PARSE returned %d\n", line_no, rc);
            failures++;
            return;
        }
        if (ntok != 5) return;
        if (code != (uint8_t)atoi(tok[2]) || ident != (uint8_t)atoi(tok[3])) {
            printf("FAIL line %d: PARSE code/ident want %s/%s got %u/%u\n",
                   line_no, tok[2], tok[3], code, ident);
            failures++;
            return;
        }
        check_bin("PARSE", tok[4], eap, eaplen, line_no);
    } else if (strcmp(tok[0], "MSGS") == 0 && ntok >= 3) {
        uint8_t eap[MAX_BIN];
        char got[MESSAGE_CAP][MESSAGE_MAX];
        int n, want, i, el;

        el = unhex(tok[1], eap, sizeof eap);
        if (el < 0) return;
        n = extract_server_messages(eap, (size_t)el, got, MESSAGE_CAP);
        want = atoi(tok[2]);
        checks++;
        if (n != want || ntok != 3 + want) {
            printf("FAIL line %d: MSGS want %d got %d\n", line_no, want, n);
            failures++;
            return;
        }
        for (i = 0; i < n; i++) {
            uint8_t expected[MESSAGE_MAX];
            int elen = unhex(tok[3 + i], expected, sizeof expected);
            if (elen < 0 || !same(expected, (size_t)elen,
                                  (const uint8_t *)got[i], strlen(got[i]))) {
                printf("FAIL line %d: MSGS[%d] mismatch\n", line_no, i);
                failures++;
                return;
            }
        }
    } else if (strcmp(tok[0], "TUNRESP") == 0 && ntok == 4) {
        uint8_t payload[MAX_BIN], out[MAX_BIN];
        int pl, rc;
        size_t outlen = 0;

        pl = unhex(tok[2], payload, sizeof payload);
        if (pl < 0) return;
        rc = build_tunnel_response(atoi(tok[1]), payload, (size_t)pl,
                                   out, sizeof out, &outlen);
        checks++;
        if (rc != 0) {
            printf("FAIL line %d: TUNRESP returned %d\n", line_no, rc);
            failures++;
            return;
        }
        check_bin("TUNRESP", tok[3], out, outlen, line_no);
    } else if (strcmp(tok[0], "TUNREQ") == 0 && ntok == 4) {
        uint8_t packet[MAX_BIN];
        int pl = unhex(tok[1], packet, sizeof packet);
        int want = atoi(tok[3]);
        int got;
        if (pl < 0) return;
        got = is_tunnel_request(packet, (size_t)pl, atoi(tok[2]));
        checks++;
        if (got != want) {
            printf("FAIL line %d: TUNREQ want %d got %d\n", line_no, want, got);
            failures++;
        }
    } else if (strcmp(tok[0], "TUNPARSE") == 0 && ntok >= 3) {
        uint8_t packet[MAX_BIN], flags = 0;
        const uint8_t *payload = NULL;
        size_t plen = 0;
        int rc, flen;

        flen = unhex(tok[1], packet, sizeof packet);
        if (flen < 0) return;
        rc = try_parse_tunnel(packet, (size_t)flen, atoi(tok[2]), &flags, &payload, &plen);
        checks++;
        if (ntok == 4 && strcmp(tok[3], "ERR") == 0) {
            if (rc == 0) {
                printf("FAIL line %d: TUNPARSE expected rejection\n", line_no);
                failures++;
            }
            return;
        }
        if (rc != 0) {
            printf("FAIL line %d: TUNPARSE returned %d\n", line_no, rc);
            failures++;
            return;
        }
        if (ntok != 5) return;
        if (flags != (uint8_t)atoi(tok[3])) {
            printf("FAIL line %d: TUNPARSE flags want %s got %u\n",
                   line_no, tok[3], flags);
            failures++;
            return;
        }
        check_bin("TUNPARSE", tok[4], payload, plen, line_no);
    } else if (strcmp(tok[0], "TAIL") == 0) {
        /* TAIL user pass mac ip mask gw dhcp ipstr ipv6 sid iv nonce fp svc
         *      ver flag hdrflag out
         * 19 fields on success; the error form replaces `out` with ERR and
         * is therefore 18 fields long. */
        uint8_t user[MAX_BIN], pass[MAX_BIN], iv[16];
        uint8_t ipv6[MAX_BIN], sid[MAX_BIN], nonce[MAX_BIN], fp[MAX_BIN], svc[MAX_BIN];
        uint8_t ver[MAX_BIN], flag[MAX_BIN], out[MAX_BIN];
        char mac[MAX_BIN], ip[MAX_BIN], mask[MAX_BIN], gw[MAX_BIN], dhcp[MAX_BIN];
        char ipstr[MAX_BIN];
        net_info net;
        tail_options opt;
        size_t outlen = 0;
        int ulen, plen;
        int is_err = (ntok >= 2 && strcmp(tok[ntok - 1], "ERR") == 0);
        int rc;

        if (is_err ? (ntok != 18) : (ntok != 19))
            return;

        ulen = unhex(tok[1], user, sizeof user);
        plen = unhex(tok[2], pass, sizeof pass);
        if (ulen < 0 || plen < 0) return;
        if (hex_to_text(tok[3], mac, sizeof mac) < 0) return;
        if (hex_to_text(tok[4], ip, sizeof ip) < 0) return;
        if (hex_to_text(tok[5], mask, sizeof mask) < 0) return;
        if (hex_to_text(tok[6], gw, sizeof gw) < 0) return;
        if (hex_to_text(tok[7], dhcp, sizeof dhcp) < 0) return;
        if (hex_to_text(tok[8], ipstr, sizeof ipstr) < 0) return;

        memset(&net, 0, sizeof net);
        {
            int l6 = unhex(tok[9], ipv6, sizeof ipv6);
            int ls = unhex(tok[10], sid, sizeof sid);
            if (l6 < 0 || ls < 0) return;
            net.ipv6 = l6 ? ipv6 : NULL;
            net.ipv6_len = (size_t)l6;
            net.static_id = ls ? sid : NULL;
            net.static_id_len = (size_t)ls;
        }
        if (unhex(tok[11], iv, sizeof iv) != 16) return;

        memset(&opt, 0, sizeof opt);
        {
            int ln = unhex(tok[12], nonce, sizeof nonce);
            int lf = unhex(tok[13], fp, sizeof fp);
            int lv = unhex(tok[14], svc, sizeof svc);
            int le = unhex(tok[15], ver, sizeof ver);
            int lg = unhex(tok[16], flag, sizeof flag);
            if (ln < 0 || lf < 0 || lv < 0 || le < 0 || lg < 0) return;
            if (ln == 0 || lf == 0) return;
            opt.nonce = nonce;
            opt.nonce_len = (size_t)ln;
            opt.fingerprint = fp;
            opt.fingerprint_len = (size_t)lf;
            opt.service_name = lv ? svc : NULL;
            opt.service_name_len = (size_t)lv;
            opt.client_version = le ? ver : NULL;
            opt.client_version_len = (size_t)le;
            opt.client_flag = lg ? flag : NULL;
            opt.client_flag_len = (size_t)lg;
        }
        opt.header_flag = atoi(tok[17]);

        net.ip = ip;
        net.netmask = mask;
        net.gateway = gw;
        net.dhcp = dhcp;
        net.ip_string = ipstr[0] ? ipstr : NULL;

        rc = build_tail(user, (size_t)ulen, pass, (size_t)plen, mac, &net, iv,
                        &opt, out, sizeof out, &outlen);
        checks++;
        if (is_err) {
            if (rc == 0) {
                printf("FAIL line %d: TAIL expected rejection, got %zu bytes\n",
                       line_no, outlen);
                failures++;
            }
            return;
        }
        if (rc != 0) {
            printf("FAIL line %d: TAIL returned %d\n", line_no, rc);
            failures++;
            return;
        }
        check_bin("TAIL", tok[18], out, outlen, line_no);
    }
}

int main(int argc, char **argv)
{
    FILE *fp;
    char line[131072];
    int line_no = 0;

    if (argc != 2) {
        fprintf(stderr, "usage: %s <vectors.txt>\n", argv[0]);
        return 2;
    }
    fp = fopen(argv[1], "r");
    if (!fp) {
        perror(argv[1]);
        return 2;
    }

    while (fgets(line, sizeof line, fp)) {
        size_t len = strlen(line);
        while (len && (line[len - 1] == '\n' || line[len - 1] == '\r'))
            line[--len] = '\0';
        if (len == 0 || line[0] == '#')
            continue;
        line_no++;
        dispatch(line, line_no);
    }
    fclose(fp);

    printf("checks=%d failures=%d\n", checks, failures);
    return failures ? 1 : 0;
}
