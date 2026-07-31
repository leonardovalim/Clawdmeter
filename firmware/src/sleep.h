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
