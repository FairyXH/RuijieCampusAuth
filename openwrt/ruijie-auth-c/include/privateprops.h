/*
 * Server private properties (the block carried by EAP-Success/Failure):
 * a direct port of internal/protocol/privateproperties.go.
 */
#ifndef RUIJIE_PRIVATEPROPS_H
#define RUIJIE_PRIVATEPROPS_H

#include <stddef.h>
#include <stdint.h>

#define PRIVATE_PROPERTY_NAME_MAX 40

typedef struct {
    uint8_t type;
    char name[PRIVATE_PROPERTY_NAME_MAX];
    uint8_t *raw;
    size_t raw_len;
    int has_text;
    char *text;
    int has_number;
    long long number;
    char *hex;
} priv_property;

typedef struct {
    priv_property *properties;
    int property_count;
    char **messages;
    int message_count;
    int has_section2;
    long long section2_value;
    int has_section5_hash;
    long long section5_hash;
    int has_section5_interval;
    long long section5_interval_ms;
    int consumed_bytes;
    char **errors;
    int error_count;
} private_props;

/* Parses the payload that follows the four EAP header bytes. */
void private_props_parse(const uint8_t *payload, size_t len,
                         private_props *out);
void private_props_free(private_props *props);

/* DisplayValue: Text, then Number, then Hex. Caller frees. */
char *private_prop_display(const priv_property *property);
/* First raw value of a property type, or NULL. */
const uint8_t *private_prop_raw(const private_props *props, uint8_t type,
                                size_t *len);
int private_prop_number(const private_props *props, uint8_t type,
                        long long *out);

/* Deep copy, used to hand parsed properties to the daemon layer. */
void private_props_copy(private_props *dst, const private_props *src);

#endif /* RUIJIE_PRIVATEPROPS_H */
