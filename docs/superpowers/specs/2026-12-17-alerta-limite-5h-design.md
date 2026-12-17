# Alerta de proximidade do limite de 5 h — design

Status: **proposta** (escolhas feitas pelo autor da spec; o usuário pediu "escreve a spec com as suas escolhas" e ainda não revisou). Placa de referência: `waveshare_amoled_216`.

## Intenção

Hoje o aparelho só informa o percentual atual da sessão de 5 h e avisa quando ela **renova** (chime de reset). Falta o aviso mais útil de um medidor de mesa: **"nesse ritmo você vai bater o limite antes de a sessão renovar"**. Quem trabalha com o Claude Code quer saber isso a tempo de segurar o ritmo ou trocar de tarefa, sem ficar olhando o %.

## Objetivos

- Avisar, uma vez por sessão, quando a projeção indicar que o limite (100%) será atingido **antes** do reset e **em menos de 30 min**.
- Mostrar na tela de uso a hora prevista ("Limit ~15:40"), em âmbar, no mesmo estilo da hora absoluta de reset.
- Som opcional, atrelado ao opt-in `chime` que já existe (nada novo para configurar no daemon).
- Lógica pura e testável no host (`pio test -e native`), sem depender de LVGL/BLE.

## Não objetivos

- Não acordar o aparelho do light-sleep para avisar: com o painel apagado e ocioso não há consumo a projetar.
- Não calcular a projeção no daemon nem mudar o payload BLE; o firmware já tem a taxa (`usage_rate_per_hour()`).
- Não cobrir a janela semanal (`w`) nesta versão.
- Não mexer nos daemons Windows/bash (foco no macOS; payload não muda, então eles funcionam igual).

## Antiobjetivos (falha mesmo que "funcione")

- Alerta falso por ruído da taxa (logo após boot, pico curto de uso) ou repetido a cada atualização.
- Alerta tocando com o dado velho (daemon sem API, `ag` alto): a projeção estaria olhando o passado.
- Som numa hora em que o usuário não pediu (respeitar `chime=off`).

## Abordagens consideradas

1. **Projeção no firmware, regra simples com histerese (escolhida).** Usa a taxa que a tela Pace já usa. Funciona offline do daemon, sem mudar o payload, testável no host. Contra: a taxa é local ao aparelho e esquenta em ~4 min após o boot.
2. **Projeção no daemon e envio de flag `al` no payload.** Taxa mais estável (histórico do Mac). Contra: muda o protocolo, exige o daemon novo em todas as plataformas e o aparelho deixa de alertar sozinho; duplica a lógica de ritmo que já existe no firmware.
3. **Alerta por limiar fixo (ex.: 85%/95%).** Trivial. Contra: ignora o ritmo e o tempo até o reset (95% a 2 min do reset não é problema; 70% com ritmo alto é) e a cor aos 85% já existe.

Escolhida: **1**, porque reaproveita o que já existe e não toca o protocolo.

## Design

**Módulo novo** `firmware/src/limit_alert.{h,cpp}` (sem includes de LVGL/BLE):

```
struct LimitAlertState { bool fired; };            // por sessão
struct LimitAlertInput {
    float pct;           // session_pct, 0..100
    float rate_per_hour; // usage_rate_per_hour(); <0 = ainda esquentando
    int   reset_mins;    // minutos até o reset; <0 = desconhecido
    int   data_age_s;    // 0 = dado vivo
};
// Resultado: minutos até 100% (>=0) se há alerta ativo, senão -1.
int limit_alert_eval(const LimitAlertInput&, LimitAlertState*, bool* just_fired);
void limit_alert_reset(LimitAlertState*);          // chamado no reset de sessão
```

**Regra** (constantes no `.h`, fáceis de ajustar):
- Elegível só se: `pct >= 40`, `pct < 100`, `rate_per_hour >= 1.0`, `reset_mins >= 0`, `data_age_s < 60`.
- `mins_to_limit = (100 - pct) / rate_per_hour * 60`.
- **Ativo** se `mins_to_limit <= 30` **e** `mins_to_limit < reset_mins`.
- **Histerese:** depois de disparado, só some quando `mins_to_limit > 45` ou `>= reset_mins` (o banner pode oscilar para fora e voltar sem tocar de novo); `fired` só rearma no reset da sessão (`usage_rate_sample` devolvendo true ou `pct` caindo).
- `just_fired` é verdadeiro **uma vez** por sessão, na primeira transição para ativo.

**Integração (`main.cpp`, no bloco que já trata o payload):** depois de `usage_rate_sample`, chamar `limit_alert_eval`; se `just_fired && usage.chime`, tocar `sound_hal_play_warn()`; passar o resultado a `ui_set_limit_alert(mins_to_limit, local_epoch)`.

**Tela (`ui.cpp`):** com alerta ativo, o rótulo do reset da sessão vira âmbar com "Limit ~15:40" (hora absoluta = `lt` + minutos, mesma formatação 12/24 h de `reset_fmt`). Sem alerta, comportamento atual. Layout do 1.8/C6 segue `compute_layout()`; sem posição nova: reaproveita o rótulo existente.

**Som:** `sound_hal_play_warn()` novo no HAL (`hal/sound_hal.h`), dois toques curtos (distinto da fanfarra de reset). Stub no-op nos boards sem alto-falante (C6), como o `play_reset`.

## Restrições

- O aparelho em light-sleep não avalia nada (BLE desligado); o alerta só vale acordado e recebendo dado.
- Mudança de HAL toca os 4 boards (stubs); build de todos os envs é parte da verificação.
- Mesma regra do projeto: nada de `#ifdef BOARD_*` em código compartilhado.

## Testes (host, Unity)

`firmware/test/test_limit_alert/`: taxa negativa (esquentando) não alerta; `pct<40` não alerta; projeção além do reset não alerta; projeção em 25 min com reset em 120 min alerta e `just_fired` vem uma vez; segunda avaliação não repete; histerese (sobe a 50 min some, volta a 28 min reaparece sem tocar); `data_age_s=120` suprime; reset da sessão rearma; `pct>=100` e `reset_mins<0` não alertam.

## Escolhas minhas (revisar)

- Antecedência de 30 min, rearme a 45 min, `pct` mínimo de 40 e taxa mínima de 1%/h são palpites; ficam como constantes e valem calibrar com uso real.
- Um único nível de alerta (sem "crítico" a 95%): evita irritação; dá para somar depois.
- Som preso ao `chime` existente em vez de um `alert` novo no config.

## Fora desta spec / a decidir depois

- Janela semanal; alerta no tray do macOS; wake do sono para avisar.
