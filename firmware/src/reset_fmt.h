#pragma once
#include <stddef.h>

// Hora absoluta do reset: "Resets 16:10" (mesmo dia), "Resets Thu 02:00" (outro
// dia) ou, em 12 h, "Resets 4:10 PM". `local_epoch` é o epoch de relógio local
// enviado pelo daemon ("lt") no momento do payload; `mins` é o tempo até o reset
// nesse mesmo instante, então o resultado não deriva com o tempo.
// Retorna false (sem tocar no buffer) se não há hora ou reset: o chamador cai
// no formato relativo ("Resets in 1h 52m").
bool format_reset_at(int mins, long local_epoch, int clock_fmt, char* buf, size_t len);
