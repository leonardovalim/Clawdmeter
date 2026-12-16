// Testes nativos de usage_rate.cpp (pio test -e native).
#include <unity.h>
#include "usage_rate.h"

static uint32_t fake_ms = 0;
uint32_t millis(void) { return fake_ms; }

void setUp(void) {
    // Esvazia o ring: uma queda grande de pct é tratada como reset de sessão.
    fake_ms = 1000000;
    usage_rate_sample(90.0f);
    fake_ms += 1000;
    usage_rate_sample(0.0f);   // reset → ring recomeça
}
void tearDown(void) {}

// Payload a cada 5 s (como com música tocando, que reenvia o payload inteiro
// a cada TICK) com pct constante por 5 min: a janela de 240 s tem que esquentar
// e o ritmo é 0 — antes ficava preso em -1 ("Medindo ritmo…") porque o ring de
// 6 posições enchia em 25 s.
void test_payload_a_cada_5s_nao_deixa_o_ritmo_cego(void) {
    for (int i = 0; i < 61; i++) {      // 300 s (0 % igual ao que o setUp deixou no ring)
        usage_rate_sample(0.0f);
        fake_ms += 5000;
    }
    TEST_ASSERT_TRUE(usage_rate_per_hour() >= 0.0f);
    TEST_ASSERT_EQUAL_INT(0, usage_rate_group());
}

// 1 %/min real (60 %/h), com amostras a cada 5 s: tem que medir ~60 %/h.
void test_ritmo_real_e_medido_com_payloads_frequentes(void) {
    float pct = 10.0f;
    for (int i = 0; i < 121; i++) {     // 10 min
        usage_rate_sample(pct);
        fake_ms += 5000;
        pct += 1.0f / 12.0f;            // 1 %/min
    }
    float per_hour = usage_rate_per_hour();
    TEST_ASSERT_TRUE(per_hour > 45.0f && per_hour < 75.0f);
    TEST_ASSERT_EQUAL_INT(3, usage_rate_group());
}

// O reset de sessão continua sendo detectado em qualquer amostra, mesmo
// dentro do intervalo mínimo entre amostras.
void test_reset_de_sessao_e_detectado_na_hora(void) {
    fake_ms += 60000;
    usage_rate_sample(80.0f);           // gravada (≥ intervalo mínimo)
    fake_ms += 1000;                    // dentro do intervalo mínimo: o reset vale mesmo assim
    TEST_ASSERT_TRUE(usage_rate_sample(10.0f));
}

void test_primeira_amostra_nunca_e_reset(void) {
    // setUp deixou o ring com 1 amostra; uma subida não é reset.
    fake_ms += 60000;
    TEST_ASSERT_FALSE(usage_rate_sample(5.0f));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_payload_a_cada_5s_nao_deixa_o_ritmo_cego);
    RUN_TEST(test_ritmo_real_e_medido_com_payloads_frequentes);
    RUN_TEST(test_reset_de_sessao_e_detectado_na_hora);
    RUN_TEST(test_primeira_amostra_nunca_e_reset);
    return UNITY_END();
}
