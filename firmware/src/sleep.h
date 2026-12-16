#pragma once

// Light-sleep no ocioso (Andar 1 do spec docs/superpowers/specs/2026-07-17-
// battery-optimization-design.md). Quando o idle já apagou o painel
// (STATE_ASLEEP), sleep_tick() derruba BLE/WiFi e entra em
// esp_light_sleep_start(), bloqueando o loop() até um wake real (toque,
// botão lateral, PWR, USB plugado). Boards sem suporte
// (BoardCaps.has_light_sleep == false) retornam na hora e mantêm o
// comportamento antigo (só fade de brilho).
//
// Andar 2 (futuro — deep-sleep escalonado): o while de sleep_cycle() é o
// ponto de extensão. Acumular o tempo total dormido; ao cruzar o limiar
// (~1-2h), trocar a re-entrada em light-sleep por esp_deep_sleep_start()
// com esp_sleep_enable_ext1_wakeup() nos mesmos pinos (GPIO 0/11/18 são
// RTC-capable no S3). Custa um reboot de ~2s no wake — irrelevante depois
// de horas desligado.
void sleep_tick(void);

// Reset da sessão de 5h durante o sono: o BLE fica desligado, então o daemon
// não consegue avisar o firmware. main.cpp arma um deadline (millis absoluto)
// a cada payload; sleep_cycle() acorda quando ele vence e toca o chime. Passe
// armed=false pra desarmar (chime off, sessão ~0%, sem sr).
#include <stdint.h>
void sleep_set_reset_deadline(bool armed, uint32_t deadline_ms);
// true (uma vez) se o chime acabou de tocar pelo deadline — main.cpp usa pra
// não tocar de novo quando o payload pós-wake confirmar o reset.
bool sleep_take_reset_chimed(void);

#ifdef DIAG_SLEEP
void sleep_diag_poll(void);   // manda os tempos do último wake pelo BLE (1x)
void sleep_diag_print(void);  // breadcrumbs (sobrevivem a reboot) + contadores de wake
#endif
