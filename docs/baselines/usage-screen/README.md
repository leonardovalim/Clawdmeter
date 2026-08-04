# Baseline visual da tela Usage — payload sem `alt`

Referência capturada **antes** de qualquer alteração da feature de saldo /
crédito avulso (ver `docs/superpowers/specs/2026-08-04-saldo-multi-provider-design.md`).

Serve um propósito só: sustentar o invariante central daquele design —
**com cota disponível na assinatura Claude (payload sem o campo `alt`), a tela
Usage não muda em nenhum pixel.**

## Metadados da captura

| | |
|---|---|
| Arquivo | `2026-08-04-no-alt-480x480.png` |
| Data / hora | 2026-08-04, ~16:51 (GMT-3) |
| Board | `waveshare_amoled_216` (ESP32-S3, 480×480, CO5300) |
| Commit de firmware | `0623dee` (firmware sem alterações locais) |
| Captura | `./screenshot.sh` via `/dev/cu.usbmodem101` |
| Alimentação | USB conectado — **o ícone de bateria está no estado "carregando"** |

Payload que produziu a tela (linha real do log do daemon, 16:51:44):

```json
{"s":0,"sr":0,"w":100,"wr":68,"st":"allowed","acct":"pro","ok":true,"c":1,"ch":0,
 "hm":[0,0,0,0,0,0,0,0,0,0,0,40,0,0,0,0,0,0,0,0,0,0,0,0],
 "bd":{"sn":"Sprint 34","td":6,"dg":16,"dn":4,"tt":26,
       "bi":[26,23,20,17,14,12,9,6,3,0],"ba":[23,22,-1,-1,-1,-1,-1,-1,-1,-1]}}
```

Note que este payload é um caso interessante por acidente: `w:100` com
`st:"allowed"` é justamente o estado de cota estourada rodando em crédito
avulso, que hoje a tela não sabe representar.

## ⚠️ Este PNG NÃO é um fixture de comparação pixel-a-pixel

`2026-08-04-no-alt-480x480-recapture.png` é a **prova disso**: é uma segunda
captura da mesma tela, minutos depois, com **zero alteração de código**.

```
2.804 pixels diferentes de 230.400
bbox: x 143–343, y 376–463
```

Um diff de frame cheio, portanto, falharia na primeira execução e por motivo
nenhum. Qualquer comparador precisa mascarar as regiões voláteis abaixo.

## Regiões voláteis (mascarar antes de comparar)

Derivadas do código, não da amostra:

| Elemento | Região aproximada (480×480) | Por que varia | Referência |
|---|---|---|---|
| `lbl_anim` (status animado) | y 425–480, largura toda (centralizado) | cicla mensagens ("Schemin…", "Combobulating…") + frames de spinner a cada poucas centenas de ms | `ui.cpp:1275-1279` (`ALIGN_BOTTOM_MID, -15`) |
| `battery_img` | x 412–460, y 30–78 | 5 ícones conforme % e estado de carga | `ui.cpp:1256-1258` (`scr_w-48-margin`, `title_y`) |
| `lbl_session_reset` | x 36–440, y 206–234 | texto "Resets in Xh Ym" muda a cada minuto | painel em `y=100` + pad 12 + `usage_reset_y` 94 |
| `lbl_weekly_reset` | x 36–440, y 372–400 | idem | painel em `y=266` + pad 12 + 94 |
| `lbl_title` | y 30–86, centro | vira relógio se `clock` estiver ligado no config | `ui.cpp:1497` |

Estáveis e portanto **dentro** da comparação: `logo_img` (canto superior
esquerdo, `ui.cpp:1252-1254`, arte estática), geometria e cor dos dois painéis,
posição/estilo das pills, barras e números percentuais.

## Como usar isto de verdade

Duas opções, e a segunda é a que resolve:

1. **Diff mascarado (barato).** Compara tudo fora dos retângulos acima. Pega
   regressão de geometria, fonte, cor e posicionamento — que é exatamente o que
   o invariante afirma. É o mínimo aceitável.
2. **Injeção de payload (rigoroso).** O firmware hoje aceita 5 comandos seriais
   (`screenshot`, `buzz`, `wifi`, `ble`, `portal`) e **nenhum deles injeta
   payload** (`main.cpp:253-267`), então a tela sempre depende do que o daemon
   mandou por último e de valores ao vivo. Um comando novo — p.ex.
   `feed {json}` alimentando o mesmo caminho de um write BLE — mais uma pausa da
   linha animada durante a captura tornaria o mesmo payload sempre renderizar os
   mesmos pixels, e aí o diff de frame cheio passa a valer. Isso serve toda
   mudança futura de UI, não só esta feature.

Enquanto (2) não existir, tratar este PNG como **referência para olho humano** e
usar (1) para automação.
