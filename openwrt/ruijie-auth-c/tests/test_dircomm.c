#include "test.h"

#include "dircomm.h"
#include "util.h"

#include <stdlib.h>
#include <string.h>

/* Expected datagrams from internal/dircomm (Go) BuildHeartbeat with
 * service "campus", IP 192.0.2.100, MAC aa:bb:cc:dd:ee:ff,
 * key 01..08 and IV 09..10 (hex 09 0a 0b 0c 0d 0e 0f 10). */
static const char *expected[] = {
    "d72ce77d8edae9b18d180f0842bedfde3c0cd65a99b3cb856a11721c3dd47e9c"
    "672d066f8db96bdf6778f34c0f833ff21f4840fdf130602074a6f514b5659fe5"
    "9e8e33ed75602e11f9e0904ea81fcebf67935fbbc35fc472aa564d150cd3f368"
    "019e0d802a261968598fe4a7a601608d3c30494d672a552496f21f36d46b9c74"
    "f7485245c0a25f910976a33564d0b09f21f8cd1ebde8c2a1d5d07890a72868ed",
    "d72ce77d8edae9b18d180f0842bedfde3c0cd65a99b3cb85925063c03dfc5009"
    "8993d812051ffe7836aaf5d59c261599776d333281b99daf250e46540340b922"
    "353b86715cdafd43e0b87e7965aac9550981a5b94841ceb5b84a4d465002d67f"
    "0a7f41d74699eafcdfc4b6660f69019d9698ae293b7f71606a56e364801add5e"
    "181144faf4debafe52e86d2a712b4eea840339d9350f1f84678b06ac4796d783",
    "d72ce77d8edae9b18d180f0842bedfde3c0cd65a99b3cb85192bae31ff732ace"
    "5443ee7facbaa40e2f1e29f6488918a7a989a4211657a80c9c825998cadbdfce"
    "99a647494c9a3e0be2f3f06cfe7b47e9ffb04b39ebf17dc152abaf8cda294a07"
    "47cd3c687214f69a0e123511750cc9d30662be6a38c6697d0ec7117d7af6808b"
    "b40063dbbdb1ba09a0814d7986a1093bf1b4450b353a71ce44fd871bd619ad8d",
};

void test_dircomm_run(void)
{
    static const uint8_t service[] = "campus";
    static const uint8_t ip[4] = {192, 0, 2, 100};
    static const uint8_t mac[6] = {0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff};
    static const uint8_t key[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    static const uint8_t iv[8] = {9, 10, 11, 12, 13, 14, 15, 16};
    uint8_t packet[512];
    size_t len = 0;
    uint32_t seq;

    for (seq = 1; seq <= 3; seq++) {
        char *hex;

        T_INT(dircomm_build_heartbeat(service, sizeof service - 1, ip, mac,
                                      key, iv, seq, packet, sizeof packet,
                                      &len),
              0);
        hex = hex_encode_lower(packet, len);
        T_STREQ(hex, expected[seq - 1]);
        free(hex);
    }

    {
        char address[64];
        char err[128];

        T_INT(dircomm_parse_server_address(0xAC100001u, 2000, address,
                                           sizeof address, err, sizeof err),
              0);
        T_STREQ(address, "172.16.0.1:2000");
        T_CHECK(dircomm_parse_server_address(0x01020304u, 0, address,
                                             sizeof address, err,
                                             sizeof err) != 0);
        T_CHECK(dircomm_parse_server_address(0x01020304u, 70000, address,
                                             sizeof address, err,
                                             sizeof err) != 0);
    }
}
