#include "config.h"

#include <stdio.h>
#include <string.h>

/* Strict dotted quad. */
bool config_address(const char *s, uint32_t *address)
{
    uint8_t b[4];
    for (int i = 0; i < 4; i++) {
        unsigned v = 0;
        int digits = 0;
        while (*s >= '0' && *s <= '9' && digits < 4) v = v * 10 + (unsigned)(*s++ - '0'), digits++;
        if (!digits || digits > 3 || v > 255) return false;
        b[i] = (uint8_t)v;
        if (i < 3 && *s++ != '.') return false;
    }
    if (*s) return false;
    memcpy(address, b, 4);
    return true;
}
static bool number(const char *s, unsigned max, unsigned *out)
{
    unsigned v = 0;
    if (!*s) return false;
    for (; *s; s++) {
        if (*s < '0' || *s > '9' || v > max) return false;
        v = v * 10 + (unsigned)(*s - '0');
    }
    *out = v;
    return v <= max;
}
static uint32_t prefix_mask(unsigned bits)
{
    uint8_t b[4];
    uint32_t mask;
    for (unsigned i = 0; i < 4; i++) {
        unsigned n = bits > 8 * i ? bits - 8 * i : 0;
        b[i] = n >= 8 ? 255 : (uint8_t)(255u << (8 - n));
    }
    memcpy(&mask, b, 4);
    return mask;
}

/* False: unknown key or bad value. */
static bool apply(struct net_settings *s, const char *key, char *value)
{
    if (!strcmp(key, "mode")) {
        if (!strcmp(value, "dhcp")) s->mode = MODE_DHCP;
        else if (!strcmp(value, "static")) s->mode = MODE_STATIC;
        else if (!strcmp(value, "off")) s->mode = MODE_OFF;
        else return false;
        return true;
    }
    if (!strcmp(key, "address")) {
        char *slash = strchr(value, '/');
        unsigned bits = 0;
        uint32_t address;
        if (slash) {
            *slash = 0;
            if (!number(slash + 1, 32, &bits) || !bits) return false;
        }
        if (!config_address(value, &address)) return false;
        s->address = address;
        if (slash) s->netmask = prefix_mask(bits);
        return true;
    }
    if (!strcmp(key, "netmask")) return config_address(value, &s->netmask);
    if (!strcmp(key, "gateway")) return config_address(value, &s->gateway);
    if (!strcmp(key, "dns")) return config_address(value, &s->dns);
    if (!strcmp(key, "mtu")) return number(value, 65535, &s->mtu) && s->mtu >= 576;
    return false;
}

static char *trim(char *s)
{
    while (*s == ' ' || *s == '\t') s++;
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r')) s[--n] = 0;
    return s;
}
static void complain(char *error, size_t size, int line, const char *what)
{
    if (size && !error[0]) snprintf(error, size, "line %d: %s", line, what);
}

void config_lookup(const char *text, size_t n, const char *interface, struct net_settings *out,
                   char *error, size_t error_size)
{
    memset(out, 0, sizeof(*out));
    if (error_size) error[0] = 0;
    /* General lines first, wherever they are in the file. */
    for (int specific = 0; specific < 2; specific++) {
        int number_of_line = 0;
        for (size_t i = 0; i < n;) {
            char line[256];
            size_t len = 0;
            bool too_long = false;
            for (; i < n && text[i] != '\n'; i++) {
                if (len + 1 < sizeof(line)) line[len++] = text[i] ? text[i] : ' ';
                else too_long = true;
            }
            i++;
            number_of_line++;
            line[len] = 0;
            char *comment = strchr(line, '#');
            if (comment) *comment = 0;
            char *key = trim(line);
            if (!*key) continue;
            char *equals = strchr(key, '=');
            if (!equals || too_long) {
                complain(error, error_size, number_of_line, "expected key = value");
                continue;
            }
            *equals = 0;
            char *value = trim(equals + 1);
            key = trim(key);
            char *dot = strrchr(key, '.');
            if ((dot != NULL) != (specific == 1)) continue;
            if (dot) {
                *dot = 0;
                if (strcmp(key, interface)) continue;
                key = dot + 1;
            }
            if (!apply(out, key, value))
                complain(error, error_size, number_of_line, "unknown key or invalid value");
        }
    }
    if (out->mode == MODE_STATIC && (!out->address || !out->netmask)) {
        out->mode = MODE_OFF;
        if (error_size && !error[0])
            snprintf(error, error_size, "static configuration without address or netmask");
    }
}
