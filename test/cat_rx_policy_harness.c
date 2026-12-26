/* Host test for which QDX CAT replies the parser admits (QDX M4).
 *
 * gcc -std=c11 -Wall -Wextra -Werror -I main/cat -o cat_rx_policy_test test/cat_rx_policy_harness.c main/cat/cat_rx_policy.c
 *
 * Links the REAL policy (main/cat/cat_rx_policy.c).
 */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "cat_rx_policy.h"

typedef struct {
    const char *name;
    const char *msg;   /* NULL = null pointer case */
    bool expected;
} test_case_t;

int main(void)
{
    static const test_case_t cases[] = {
        /* Replies to the M3 send allowlist: admitted. */
        {"FA reply",            "FA00014074000;", true},
        {"MD reply",            "MD2;",           true},
        {"FW reply",            "FW3200;",        true},
        {"Q9 on reply",         "Q91;",           true},
        {"Q9 off reply",        "Q90;",           true},
        {"Q3 reply",            "Q30;",           true},
        {"ID reply",            "ID020;",         true},
        {"ID shortest",         "ID;",            true},
        {"IF reply",            "IF00014074000     +0000000002000000 ;", true},
        {"AG reply (whole dB)", "AG21;",          true},

        /* QMX-only or transmit-related replies: dropped. */
        {"TB decoded CW",       "TB000;",         false},
        {"KY buffer",           "KY0;",           false},
        {"MM menu",             "MMCW|CW offset=700;", false},
        {"PC power",            "PC005;",         false},
        {"SW SWR",              "SW100;",         false},
        {"TM clock",            "TM120000;",      false},
        {"GP GPS",              "GP1;",           false},
        {"UI",                  "UI1;",           false},
        {"TQ TX state",         "TQ1;",           false},
        {"TX echo",             "TX;",            false},
        {"RG RF gain",          "RG050;",         false},
        {"error reply",         "?;",             false},
        {"VN (handled before this policy)", "VN1_12;", false},

        /* Malformed. */
        {"no terminator",       "FA00014074000",  false},
        {"prefix only",         "FA",             false},
        {"too short",           "F;",             false},
        {"lowercase",           "fa00014074000;", false},
        {"empty",               "",               false},
        {"null pointer",        NULL,             false},
    };

    int failures = 0;
    unsigned count = (unsigned)(sizeof cases / sizeof cases[0]);
    for (unsigned i = 0; i < count; i++) {
        const test_case_t *t = &cases[i];
        size_t len = t->msg ? strlen(t->msg) : 3;
        bool got = cat_rx_policy_qdx_admits(t->msg, len);
        if (got != t->expected) {
            printf("FAIL: %s\n", t->name);
            failures++;
        } else {
            printf("PASS: %s\n", t->name);
        }
    }
    printf("%u cases, %d failures\n", count, failures);
    return failures ? 1 : 0;
}
