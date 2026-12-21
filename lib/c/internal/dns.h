/* The DNS client: net/dns.c. */
#ifndef DNS_H
#define DNS_H

#include "libc.h"
#include <netinet/in.h>

#define DNS_NAME 256
#define DNS_ADDRESSES 32
enum { DNS_A = 1, DNS_CNAME = 5, DNS_PTR = 12 };

struct dns_result {
    int count;
    struct in_addr addr[DNS_ADDRESSES];
    char name[DNS_NAME];                /* the canonical name; for PTR the answer */
};
/* Returns 0 or an EAI_* error. */
hidden int __dns_lookup(const char *name, int type, struct dns_result *result);
/* Letters, digits, '-' and '_' in labels of 1..63 characters. */
hidden int __dns_valid_name(const char *name);
/* For tests: checks and evaluates a response.  0, EAI_*, or 1: not an answer to
 * this question, 2: `result->name` is an alias that must be asked for. */
int __dns_parse(const uint8_t *msg, size_t len, uint16_t id, const char *name, int type,
                struct dns_result *result);

#endif
