# Saldo e crédito avulso na tela Usage — design

**Data:** 2026-08-04
**Status:** aprovado para planejamento
**Escopo:** `daemon/claude_usage_daemon.py`, `firmware/src/main.cpp`, `firmware/src/ui.cpp`, `firmware/src/data.h`

## Problema

O Cleitin mede uma coisa só: percentual de cota da assinatura Claude. Isso deixa
dois estados reais do usuário invisíveis:

1. **Outro provider ativo.** O Claude Code roda também contra DeepSeek e Kimi
   (via `ANTHROPIC_BASE_URL`, wrappers `claude-ds` / `claude-kimi`). Nesses casos
   o consumo é crédito pré-pago em dinheiro, e a tela mostra a cota de uma
   assinatura que não está sendo usada naquele momento.
2. **Cota estourada, crédito avulso em uso.** Quando a janela de 7 dias esgota,
   a Anthropic passa a servir pelo crédito avulso (*overage*). A tela continua
   dizendo `allowed` e mostrando `0%` de sessão, sem nenhum sinal de que o
   usuário saiu da assinatura e começou a gastar dinheiro.

O segundo caso foi confirmado na conta do usuário durante o levantamento: a
semanal estava em `1.0` / `rejected` e `overage-in-use: true`, e nada disso
aparecia no device.

## Invariante central (não-objetivo)

**Com cota disponível na assinatura Claude, a tela Usage não muda em nenhum
pixel.** Este é o requisito mais importante do design e o critério de aceite
número um. A feature é *aditiva e condicional*: o daemon só emite o campo novo
`alt` nos estados listados abaixo, e o firmware só desvia do caminho atual
quando `alt` está presente. Nenhuma linha do fluxo de renderização existente é
reescrita — apenas um `if` novo é introduzido.

## Gatilho

| Condição | `alt` emitido |
|---|---|
| Provider ativo é DeepSeek ou Kimi (e a chave existe) | saldo restante |
| Claude, `overage-in-use: true`, `overage-status: allowed` | % do crédito avulso + reset |
| Claude, `overage-in-use: true`, `overage-status: rejected` | idem, com flag de bloqueio |
| Claude com cota na assinatura | **campo ausente** |
| Provider não-Claude sem chave configurada | **campo ausente** (+ log do motivo) |

## Fontes de dados (todas verificadas em 2026-08-04)

### Provider ativo

Detectado pelo modelo realmente em uso, não pela configuração:

1. Varre `~/.claude/projects/**/*.jsonl` com `mtime` nos últimos 15 min; pega a
   mensagem de maior `timestamp` que tenha `message.model`; mapeia o prefixo
   (`claude|opus|sonnet|haiku` → claude, `deepseek` → ds, `kimi|moonshot` → kimi).
   `<synthetic>` é ignorado.
2. Sem transcript recente (usuário ocioso), cai para
   `~/.claude/models/models.json` → `current_model.provider`.
3. Sem nenhum dos dois, assume `claude`.

Modelo cujo prefixo não mapeia gera log de aviso com o nome — nunca é
silenciosamente atribuído a um provider.

> **Por que não usar só o `models.json`:** ele grava o modelo *escolhido* no
> `/models`, não o que está rodando. O wrapper `claude-ds` define as variáveis
> de ambiente por sessão sem tocar nesse arquivo, então ele erra sozinho.
> Validado: o protótipo detectou `claude-opus-5, 2s atrás` enquanto o
> `models.json` apontava para `deepseek/deepseek-v4-pro`.

### Saldo DeepSeek

```
GET https://api.deepseek.com/user/balance
Authorization: Bearer <deepseek_api_key>
→ {"is_available":true,"balance_infos":[
     {"currency":"USD","total_balance":"21.88","granted_balance":"0.00",
      "topped_up_balance":"21.88"}]}
```

Usa `balance_infos[0].total_balance` e `currency` (a API informa a moeda).

### Saldo Kimi

```
GET https://api.moonshot.ai/v1/users/me/balance
Authorization: Bearer <moonshot_api_key>
→ {"code":0,"data":{"available_balance":0,"voucher_balance":0,
                    "cash_balance":-0.42422},"status":true}
```

Usa `data.available_balance` — é o que a API declara como gastável, portanto a
leitura acionável. **Decisão registrada:** `cash_balance` (que pode ser
negativo) é ignorado; ver *Suposições* para a consequência.

### Estado do crédito avulso Claude

Headers da resposta que o `poll_api` já faz (nenhuma requisição nova):

| Header | Uso |
|---|---|
| `anthropic-ratelimit-unified-overage-in-use` | gatilho (`"true"`) |
| `anthropic-ratelimit-unified-overage-status` | `allowed` / `rejected` → flag `blk` |
| `anthropic-ratelimit-unified-overage-utilization` | `0.0`–`1.0` → `v` (0–100, clampado) |
| `anthropic-ratelimit-unified-overage-reset` | epoch → `rd` formatado (`"Aug 31"`) |

