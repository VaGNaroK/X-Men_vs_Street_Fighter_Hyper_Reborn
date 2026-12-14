# Descobertas de Engenharia e Runtime — `xmvsf` Euro 961004

> Consolidação de tudo o que foi **verificado empiricamente** contra a ROM local do usuário
> (*X-Men vs. Street Fighter*, Capcom CPS-2, Euro `961004`, set `xmvsf`) durante a correção
> dos BUG-01 a BUG-08. Data: 2026-12-10.
>
> **Clean-room:** este documento não contém bytes de ROM. Tudo foi medido via
> `xmvsf_extract`, `tools/verify_rom_addresses.py` e sondas temporárias que leem a Work RAM
> em execução. As sondas ficaram fora do repositório (`/tmp`); aqui está a metodologia para
> reproduzir.

---

## 1. Metodologia

1. **Extração limpa:** `xmvsf_extract --rom-dir <roms> --out-dir <tmp>` (nunca no Git) gera
   `rom_data.bin`, `rom_opcodes.bin`, `z80_prog.bin`, `qsound_pcm.bin`, `gfx_4bpp.bin` e
   `manifest.json`.
2. **Verificação estática:** `python3 tools/verify_rom_addresses.py --assets <tmp>` para
   vetores/tabelas/opcodes; `--find <HEX>` para localizar uma sequência (código e dados).
3. **Runtime:** sonda C++ ligada estaticamente às bibliotecas do projeto (`libxmvsf_recomp_game`,
   `libcps2_*`), roda o jogo com um script de inputs e lê a Work RAM frame a frame.
4. **Sequência que chega à luta** (necessária para medir combate; ver §9):
   `coin@500, start@540, LP@600/700/800/900/1000, start@1100/1200`. A seleção de P1 conclui
   (`0xFF5180=7`) e a partida fica ativa (`0xFF5000=8`) por volta do frame 1600.

---

## 2. Identificação da ROM e rótulo (BUG-08)

- Os CRCs do `rom_manifest.cpp` correspondem bit-a-bit ao set **Euro 961004** (a revisão
  competitiva padrão do Fightcade/FBNeo): `xvse.03f=0xDB06413F`, `xvse.04f=0xEF015AEF`,
  `xvs.05a=0x7DB6025D`, `xvs.06a=0xE8E2C75C`, `xmvsf.key=0xD5C07311`.
- O projeto rotulava `961023` em código, launcher, README, packaging e constituição.
  **Corrigido** para `961004`, incluindo `manifest.json` (`"revision": "Euro 961004"`) e a
  API `xmvsf_euro_961004_specs` / `kXmvsfEuro961004Specs`.
- `addon_ram_` (0x660000..0x663FFF) passou a integrar `SaveState` (captura, restauração e
  checksum), fechando o contrato de rollback.

---

## 3. Interrupções e tabelas de ROM (verificadas na 961004)

| Item | Endereço/valor | Evidência |
| :--- | :--- | :--- |
| Vetor Level 2 (VBlank) | `0x68` → **`0x000538`** (não `0x69A`) | O handler em `0x538` faz `MOVE.W ...,0x8040E0` (troca de banco de sprites) e chama sub-rotina. |
| Vetor Level 4 (Raster) | `0x70` → `0x000552` | `xmvsf_extract`. |
| Câmera por estágio | tabela em **`0x002182`**: `0xFF51C0, 0xFF51C0, 0xFF52C0, 0xFF5240, 0xFF5340` | Lida em `0x2182`/`0x1139C`; índice = `+0x30 / 4`. |
| Registros de câmera | X em `base+0x0C`, Y em `base+0x10` | `0xFF524C` acompanha os lutadores (161→89→53→−18 ao encostar na parede). |
| `kAddrCameraX` antigo | `0xFF5124` | **Não referenciado pela ROM e sempre 0** — era um fallback inválido; removido. |
| Pushbox | tabela `0x08B022` | Referenciada em `0x1050A`/`0x5CFB4`. |
| Geometria de caixas | `0x356000` | Referenciada em 6 pontos; fornecida por `+0x6C` de cada objeto. |
| Animações | `0x08A918` | Referenciada em `0x1039C`/`0x103D4`/`0x1112E`/`0x81DC2`/`0x82E8C`. |
| RNG | rotina `0x001608`, `DIVS.W` em **`0x001614`** (`81FC 7FED`), store em `0x00161A` | `--find`. |
| Dano | `SUB.W D5,0x210(A6)` em **`0x155A2`** e **`0x15B6A`** | `--find` (base do anti-KO do treino). |

