/* Host test for the QDX model band set (main/cat/qdx_model.h) - the hardware
 * TX limit behind cat_qdx_tx_band_ok().
 *
 * gcc -std=c11 -Wall -Wextra -Werror -I main/cat -o qdx_model_test test/qdx_model_harness.c
 *
 * Header-only, so this includes the REAL table and rules.
 */
#include <stdio.h>
#include <string.h>
#include "qdx_model.h"

static int s_bad = 0, s_n = 0;
#define CHECK(cond, msg) do { s_n++; if (!(cond)) { s_bad++; \
    printf("FAIL: %s\n", msg); } } while (0)

#define M(i) ((uint8_t)(QDX_MODEL_MONO_FIRST + (i)))

int main(void)
{
    /* Persisted values: never renumber. */
    CHECK(QDX_MODEL_LOW == 0, "low band is 0 (the default and the old limit)");
    CHECK(QDX_MODEL_HIGH == 1, "high band is 1");
    CHECK(QDX_MODEL_MONO_FIRST == 2, "QDX-M starts at 2");
    CHECK(strcmp(qdx_bands()[0].name, "80") == 0 && strcmp(qdx_bands()[9].name, "10") == 0,
          "band index order 80..10");

    /* Low band: exactly the limit the earlier build hard-coded. */
    const uint8_t L = QDX_MODEL_LOW;
    CHECK(qdx_model_tx_band_ok(L, 3573000, 3573050), "low: 80 m FT8");
    CHECK(qdx_model_tx_band_ok(L, 5357000, 5357050), "low: 60 m FT8");
    CHECK(qdx_model_tx_band_ok(L, 7074000, 7074050), "low: 40 m FT8");
    CHECK(qdx_model_tx_band_ok(L, 10136000, 10136050), "low: 30 m FT8");
    CHECK(qdx_model_tx_band_ok(L, 14074000, 14074050), "low: 20 m FT8");
    CHECK(!qdx_model_tx_band_ok(L, 18100000, 18100050), "low: 17 m refused (the bench mistake)");
    CHECK(!qdx_model_tx_band_ok(L, 28074000, 28074050), "low: 10 m refused");
    CHECK(!qdx_model_tx_band_ok(L, 10000000, 10000050), "low: WWV 10 MHz refused");

    /* Edges: the whole span must fit in one band. */
    CHECK(qdx_model_tx_band_ok(L, 3500000, 3500000), "low: 80 m bottom edge");
    CHECK(qdx_model_tx_band_ok(L, 14350000, 14350000), "low: 20 m top edge");
    CHECK(!qdx_model_tx_band_ok(L, 14349990, 14350010), "low: span over 20 m top edge");
    CHECK(!qdx_model_tx_band_ok(L, 3499990, 3500010), "low: span under 80 m bottom edge");
    CHECK(!qdx_model_tx_band_ok(L, 7074050, 7074000), "hi < lo refused");

    /* High band. */
    const uint8_t H = QDX_MODEL_HIGH;
    CHECK(qdx_model_tx_band_ok(H, 14074000, 14074050), "high: 20 m");
    CHECK(qdx_model_tx_band_ok(H, 18100000, 18100050), "high: 17 m");
    CHECK(qdx_model_tx_band_ok(H, 21074000, 21074050), "high: 15 m");
    CHECK(qdx_model_tx_band_ok(H, 24915000, 24915050), "high: 12 m");
    CHECK(qdx_model_tx_band_ok(H, 28074000, 28074050), "high: 10 m");
    CHECK(qdx_model_tx_band_ok(H, 27255000, 27255050), "high: 11 m in the filters (region guard refuses)");
    CHECK(!qdx_model_tx_band_ok(H, 7074000, 7074050), "high: 40 m refused");
    CHECK(!qdx_model_tx_band_ok(H, 3573000, 3573050), "high: 80 m refused");

    /* QDX-M: one band only. */
    CHECK(qdx_model_tx_band_ok(M(2), 7074000, 7074050), "m40: 40 m");
    CHECK(!qdx_model_tx_band_ok(M(2), 14074000, 14074050), "m40: 20 m refused");
    CHECK(!qdx_model_tx_band_ok(M(2), 3573000, 3573050), "m40: 80 m refused");
    CHECK(qdx_model_tx_band_ok(M(9), 28074000, 28074050), "m10: 10 m");
    CHECK(!qdx_model_tx_band_ok(M(9), 24915000, 24915050), "m10: 12 m refused");

    /* Validity and normalisation. */
    CHECK(!qdx_model_valid(M(8)), "QDX-M 11 m is not a model");
    CHECK(!qdx_model_valid((uint8_t)(QDX_MODEL_MAX + 1)), "past the end is not a model");
    CHECK(!qdx_model_valid(255), "255 (erased NVS) is not a model");
    CHECK(qdx_model_normalize(M(8)) == QDX_MODEL_LOW, "11 m QDX-M normalises to low");
    CHECK(qdx_model_normalize(200) == QDX_MODEL_LOW, "noise normalises to low");
    CHECK(!qdx_model_tx_band_ok(200, 28074000, 28074050), "noise model: limits as low band");
    CHECK(qdx_model_tx_band_ok(200, 7074000, 7074050), "noise model: low band still keys");

    /* String round trip for every valid model; labels present. */
    int nvalid = 0;
    for (unsigned m = 0; m <= 255; m++) {
        if (!qdx_model_valid((uint8_t)m)) continue;
        nvalid++;
        uint8_t back = 99;
        char msg[64];
        snprintf(msg, sizeof msg, "round trip %s", qdx_model_str((uint8_t)m));
        CHECK(qdx_model_parse(qdx_model_str((uint8_t)m), &back) && back == m, msg);
        CHECK(qdx_model_label((uint8_t)m)[0] != '\0', "label present");
    }
    CHECK(nvalid == 11, "11 models: low, high, 9 QDX-M bands");
    {
        uint8_t v = 77;
        CHECK(!qdx_model_parse("m11", &v) && v == 77, "m11 refused, value untouched");
        CHECK(!qdx_model_parse("lowband", &v) && v == 77, "typo refused, value untouched");
        CHECK(!qdx_model_parse(NULL, &v) && v == 77, "NULL refused");
        CHECK(qdx_model_parse("HIGH", &v) && v == QDX_MODEL_HIGH, "case-insensitive");
    }
    CHECK(strcmp(qdx_model_label(QDX_MODEL_LOW), "QDX 80-20 m") == 0, "low label");
    CHECK(strcmp(qdx_model_label(M(2)), "QDX-M 40 m") == 0, "m40 label");

    printf("qdx_model_harness: %d/%d passed\n", s_n - s_bad, s_n);
    return s_bad ? 1 : 0;
}