Esses headers **já chegam hoje e são descartados**: o `poll_api` escolhe entre o
bloco pro e o bloco overage pela presença de `5h-utilization`, e como ele existe
numa conta Pro, todo o bloco overage é ignorado. A correção é ler os campos de
overage *além* dos de assinatura, sem trocar de bloco — a conta continua
`acct: "pro"` e os campos `s`/`sr`/`w`/`wr` seguem intactos.

### Configuração

`deepseek_api_key` e `moonshot_api_key` entram em
`~/.config/claude-usage-monitor/config`, junto do `asana_token` já existente
(arquivo relido a cada poll, sem restart). Saldos são consultados a cada 5 min
(mesma cadência do `ASANA_POLL_SECS`, pois mudam devagar); o estado de overage
sai dos headers do poll de 60s, sem custo extra.

## Contrato do payload

Um objeto cobre os dois casos, no estilo compacto do payload atual:

```jsonc
// saldo de provider de crédito
"alt": {"k":"bal", "p":"ds",     "v":21.88, "cur":"USD"}
"alt": {"k":"bal", "p":"kimi",   "v":0.0,   "cur":"USD"}

// crédito avulso Claude
"alt": {"k":"ovg", "p":"claude", "v":0,  "rd":"Aug 31", "blk":false}
"alt": {"k":"ovg", "p":"claude", "v":100,"rd":"Aug 31", "blk":true}
```

| Campo | Tipo | Significado |
|---|---|---|
| `k` | `"bal"` \| `"ovg"` | discriminador de modo |
| `p` | `"ds"` \| `"kimi"` \| `"claude"` | provider, escolhe o rótulo da pill |
| `v` | número | saldo (`bal`) ou percentual 0–100 (`ovg`) |
| `cur` | string | moeda, só em `bal` |
| `rd` | string | data de reset formatada, só em `ovg` |
| `blk` | bool | crédito esgotado, só em `ovg` |

Rótulos de tela ficam no firmware (como já acontece com `acct` e `st`); o daemon
manda dados, não texto de interface — exceto a data, que segue a convenção do
campo `rd` já existente.

## Firmware

### `data.h`

Campos novos em `UsageData`: `has_alt` (bool), `alt_kind`, `alt_provider`,
`alt_value` (float), `alt_currency[8]`, `alt_reset[12]`, `alt_blocked` (bool).

### `main.cpp`

`parse_json` lê o objeto `alt` no mesmo estilo dos objetos `mi` e `bd` já
existentes: presente → preenche e marca `has_alt = true`; ausente → zera e
`has_alt = false`. Nenhum campo existente é afetado.

### `ui.cpp`

Um branch novo em `ui_update`, antes do branch `data->enterprise`, ativo somente
com `has_alt`. Reaproveita widgets que **já existem** e hoje ficam ocultos em
contas Pro — nenhum widget novo, nenhuma fonte nova, nenhuma alteração em
`compute_layout()`:

| Widget existente | Modo `ovg` | Modo `bal` |
|---|---|---|
| `lbl_session_label` (pill) | `"Extra credits"` | `"DeepSeek"` / `"Kimi"` |
| `lbl_session_pct` | valor em Tiempos 56 | `"US$ 21.88"` em Styrene 48 |
| `lbl_session_pct_sym` | visível (`%`) | oculto |
| `bar_session` | visível, preenchida com `v` | **oculta** |
| `lbl_session_reset` | `"of your extra credits"` | `"remaining"` |
| `lbl_spending_status` | `"Reset Aug 31"` | `"No credit left"` se `v <= 0` |

`panel_weekly` e todo o resto da tela permanecem intocados: a semanal continua
mostrando os 100% que travaram a assinatura, então a tela conta a história
completa em vez de trocar uma informação pela outra.

**Cores.** Vermelho (`COL_RED`) no número, no símbolo e no rodapé quando
`blk == true` (crédito avulso esgotado) ou quando `k == "bal"` e `v <= 0`. Fora
disso, `COL_TEXT` / `COL_DIM` como no resto da tela.

**Sem barra no modo `bal`** — saldo não tem denominador, e preencher uma barra
exigiria inventar um total que a API não fornece.

**Textos em inglês** para não misturar idiomas: a tela já usa `Current`,
`Weekly`, `Resets in`, `of your monthly budget`.

Como todas as posições vêm de `L.usage_reset_y` e afins, o layout compacto
(368×448) acompanha automaticamente pelo breakpoint existente.

## Casos-limite

| Situação | Comportamento |
|---|---|
| Provider não-Claude, chave ausente | `alt` ausente (tela de hoje) + log nomeando a chave que falta |
| Endpoint de saldo fora do ar / HTTP ≠ 200 | mantém último valor por até 15 min; depois omite `alt` e loga |
| Saldo zero ou negativo | renderiza o valor e entra em estado de alerta (vermelho) |
| `overage-utilization` fora de 0–1 | clampado para 0–100, como o `pct()` já faz hoje |
| `overage-reset` ilegível | `rd` vazio; rodapé mostra só o estado, sem data |
| Modelo desconhecido no transcript | log de aviso com o nome; não afeta o `alt` |
| Daemon Windows | não implementa a feature nesta fase; simplesmente não manda `alt`, e o device cai no comportamento de hoje |