> **Nota sobre `0x01E7EC`:** não é a tabela de câmera. O código lê `MOVEA.L (0,A0),A0` a partir
> dele (ponteiro intermediário; primeiro item = 0). A verificação antiga de "ponteiro dentro da
> ROM" estava errada e foi substituída pela checagem da tabela real em `0x2182` (visão de código).

---

## 4. Estrutura do lutador (medida em runtime)

Offsets relativos a `0xFF4000`/`0xFF4400` (Point), `0xFF4800`/`0xFF4C00` (Partner):

| Offset | Tipo | Significado verificado |
| :--- | :--- | :--- |
| `+0x06` | `u16` | Controle (0 = próprio; `0x0C` durante hit). |
| `+0x0C` / `+0x10` | `i16` | X / Y (mundo). |
| `+0x30` | `u8` | Offset de byte na tabela de câmera (nesta ROM `12` → record `0xFF5240`). |
| `+0x4B` | `u8` | **bit0 = 1 → direita**; **bit1 = flip vertical** (raro: 16 frames no teste). |
| `+0x64` | `u8` | Fase de ataque: `0x80` (startup/ativo), `0x40` (recovery), `0x00` fora. |
| `+0x70` / `+0x72` | `u16` | 1ª / 2ª **attack box** (só não-zero em frames ativos; `bit15` = throw range). |
| `+0x74..+0x7A` | `u16` | 4 **hurtboxes** (a 4ª, `0x7A`, normalmente 0; bits 13/14 são flags). |
| `+0x7C` | `u16` | Índice de caixa **dependente da postura**: `4` em pé, `7` andando, `0` caído. |
| `+0x82` | `u8` | Constante `0x80` em todos os frames amostrados (gate inócuo). |
| `+0x83` | `u8` | Varia `0x80`/`0` (é `0` na ação `0x22`) → gate de "pode ser acertado". |
| `+0x85` | `u8` | Timer de **hitstop** (`0x09` no impacto, decai até `0`). |
| `+0x8A`.. | `u8` | (não mapeado) |
| `+0xA0` | `u8` | Ação: `00` parado, `02` andar, `06` pular, `0C` agachar, `22` reação, `24/26` guarda, `28` ataque, `2A` especial/super, `2E`, `34`, `36` hit. |
| `+0xA4` | `u8` | **Postura** (`0` em pé, `2` agachado, `4` no ar, `6` caído). **Não é PushBox.** |
| `+0xD5` | `u8` | Hitstun. |

### Correções à análise original

- **`0xA4` não é PushBox** — é postura. Trocar a Pushbox para `0xA4` + `0x08B022` (proposta do
  BUG-03) estava **errado**; a Pushbox é `0x7C` (dependente da postura).
- **`0x82` é constante** `0x80`; só `0x83` funciona como gate.
- **`0x70`/`0x72` marcam hitbox ativa sim** — LP 1 frame, LK 2, HK 9. Uma primeira amostragem a
  cada 6 frames gerou um falso negativo (corrigido e documentado).

---

## 5. Caixas de colisão e o visualizador do treino (BUG-03/BUG-04)

- Hurtboxes: `0x74`, `0x76`, `0x78`, `0x7A` (máscara `0x1FFF`), emitidas só com `0x83 != 0`.
- Attack boxes: `0x70`, `0x72` (máscara `0x1FFF`), ignorando `bit15` (throw range), só com `0x82 != 0`.
- Flip vertical (`0x4B` bit1) só afeta o sinal de `cy` de hit/hurt; facing é bit0.
- Frame Data: detecção de ataque por `0x64 & 0xC0` (não por `0xA0 != 0`); congelamento enquanto
  `0x85 != 0`; recuperação por `can_act` (controle 0 e ação `00/02/0C/24/26`).

---

## 6. Objetos e projéteis (BUG-03)

### 6.1 Estrutura confirmada

- **Registry por jogador:** **`0xFFE3D4` (P1)** e **`0xFFE524` (P2)** (`+0x150`). É um vetor de
  ponteiros que **cresce para trás** e termina no ponteiro do Point do dono
  (`0xFF4000`/`0xFF4400`).
