#pragma once
// Stub mínimo de Arduino.h pros testes nativos (env:native): só o que o código
// testado usa. O relógio é do teste (fake_ms), definido no arquivo de teste.
#include <stdint.h>
uint32_t millis(void);