## Testes

1. **Invariante de não-regressão (o mais importante).** Screenshot da tela Usage
   com payload sem `alt`, comparado ao baseline versionado em
   `docs/baselines/usage-screen/` (capturado no commit `0623dee`, antes de
   qualquer alteração). Via `./screenshot.sh` no `waveshare_amoled_216` (o C6 não
   tem `LV_USE_SNAPSHOT`).

   **A comparação precisa ser mascarada, não pixel-a-pixel do frame cheio.**
   Medido em hardware: duas capturas consecutivas *sem nenhuma alteração de
   código* diferem em 2.804 de 230.400 pixels (bbox x 143–343, y 376–463),
   por causa da linha de status animada e do dígito de minuto do "Resets in".
   As cinco regiões voláteis e suas coordenadas estão documentadas no
   `README.md` daquele diretório. Um diff de frame cheio falharia sempre e
   treinaria a equipe a ignorar o teste.

   **Item de trabalho no plano:** adicionar um comando serial de injeção de
   payload (p.ex. `feed {json}`, alimentando o mesmo caminho de um write BLE) e
   uma pausa da linha animada durante a captura. Com isso o mesmo payload passa
   a renderizar os mesmos pixels e o diff de frame cheio se torna válido — o que
   serve toda mudança futura de UI, não só esta feature. Até existir, vale o
   diff mascarado.
2. **Tabela de gatilho, uma linha por teste** em `daemon/tests/`, incluindo
   explicitamente o caso "Claude com cota ⇒ `alt` ausente".
3. **Parsing dos três formatos de resposta** (DeepSeek, Kimi, headers de
   overage) a partir de fixtures capturados das APIs reais — os payloads deste
   documento servem de fixture.
4. **Detecção de provider**: transcript recente vence `models.json`;
   `models.json` vence o default; modelo desconhecido gera aviso.
5. **Casos-limite** da tabela acima, com atenção a chave ausente e endpoint
   fora do ar.
6. **Visual dos quatro estados novos** por screenshot no hardware, comparados
   com o mock 1:1 usado na fase de design.

## Suposições e riscos assumidos

1. **A moeda da Kimi é suposta USD.** A API não informa moeda, diferente da
   DeepSeek. `api.moonshot.ai` é o endpoint internacional, o que sustenta a
   suposição, mas não foi possível confirmar porque o saldo da conta está em 0.
   Se a conta for faturada em CNY, o símbolo na tela estará errado. Registrado
   como risco conhecido, não como fato.
2. **`available_balance` esconde dívida.** Com `available: 0` e
   `cash: -0.42`, a tela mostra `0.00`. Decisão consciente: ambos levam à mesma
   ação (recarregar), e `available_balance` é o campo que a API declara como
   gastável. Se algum dia o valor negativo precisar aparecer, a mudança é de uma
   linha no daemon.
3. **Formatação de data não é portável.** `strftime("%b %-d")` funciona em
   macOS/Linux e falha no Windows (`%#d` lá). Se a feature for portada para o
   daemon Windows, a formatação precisa ser feita sem `%-d`.
4. **Nomes curtos de modelo.** Transcripts contêm tanto `claude-opus-5` quanto
   `opus`/`sonnet`/`haiku` puros; o mapeamento por prefixo cobre os dois, mas um
   provider futuro cujo nome comece com esses prefixos seria classificado errado.

## Fora de escopo (follow-ups)

1. **Campo `st` vem do header errado.** O bloco pro usa `5h-status`
   (`allowed`) enquanto o status que manda é `unified-status` (`rejected`) —
   ironicamente, o bloco enterprise do mesmo arquivo já usa o header certo.
   **Não afeta o device**: `st` é gravado em `UsageData` e nunca lido por
   `ui.cpp` (`grep data->status` → zero). O único consumidor real é
   `usage_log.jsonl` → `report.html`, então é bug de relatório. Se corrigido,
   **não deve copiar `unified-status` cru**: `rejected` não significa bloqueado
   (o probe retornou HTTP 200 nesse estado). O valor correto é derivado —
   `allowed` / `overage` / `blocked`.
2. **Paridade do daemon Windows** para toda a feature.
3. **`sr` oscilando 0–4** quando não há sessão ativa: com utilização em zero, o
   header `5h-reset` vem próximo de "agora" e o contador não significa nada.
   Candidato a mandar `-1` (que o firmware já entende como "sem dado") em vez de
   um número sem sentido.
4. **Timeout do write GATT** — já corrigido em trabalho anterior nesta sessão;
   citado aqui apenas para não ser confundido com item pendente.