- **Pool de objetos:** structs de `0xC0` bytes em `0xFFD380..0xFFDBC0` (e além), com o **mesmo
  layout de caixas do lutador** (`0x70..0x7C`, geometria em `+0x6C`, posição em `+0x0C/+0x10`,
  flip em `+0x4B`, gates em `+0x82/+0x83`).
- **Rajada óptica (Ciclope, char `0x02`):** objeto com `a0=0x2C`, `0x70=0x40` (hitbox),
  `0x74=0x41` (hurtbox), `0x6C=0x356800` (tabela de geometria de ROM válida). Frames seguintes
  mostram vários **segmentos** do feixe com `0x70=0x58`/`0x74=0x59` e X crescente.
- **Validação:** a contagem de caixas do Training sobe de **8 → 17–19** nos frames do disparo
  (2027–2031) e volta a 8.

### 6.2 Problemas e armadilhas encontrados

1. **A registry não é uma lista de "projéteis ativos"** — é a enumeração de um **pool fixo e
   rotativo** de objetos. Várias entradas têm `a0=0`, sem caixas, e mudam de posição a cada
   frame. Só se deve desenhar o que tem índice de caixa não-zero.
2. **O início real é `0xFFE3D4`, não `0xFFE3D8`** (a análise estava 4 bytes acima). O
   `0xFFE3D8` é a variável de cauda que aponta para `0xFFE3D4`; `0xFFE524` é o par de P2.
3. **`+0x00` não é o flag de "ativo"** desses objetos (fica `0` mesmo quando listados). O sinal
   confiável é o índice de caixa (`0x70`/`0x72`, ignorando `bit15`) combinado com a geometria.
4. **O primeiro teste de projéteis deu falso negativo** porque a varredura procurava um flag
   que não existe e porque a amostragem anterior (a cada 6 frames) perdeu a janela ativa de 1
   frame do LP. A varredura por offsets deslizantes também gerou ruído (dados aleatórios lidos
   como "hitbox"); a solução foi varrer apenas bases de struct alinhadas em `0xC0`.
5. **Objetos fora da registry não são desenhados.** A implementação usa somente as duas
   registries; efeitos puramente visuais não listados ali não aparecem (intencional).
6. **Posição/câmera do projétil** usam a câmera do **jogador dono** (o objeto não tem camada
   própria), e a geometria vem de `+0x6C`; sem esses dois a caixa não é emitida.

### 6.3 Cenário reprodutor

```
coin@500, start@540, LP@600/700/800/900/1000, start@1100/1200,
down@2000, down+right@2004, right@2008, HP@2012   (QCF + HP = rajada óptica)
```
Nos frames `2027..2031` o Training reporta 17–19 caixas; fora disso, 8.

---

## 7. RNG, `DIVS` e IRQ (BUG-06)

- O interpretador soma **140 ciclos** por `DIVS` (120 por `DIVU`) e serve IRQ **antes** da
  próxima instrução. O código nativo não somava ciclos de `DIVS` nem verificava IRQ até um
  branch, então um VBlank pendente durante o `DIVS` do RNG (`0x1614`) era servido **depois** do
  store — invertendo a ordem (o handler do VBlank também consome RNG) e dessincronizando o RNG
  em runs longas.
- **Correção:** o recompilador emite `ctx.check_budget(next_pc, 120/140)` imediatamente após
  `DIVU`/`DIVS`.
- **Validação:** `xmvsf_diff` (nativo vs interpretador) 100% nativo e todos os testes de
  paridade passando; `xmvsf_rollback_bench` bit-exact.

---

## 8. Widescreen (BUG-07)

- O `PpuRenderer` já suporta qualquer largura centrada em X=256 (origem `256 - width/2`),
  recortando sprites em `width` (não em 384) e com wrap de scroll (`0x1FF/0x3FF/0x7FF`).
- **Medição em 400 frames de combate (estágio 1):** **0 colunas pretas** nas bordas em 384,
  480 e 512; 480/512 revelam mais sprites (178 vs 174).
- **A expansão simétrica centraliza tudo, inclusive o HUD** (+48 px em 480, +64 px em 512) —
  o filtro `ThePanel` não é necessário para centralizar.
- `512×224` adicionado (`--ws-width 480|512`) com testes de deslocamento de origem e PPM
  headless validado.
- **Bloqueado:** dados por estágio (`kWideStages`/`FarPlanes`) e hooks de culling/câmera/parede
  (`0x001ED6`, `0x001F40`, `0x010806`, `0x074488`) — não verificados na 961004. O jogo ainda
  cula objetos fora dos limites 4:3.
