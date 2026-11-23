/* Portable VN response syntax regression tests.
 *
 * gcc -I main/cat -o cat_identity_parse_test test/cat_identity_parse_harness.c main/cat/cat_identity_parse.c
 */
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "cat_identity_parse.h"

typedef struct {
    const char *label;
    const void *data;
    size_t len;
    cat_identity_result_t expected;
} test_case_t;

#define CASE(label, text, result) \
    { label, text, sizeof(text) - 1, result }

int main(void)
{
    static const unsigned char embedded_nul[] = {
        'V','N','1','_','1','0','\0',';'
    };

    static const test_case_t cases[] = {
        CASE("QMX documented", "VN1_03_002QMX;", CAT_IDENTITY_QMX),
        CASE("QMX newer", "VN1_04_004QMX;", CAT_IDENTITY_QMX),
        CASE("QDX two parts", "VN1_10;", CAT_IDENTITY_QDX),
        CASE("QDX three parts", "VN1_05_003;", CAT_IDENTITY_QDX),
        CASE("QDX zero patch", "VN1_05_000;", CAT_IDENTITY_QDX),

        CASE("Empty", "", CAT_IDENTITY_UNKNOWN),
        CASE("Query not response", "VN;", CAT_IDENTITY_UNKNOWN),
        CASE("Missing terminator", "VN1_10", CAT_IDENTITY_UNKNOWN),
        CASE("Missing prefix", "1_10;", CAT_IDENTITY_UNKNOWN),
        CASE("Lowercase prefix", "vn1_10;", CAT_IDENTITY_UNKNOWN),
        CASE("Missing major", "VN_10;", CAT_IDENTITY_UNKNOWN),
        CASE("Missing minor", "VN1_;", CAT_IDENTITY_UNKNOWN),
        CASE("Missing patch", "VN1_03_;", CAT_IDENTITY_UNKNOWN),
        CASE("Four components", "VN1_03_002_1;", CAT_IDENTITY_UNKNOWN),
        CASE("Malformed QMX", "VN1_03_QMX;", CAT_IDENTITY_UNKNOWN),
        CASE("QMX misplaced", "VNQMX1_03_002;", CAT_IDENTITY_UNKNOWN),
        CASE("QMX partial suffix", "VN1_03_002QM;", CAT_IDENTITY_UNKNOWN),
        CASE("QMX extra suffix", "VN1_03_002QMXX;", CAT_IDENTITY_UNKNOWN),
        CASE("QMX wrong case", "VN1_03_002qmx;", CAT_IDENTITY_UNKNOWN),
        CASE("Extra CAT command", "VN1_10;TX;", CAT_IDENTITY_UNKNOWN),
        CASE("Leading whitespace", " VN1_10;", CAT_IDENTITY_UNKNOWN),
        CASE("Trailing whitespace", "VN1_10; ", CAT_IDENTITY_UNKNOWN),
        CASE("Nonnumeric major", "VNA_10;", CAT_IDENTITY_UNKNOWN),
        CASE("Extra minor digits", "VN1_1234;", CAT_IDENTITY_UNKNOWN),
        CASE("Extra patch digits", "VN1_03_1234QMX;", CAT_IDENTITY_UNKNOWN),
        {"Embedded NUL", embedded_nul, sizeof(embedded_nul),
            CAT_IDENTITY_UNKNOWN},
        {"NULL pointer", NULL, 8, CAT_IDENTITY_UNKNOWN},
        {"Zero length", "VN1_10;", 0, CAT_IDENTITY_UNKNOWN}
    };

    int failures = 0;
    unsigned count = (unsigned)(sizeof(cases) / sizeof(cases[0]));

    for (unsigned i = 0; i < count; i++) {
        cat_identity_result_t got =
            cat_identity_parse_vn(cases[i].data, cases[i].len);

        if (got != cases[i].expected) {
            printf("FAIL: %s (got %d, expected %d)\n",
                cases[i].label, (int)got, (int)cases[i].expected);
            failures++;
        } else {
            printf("PASS: %s\n", cases[i].label);
        }
    }

    printf("%u cases, %d failures\n", count, failures);
    return failures ? 1 : 0;
}