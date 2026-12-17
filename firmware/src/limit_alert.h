#pragma once

// Alerta "no ritmo atual você bate o limite de 5 h antes do reset".
// Lógica pura (sem LVGL/BLE) pra ser testada no host (pio test -e native).

#define LIMIT_ALERT_MIN_PCT        40.0f   // abaixo disso a projeção é só ruído
#define LIMIT_ALERT_MIN_RATE       1.0f    // %/h mínimo pra projetar
#define LIMIT_ALERT_LEAD_MINS      30      // dispara se o limite vem em <= 30 min
#define LIMIT_ALERT_CLEAR_MINS     45      // depois de ativo, só some acima de 45 min
#define LIMIT_ALERT_MAX_DATA_AGE_S 60      // dado mais velho que isso não projeta

struct LimitAlertState {
    bool fired;    // já tocou nesta sessão
    bool active;   // banner visível (histerese)
};

struct LimitAlertInput {
    float pct;            // session_pct, 0..100
    float rate_per_hour;  // usage_rate_per_hour(); < 0 = ainda esquentando
    int   reset_mins;     // minutos até o reset da sessão; < 0 = desconhecido
    int   data_age_s;     // 0 = dado vivo
};

// Zera o estado (início de sessão / reset da sessão).
void limit_alert_reset(LimitAlertState* st);

// Retorna os minutos até 100% se o alerta está ativo, senão -1. `*just_fired`
// fica true uma única vez por sessão, na primeira ativação (hora de tocar).
int limit_alert_eval(const LimitAlertInput& in, LimitAlertState* st, bool* just_fired);
