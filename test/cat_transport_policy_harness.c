/* Host test for the QDX send allowlist (main/cat/cat_transport_policy.c).
 *
 * gcc -std=c11 -Wall -Wextra -Werror -I main/cat -o cat_transport_policy_test test/cat_transport_policy_harness.c main/cat/cat_transport_policy.c
 */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "cat_transport_policy.h"

typedef struct { const char *name; const char *cmd; bool expected; } tc_t;

int main(void)
{
    static const tc_t cases[] = {
        /* receive and tuning: allowed */
        {"VN", "VN;", true}, {"ID", "ID;", true},
        {"Q9 query", "Q9;", true}, {"Q9 on", "Q9 1;", true}, {"Q9 off", "Q9 0;", true},
        {"VOX off", "Q3 0;", true}, {"VOX query", "Q3;", true},
        {"RX", "RX;", true},
        {"FA query", "FA;", true}, {"MD query", "MD;", true},
        {"IF query", "IF;", true}, {"FW query", "FW;", true},
        {"FA set", "FA00014062000;", true},
        {"FA set zero", "FA00000000000;", true},
        {"FR0", "FR0;", true}, {"FT0", "FT0;", true},

        /* transmit: refused */
        {"TX", "TX;", false}, {"TX0", "TX0;", false}, {"TQ1", "TQ1;", false},
        {"TA0", "TA0;", false}, {"TA tone", "TA1500;", false},
        {"KY", "KY CQ;", false}, {"VOX on", "Q3 1;", false},
        {"FR1", "FR1;", false}, {"FT1", "FT1;", false},

        /* QMX-only: refused */
        {"MM", "MMCW|CW offset;", false}, {"MU", "MU;", false},
        {"TM", "TM;", false}, {"GP", "GP;", false}, {"UI", "UI;", false},
        {"PC", "PC;", false}, {"SW", "SW;", false}, {"RC", "RC;", false},
        {"AG set", "AG0040;", false}, {"MD set", "MD2;", false},

        /* shape: refused */
        {"combined", "TA0;RX;", false}, {"RX + TX", "RX;TX;", false},
        {"FA 10 digits", "FA0001406200;", false},
        {"FA 12 digits", "FA000014062000;", false},
        {"FA non-digit", "FA0001406200x;", false},
        {"FA then TX", "FA00014062000;TX;", false},
        {"no terminator", "FA", false}, {"lowercase", "rx;", false},
        {"trailing space", "RX; ", false}, {"empty", "", false},
    };
    int fail = 0;
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        bool got = cat_transport_policy_qdx_allows(cases[i].cmd, strlen(cases[i].cmd));
        if (got != cases[i].expected) {
            printf("FAIL %-16s '%s': got %d\n", cases[i].name, cases[i].cmd, got);
            fail++;
        }
    }
    /* NULL and an embedded NUL: length is authoritative */
    if (cat_transport_policy_qdx_allows(NULL, 3)) { printf("FAIL NULL\n"); fail++; }
    static const char nul[] = { 'R', 'X', '\0', ';' };
    if (cat_transport_policy_qdx_allows(nul, sizeof nul)) { printf("FAIL embedded NUL\n"); fail++; }
    /* "RX;" as a 3-byte prefix of a longer buffer must still be judged on len */
    if (cat_transport_policy_qdx_allows("RX;TX;", 6)) { printf("FAIL len 6\n"); fail++; }
    if (!cat_transport_policy_qdx_allows("RX;TX;", 3)) { printf("FAIL len 3\n"); fail++; }
    /* The key window: "TX;" only, and only while it is open. */
    if (!cat_transport_policy_qdx_allows_key("TX;", 3, true))   { printf("FAIL key open\n"); fail++; }
    if (cat_transport_policy_qdx_allows_key("TX;", 3, false))   { printf("FAIL key closed\n"); fail++; }
    if (cat_transport_policy_qdx_allows_key("TX1;", 4, true))   { printf("FAIL TX1\n"); fail++; }
    if (cat_transport_policy_qdx_allows_key("TQ1;", 4, true))   { printf("FAIL TQ1\n"); fail++; }
    if (cat_transport_policy_qdx_allows_key("TX;RX;", 6, true)) { printf("FAIL TX;RX;\n"); fail++; }
    if (cat_transport_policy_qdx_allows_key("RX;", 3, true))    { printf("FAIL RX via key\n"); fail++; }
    if (cat_transport_policy_qdx_allows_key(NULL, 3, true))     { printf("FAIL key NULL\n"); fail++; }

    printf("%s: %zu cases, %d failed\n", fail ? "FAIL" : "PASS",
           sizeof cases / sizeof cases[0] + 4, fail);
    return fail != 0;
}