- **Observação matemática:** `512/224 ≈ 2.29`, não 16:9; a proporção final depende do PAR do CRT.

---

## 8.1. Opções de placa (verificado parcialmente)

- **Free Play (`0xFF5460`) — CONFIRMADO.** Baseline sem moeda: Start (`540`) não inicia
  (permanece em atract; `0xFF5100=0`). Escrevendo `0xFF5460=1` a cada frame, Start vai para a
  seleção (`0xFF5100=1`, `0xFF5104=4`, `0xFF5180=1`) **sem créditos**. `0xFF5469=0x12` **não**
  ativou free play. Implementado no menu, launcher, `--free-play` e chave `free_play` do INI.
- **Bloco de configuração `0xFFFCF2..0xFFFCFF` — estável e gravável.** Valores observados na
  961004: `01 01 00 00 00 00 00 01 01 00 04 00 00 00`. Um poke em `0xFFFCF2=0x06` persistiu por
  30+ frames (o jogo não reescreve o bloco durante a partida). **Ranges/semântica de cada campo
  não foram confirmados**, então não foram expostos ainda.
- **Estágio (`0xFF5113`) — confirmado** (`1` durante a partida). Alterá-lo sozinho não garante
  recarregar os tiles do estágio; o Stage Select do treino depende do hook de pós-seleção
  (não verificado).
- **Hooks da análise (961023) não batem com a 961004:** os bytes em `0x000E26`, `0x00BAEA` e
  `0x075BF2` não correspondem às descrições (EEPROM/Stage/Title). Por isso Board Settings via
  hook, Straight to Title e Stage Select seguem bloqueados.

## 9. Armadilhas de teste e reprodutibilidade

- **O cenário padrão do `xmvsf_rollback_bench` não chega à luta:** a seleção de P1 fica presa no
  passo `5` (`0xFF5180=5`) e a partida nunca começa. O bench cobre apenas boot + seleção. Para
  combate real é preciso a sequência da §1 (fecha a seleção em ~frame 900).
- **Regenerar `recomp_out/` exige seeds.** Sem `--seeds-file`, o recompilador gera ~89 funções;
  com o conjunto completo (`extracted/seeds_full.txt`, união dos seeds existentes) gera as
  **3657** funções esperadas.
- **Verificador de endereços corrigido:** `BUG06-irq2` espera `0x538` (não `0x69A`) e
  `BUG02-camtbl` checa `0x2182` na visão de **código**. Na 961004 o relatório dá `OK=6, FAIL=0`.
- Sondas de runtime foram compiladas fora do repositório, ligadas a
  `libxmvsf_recomp_game.a` + `libcps2_*`; nenhum byte de ROM foi commitado.

---

## 10. Validação de empacotamento e CI/CD (release)

Checagem dos scripts de release e do workflow `.github/workflows/release.yml` após as mudanças:

- **Build clean-room** (`cmake -G Ninja -DXMVSF_ENABLE_RECOMP=OFF -DBUILD_TESTING=OFF`, alvos
  `xmvsf_extract xmvsf_recomp xmvsf_runtime`) — configura e compila com **0 warnings**, igual ao
  que o AppImage e o pacote Windows fazem. As mudanças de código (recompiler, HAL, runtime)
  entram normalmente.
- **`packaging/build_appimage.sh`** — `bash -n` OK; nomes de saída
  (`dist/XMVSF-Hyper-Reborn-v<version>-x86_64.AppImage`) batem com o glob do artifact/release.
- **`packaging/build_windows_portable.ps1`** — alvos e ZIP
  (`dist/XMVSF-Hyper-Reborn-v<version>-win64-portable.zip`) batem com o glob do workflow. O
  script foi tornado **100% ASCII** (os travessões foram trocados por `-`) para não depender de
  BOM/codepage: o CI usa `shell: pwsh` (PowerShell 7, UTF-8), e localmente funciona até no
  Windows PowerShell 5.1.
- **Workflow** — YAML válido; `msys2/setup-msys2` expõe o output `msys2-location` (confirmado no
  `action.yml`), usado para `MSYS2_MINGW_BIN`. As versões de artifact e os globs de release
  coincidem. `tools/xmvsf_launcher.py` compila (`py_compile`) e não invoca `xmvsf_recomp` em
  runtime (usa `xmvsf_extract` + `xmvsf_runtime`), então a ausência de seeds no pacote não afeta
  o jogo.
