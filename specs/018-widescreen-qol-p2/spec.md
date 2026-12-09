# Spec `018`: Widescreen 16:9 e Qualidade de Vida (P2)

- **Status:** `Draft`
- **Criado em:** `2026-12-09`
- **Constituição Aplicável:** `.specify/memory/constitution.md`
- **Origem:** `ANALISE_BUGS_E_MELHORIAS.md` (Fase P2, BUG-07 e seção 5)
- **Bloqueios (verificar na 961004):** RF-02, RF-05 e RF-06 (hooks de código e opções de placa, todos do `cps2recomp`). RF-01, RF-03 e RF-04 dependem de `kWideStages` e de `FarPlanes`, que também vieram da análise. Ver `docs/VERIFICACAO_ENDERECOS_961004.md`.

---

## 1. Objetivo e Motivação
O widescreen atual (`--widescreen`) só amplia o `origin_x`, deixando colunas pretas nas bordas dos palcos. Esta spec define um widescreen real, sem alterar a lógica do jogo, e algumas opções de conveniência no menu e no launcher.

## 2. Requisitos Funcionais (User Stories & Critérios de Aceitação)
- **RF-01 (BUG-07):** Como jogador, quero widescreen sem colunas pretas.
  - **Critério de Aceitação:** no modo "Paredes Invisíveis" (padrão para netplay), o `PpuRenderer` usa `ViewShift` + `FarPlanes` por estágio (`kWideStages[11]`) e nunca mostra colunas pretas em `corners.txt`.
- **RF-02:** Como jogador, quero um modo "Wide Play" opcional.
  - **Critério de Aceitação:** aplica os hooks de câmera (`kCameraKept` + `0x074488`), expande o limite de parede (`0x010806`) e os testes de culling (`0x001ED6`, `0x001F40`). Desligado por padrão.
- **RF-03:** Como jogador, quero o HUD centralizado no widescreen.
  - **Critério de Aceitação:** filtro `ThePanel` mantém barras, retratos e anúncios centralizados com `ViewShift`.
- **RF-04:** Resolução `512×224` (16:9 exato) além de `480×224`.
- **RF-05:** "One Frame Less" experimental (`-16.77 ms` de input lag), opção no menu de pausa e no launcher.
- **RF-06:** Opções de placa no menu e no launcher: Free Play (`0xFF5460`), Straight to Title (`0x075BF2`), Board Settings (`0x000E26`) e Stage Select no Treino (`0x00BAEA` grava `0xFF5113`).

## 3. Contratos de Hardware CPS-2 / Memória M68k
| Endereço / Registrador | Tipo | Descrição Verificada |
|---|---|---|
| `0x001ED6`, `0x001F40` | hook | Culling horizontal de objeto dentro da tela (Wide Play) |
| `0x010806` | hook | Clamp horizontal do lutador na parede (Wide Play) |
| `0x074488` + 16 locais `kCameraKept` | hook | Clamps de câmera por estágio |
| `0x000E26` | hook | Leitura das configurações da EEPROM (Board Settings) |
| `0x00BAEA` | hook | Pós-seleção de estágio (Stage Select no Treino) |
| `0x075BF2` | hook | Tela de título (Straight to Title) |
| `0xFF5113` | `u8` | Estágio atual (`0..10`) |
| `0xFF5460` | `u8` | Flag Free Play |
| `0xFF7A9A` → `0x8040E0` | VRAM/Work RAM | Troca de banco de sprites no VBlank (One Frame Less) |

Todos os endereços devem ser confirmados em `recomp_out/` antes de implementar (Artigo IV).

## 4. Requisitos Não-Funcionais e Invariantes
- **Build:** 0 warnings.
- **Determinismo / Rollback:** widescreen, HUD e filtros são **cosméticos** (Artigo III.3) e não alteram a Work RAM. Wide Play altera a câmera, então precisa de snapshot ou ser só do lado do host, e precisa passar no `xmvsf_rollback_bench`. One Frame Less não pode mudar o estado pós-VBlank.
- **Modo Arcade Puro (Artigo IV.2):** com Wide Play, Free Play, Board Settings e demais opções desligadas, o jogo deve se comportar exatamente como o Arcade original.
- **Segurança Legal:** nada de assets da Capcom nos shaders ou no Git.
- **Controle de Regressão:** um commit por requisito.

## 5. Fora de Escopo (Non-Goals)
- Hooks de Frame Data e anti-KO (Spec de P0/P1).
- Mudanças em `FullMachineState`.

## 6. Estratégia de Verificação
- `tests/movies/corners.txt` nos 11 estágios, com script de detecção de colunas pretas nas bordas.
- `xmvsf_rollback_bench` com e sem Wide Play.
- Testes unitários de configuração (`xmvsf_config.ini`) em `tests/test_core_hal.cpp`.
- **Nota:** a verificação visual é feita no Linux.
