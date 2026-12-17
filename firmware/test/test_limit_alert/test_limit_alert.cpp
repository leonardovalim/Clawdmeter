// Testes nativos de limit_alert.cpp (pio test -e native).
#include <unity.h>
#include "limit_alert.h"

// usage_rate.cpp entra no mesmo build nativo e referencia millis().
unsigned long millis() { return 0; }

void setUp(void) {}
void tearDown(void) {}

static LimitAlertInput in(float pct, float rate, int reset, int age = 0) {
    LimitAlertInput i; i.pct = pct; i.rate_per_hour = rate; i.reset_mins = reset; i.data_age_s = age;
    return i;
}

void test_taxa_esquentando_nao_alerta(void) {
    LimitAlertState st; limit_alert_reset(&st); bool jf = false;
    TEST_ASSERT_EQUAL_INT(-1, limit_alert_eval(in(80, -1, 120), &st, &jf));
    TEST_ASSERT_FALSE(jf);
}
void test_pct_baixo_nao_alerta(void) {
    LimitAlertState st; limit_alert_reset(&st); bool jf = false;
    TEST_ASSERT_EQUAL_INT(-1, limit_alert_eval(in(30, 200, 120), &st, &jf));
}
void test_projecao_alem_do_reset_nao_alerta(void) {
    LimitAlertState st; limit_alert_reset(&st); bool jf = false;
    // 60% a 10%/h -> 240 min ate 100%, reset em 100 min
    TEST_ASSERT_EQUAL_INT(-1, limit_alert_eval(in(60, 10, 100), &st, &jf));
    // 90% a 10%/h -> 60 min (> 30) nao alerta
    TEST_ASSERT_EQUAL_INT(-1, limit_alert_eval(in(90, 10, 300), &st, &jf));
}
void test_alerta_dispara_uma_vez(void) {
    LimitAlertState st; limit_alert_reset(&st); bool jf = false;
    // 87.5% a 30%/h -> 25 min; reset em 120
    int m = limit_alert_eval(in(87.5f, 30, 120), &st, &jf);
    TEST_ASSERT_EQUAL_INT(25, m);
    TEST_ASSERT_TRUE(jf);
    m = limit_alert_eval(in(88.0f, 30, 119), &st, &jf);
    TEST_ASSERT_TRUE(m >= 0);
    TEST_ASSERT_FALSE(jf);
}
void test_historese(void) {
    LimitAlertState st; limit_alert_reset(&st); bool jf = false;
    limit_alert_eval(in(87.5f, 30, 120), &st, &jf);          // dispara (25 min)
    // 50% a 60%/h... use pct 70, rate 36 -> 50 min (>45): some
    TEST_ASSERT_EQUAL_INT(-1, limit_alert_eval(in(70, 36, 120), &st, &jf));
    // 40 min: entre 30 e 45 -> como ja disparou, fica fora (so reaparece <=30)
    // volta a 28 min: reaparece sem tocar de novo
    int m = limit_alert_eval(in(86, 30, 120), &st, &jf);     // 28 min
    TEST_ASSERT_EQUAL_INT(28, m);
    TEST_ASSERT_FALSE(jf);
}
void test_dado_velho_suprime(void) {
    LimitAlertState st; limit_alert_reset(&st); bool jf = false;
    TEST_ASSERT_EQUAL_INT(-1, limit_alert_eval(in(87.5f, 30, 120, 120), &st, &jf));
    TEST_ASSERT_FALSE(jf);
}
void test_reset_rearma(void) {
    LimitAlertState st; limit_alert_reset(&st); bool jf = false;
    limit_alert_eval(in(87.5f, 30, 120), &st, &jf);
    limit_alert_reset(&st);
    limit_alert_eval(in(87.5f, 30, 120), &st, &jf);
    TEST_ASSERT_TRUE(jf);
}
void test_limites_invalidos(void) {
    LimitAlertState st; limit_alert_reset(&st); bool jf = false;
    TEST_ASSERT_EQUAL_INT(-1, limit_alert_eval(in(100, 30, 120), &st, &jf));
    TEST_ASSERT_EQUAL_INT(-1, limit_alert_eval(in(87.5f, 30, -1), &st, &jf));
    TEST_ASSERT_EQUAL_INT(-1, limit_alert_eval(in(87.5f, 0.5f, 120), &st, &jf));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_taxa_esquentando_nao_alerta);
    RUN_TEST(test_pct_baixo_nao_alerta);
    RUN_TEST(test_projecao_alem_do_reset_nao_alerta);
    RUN_TEST(test_alerta_dispara_uma_vez);
    RUN_TEST(test_historese);
    RUN_TEST(test_dado_velho_suprime);
    RUN_TEST(test_reset_rearma);
    RUN_TEST(test_limites_invalidos);
    return UNITY_END();
}