- **Não validado aqui:** execução real de `pyinstaller`/`appimagetool` (ferramentas externas) —
  são instaladas pelo próprio workflow.

## 11. Pendências conhecidas

- Widescreen por estágio (`kWideStages`/`FarPlanes`) e "Wide Play" (hooks de câmera/culling).
- Opções de placa (Free Play `0xFF5460`, Straight to Title `0x075BF2`, Board Settings
  `0x000E26`, Stage Select `0x00BAEA`) — endereços a verificar na 961004.
- Filmes de regressão (`ladder`/`versus`/`corners`) — os do `cps2recomp` são da 961023.
- Extração multi-região, Custom Soundtrack/Palettes, 4P co-op (spec 019).

---

## 12. Animações Universais de Agachamento e Tech Roll (Spec 020)

Verificadas diretamente contra `rom_data.bin` e `recomp_out/` (`sub_010380`, `sub_001AE6`, `sub_012CAA`):

- **Tabela raiz de animações:** `0x0008A918` (indexada por `char_id2 * 2`, onde `char_id2 = +0x52`, `0x00..0x24` par); tabela de caixas em `0x0008A9D6` (`$68(A6)`).
- **Formato de cada quadro (16 bytes, `sub_001AE6`):**
  - `+0x00 (u16)`: flags → `$3C(A6)`
  - `+0x02 (u16)`: duração em frames (`bit 15 = 0x8000` indica loop/fim de sequência) → `$3E(A6)`
  - `+0x04 (u32)`: ponteiro do sprite → `$40(A6)`
  - `+0x08 (u32)`: metadados → `$62(A6)`
  - `+0x0C (u16)`: metadados → `$66(A6)`
  - `+0x0E (u16)`: índice de caixas (`×16` em `$68(A6)`) → `$70..$7F(A6)`
- **Agachamento (Bank `D0 = 0x0A`):**
  - `D1 = 0x08`: transição descendo para agachar (2–3 quadros).
  - `D1 = 0x0A`: pose agachada (`sub_00CF98`, `00CFAC`).
- **Ground Recovery / Tech Roll (Bank `D0 = 0x24`, `sub_012CAA`):**
  - `D1 = 0x00`: levantar no lugar (*wakeup*).
  - **`D1 = 0x02`**: **Backward Tech Roll** (6–19 quadros, 30 frames totais em todos os 18 lutadores jogáveis; `0x10` = Apocalypse boss).
  - **`D1 = 0x04`**: **Forward Tech Roll** (6–19 quadros, 30 frames totais em todos os 18 lutadores jogáveis — ordem de rolamento para frente!).
- **Medidor de Super:** `+0x214` (`u8`, `0..3` estoques; sincronizado entre Point `0xFF4000`/`0xFF4400` e Partner `0xFF4800`/`0xFF4C00`).
- **Bypass nativo de Pushbox (`+0x0105`):** verificado em `sub_0104D0` (`0x0104D6`/`0x0104E2`: `-$3EFB(A5) = 0xFF4105` para P1 e `-$3AFB(A5) = 0xFF4505` para P2). Enquanto `> 0`, decrementa 1 por frame e pula toda a rotina de colisão de pushbox (`0x01063A`), permitindo atravessar o oponente sem empurrá-lo.

---

## 13. Animações Universais de Defesa, Advancing Guard e Lançamento (Spec 021)

Verificadas diretamente contra `rom_data.bin` e `recomp_out/` (`sub_012CE4`, `sub_012D36`, `recomp_part_02.cpp:12482`):

- **Defesa em pé (Bank `D0 = 0x0A`):** `D1 = 0x00` (transição de guarda) / `D1 = 0x02` (guarda ativa).
- **Empurrão Advancing Guard em pé / agachado (Bank `D0 = 0x0A`):** `D1 = 0x04` (em pé) / `D1 = 0x0C` (agachado, `L_00D024`).
- **Defesa aérea e Advancing Guard aéreo (Bank `D0 = 0x0C`):** `D1 = 0x00` (defesa aérea) / `D1 = 0x04` (empurrão aéreo).
- **Lançamento aéreo / Wall Splat / Knockdown (Bank `D0 = 0x1C`):** `D1 = 0x20` (voo para trás), `D1 = 0x22` (queda / rebote de parede), `D1 = 0x34` (caído no chão).

