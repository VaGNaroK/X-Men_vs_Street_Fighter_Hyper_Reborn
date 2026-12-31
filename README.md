# X-Men vs. Street Fighter: Hyper Reborn `v0.3.0-beta.1`

**🇧🇷 Português** | [🇺🇸 English](README.en.md)

> **Status Beta (`v0.3.0-beta.1`):** Este projeto entrou em fase **Beta** — 100% jogável de ponta a ponta com **Replays Determinísticos + Replay Takeover + Modo TAS**, **Modo Treino 2.0**, **Online GGPO + Quick Chat + Modo Espectador** e **3v3 MvC2 completo**! Use o botão **"Reportar Bug (GitHub)"** dentro do Launcher (ou abra uma [Issue no GitHub](https://github.com/VaGNaroK/X-Men_vs_Street_Fighter_Hyper_Reborn/issues)) para enviar feedback.

Um **Port Nativo Clean-Room em C++20 e Motor de Recompilação Estática** para *X-Men vs. Street Fighter* (Capcom CPS-2, Euro `961004`), expandido com **times 3v3 estilo Marvel vs. Capcom 2**, **Dash Aéreo Universal**, **Parry de Street Fighter III: 3rd Strike**, **Modo Treino Pro**, **Personagens Secretos**, **Widescreen e shaders CRT**, **Toolkit Visual de Depuração**, **Launcher Gráfico Clean-Room** e **determinismo GGPO Rollback 100% bit-exact**.

> **Aviso Legal / Clean-Room:** Este repositório contém **zero** ROMs proprietárias da Capcom, chaves de criptografia (`.key`), gráficos, samples de áudio ou código C++ gerado a partir da ROM (`recomp_out/`). Você deve fornecer seu próprio dump legal da ROM de arcade *X-Men vs. Street Fighter* (`xmvsf` / Euro `961004`) para extrair os assets e jogar.

---

## Principais Recursos

### Recompilação Nativa CPS-2 e Precisão de Hardware
- **Recompilador Estático M68k → C++20 (`xmvsf_recomp`):** Traduz milhares de funções do Motorola 68000 para C++20 nativo com fallback híbrido para interpretador (`99,9%+` de execução nativa a `59,64 Hz`).
- **PPU CPS-2 e IRQs de Raster Precisos:** Scroll 1 (`8×8`), Scroll 2 (`16×16` + rowscroll), Scroll 3 (`32×32`), sprites OBJ multi-tile com intercalação de prioridade por hardware e interrupções Raster Level 4 precisas por scanline.
- **Áudio Real Z80 + Capcom QSound DSP:** Áudio espacial completo de 16 canais PCM/ADPCM conduzido pela CPU de som Z80 nativa.
- **GGPO Rollback 100% Bit-Exact (`cps2_net`):** Snapshots determinísticos de máquina inteira (`M68k + HAL + EEPROM + Z80 + QSound + 3v3 + Parry + SecretRoster + AirDash`), validados sob rollback de 8 frames bem abaixo do orçamento de `16,77 ms`.

### Modos de Jogo Hyper Reborn
- **Modo 3v3 MvC2 (`--3v3`):**
  - Seleção de 3 personagens, multiplexação de reservas em 0 frames, regeneração de vida vermelha fora da tela e promoção automática em KO dos 3 membros.
  - **Assists Assinatura:** `LK+MK` (Assist 1) e `MK+HK` (Assist 2) usando os golpes Variable Counter oficiais de cada personagem.
  - **Tag Manual Direto e Macros:** Toque rápido em `LB`/`LT` = `3P` Dash / `3K` Super Jump (com Tri-Dash aéreo em 0 frames); segurar `LB`/`LT` (`≥ 12f`) = Tag direto para `A1`/`A2`.
  - **Especial Triplo / Duplo (Team Hyper Combo):** Pressione `LB+LT` com 2 ou 3 barras de Super para disparar Hyper Combos sincronizados com **Cut-In 3-em-1 em painéis diagonais estilo HQ** dentro da barra laranja única de `64px` da Capcom.
  - **HUD Arcade 3v3 Nativo e Tela de Seleção:** Renderiza a 3ª barra de vida (paralelogramo inclinado idêntico ao da Capcom + fundo cinza segmentado no vazio/KO), o 2º raio azul alinhado diretamente ao 3º lutador (Assist 2) com prioridade de camada OBJ, **3 lutadores em pé simultaneamente** na lateral e 3 cards ao vivo no topo durante a seleção de time.
- **Dash Aéreo Universal (`8-Way MvC2`, `--air-dash 8way|off`):** Dash aéreo em 8 direções estilo Magneto/Storm para personagens sem dash aéreo nativo (`PP + direção` ou `LB + direção` sem disparar soco acidental), com cancelamento imediato de golpes aéreos para combos aéreos, pushbox aérea anti-atravessamento e linhas de vento projetadas atrás do lutador. Ativo por padrão (`8-Way MvC2`); para o Arcade puro use `--air-dash off`. Storm, Magneto, Chun-Li e Zero Chun-Li permanecem 100% originais; Rogue mantém seu dash aéreo frontal nativo e ganha dash para trás e diagonais; M. Bison recebe o dash aéreo universal completo.
- **Seletor de Fase Clean-Room (`Spec 024`):** Escolha qualquer uma das **11 fases nativas** (`00: APOCALYPSE` até `10: MALL MAYHEM`) ou `AUTO (ARCADE)` diretamente no Menu de Pausa (`SELETOR FASE`, salvo em `xmvsf_config.ini`).
- **Cores Personalizadas nos 6 Botões (`Spec 023`):** **6 cores independentes por lutador** (`LP`, `MP`, `HP` Brown, `LK` Noir, `MK` Violet, `HK` Silver) com preview ao vivo via `LB`/`LT` na seleção de personagens, preservando 100% da pele, olhos e contornos originais da Capcom.
- **Sistema de Parry SF3: 3rd Strike:** Toque para Frente (Alto/Médio/Aéreo) ou Baixo (Baixo) para parries precisos com faísca azul, hitstop e ganho de barra (`Clássico`, `Fácil` ou `Desligado`).
- **Personagens Secretos:** Acesso a **Zero Chun-Li** (`ESQUERDA` no Akuma) e **Shadow** (`DIREITA` no Akuma, com silhueta escura e visor brilhante) direto na grade de seleção nativa.
- **Modo Treino 2.0 (Fighting Game Lab — `Spec 026`):** Tempo infinito, **Reset Rápido de Posição** (`Coin`/`Backspace` para Centro/Canto Esquerdo/Canto Direito), **Auto-Block** (`OFF` / `ALWAYS` / `AFTER 1ST`), **Dummy 3-Slots + Random** (`F9` / `Shift+F9` / `F10`), **Hitboxes/Hurtboxes/Pushboxes**, **Histórico de Inputs** e **HUD de Frame Data** em Tipografia Arcade (Spec 022).
- **Replays Determinísticos (`.xvsrep`), Replay Takeover & Modo TAS (`Spec 025`):** Gravação automática de partidas Online e Arcade/VS (rotação dos últimos 50 replays), **Replay Takeover** estilo SF6 (`F1`/`F2` para assumir P1/P2, `Backspace` retry) e **Modo TAS** (`R` rerecord, `.` passo +1f, `0.25x..4x`, 4 slots de SaveState e exportação `tas_*.xvsrep`).
- **Online GGPO Rollback + Lobby `F1` + Modo Espectador (`Spec 027`):** Desafios Arcade *"Here Comes a New Challenger!"*, indicador discreto de sinal no placar, frases rápidas no Lobby `F1` acionáveis pelo controle/Hitbox e **Modo Espectador** (início da partida e join mid-match via snapshot zero-RLE).
- **Launcher Gráfico Clean-Room (`./xmvsf-launcher`, `Spec 029`):** Interface em **CustomTkinter** (fallback Tkinter) com preparo isolado da ROM, **Replays / TAS**, **verificação automática de atualizações**, **Backup/Restauração Clean-Room (`.zip`)**, **atalho + ícone oficial** no menu do sistema e geração de relatórios para o GitHub Issues.
- **Toolkit de Patches de RAM e Depuração Visual:** Patches declarativos (`extracted/xmvsf_patches.ini`), watches de endereço, alternância de camadas PPU (`Shift+1..4`), inspetor de sprites OBJ (`Shift+5`, `Shift+0`), visualizador de tiles `gfx_4bpp` (`Shift+6`), visualizador de paletas CRAM (`Shift+7`) e capturas pareadas PPM+JSON (`F12`).
- **Frontend Moderno e Qualidade de Vida:**
  - Renderizador SDL2 + OpenGL 3.3 com **CRT / Scanlines**, filtros **Nearest / Bilinear / Sharp Bilinear** e proporções **4:3 / Nativo / Esticado / Widescreen (`480×224`)**.
  - **Menu de Pausa em 6 Idiomas** (`EN`, `PT`, `ES`, `FR`, `DE`, `IT`) com **Configuração Interativa de Botões P1/P2** e salvamento automático (`extracted/xmvsf_config.ini`).

---

## Especificações (Spec-Driven Development)

Todos os sistemas principais estão documentados em [`specs/`](specs/):

| Spec | Módulo |
| :--- | :--- |
| `001-core-cps2-port` | Decriptografia CPS-2, decodificação GFX planar, recompilador M68k, PPU, Z80/QSound, runtime SDL2+GL3 |
| `002-pause-menu-and-config` | Menu de pausa, localização em 6 idiomas e persistência de configuração INI |
| `003-secret-roster` | Slots nativos na seleção e overrides de paleta em batalha para Shadow e Zero Chun-Li |
| `004-sf3-parry` | Mecânica de Parry do SF3: 3rd Strike, hitstop e anel visual projetado pela câmera |
| `005-udp-rollback-netplay` | Snapshots determinísticos `FullMachineState`, verificação CRC-32 e gerenciador GGPO Rollback |
| `006-training-mode` | Base do Modo Treino (tempo infinito, recarga de vida e barra) |
| `007-mvc2-3v3-assists` | Multiplexador 3v3, seleção de 3 lutadores, assists, tag manual segurado e promoção por KO |
| `008-mvc2-team-hyper-combo` | Especiais combinados de 2 e 3 personagens simultâneos + 3º slot virtual |
| `009-machine-trace` | Telemetria binária determinística e visualizador de trace (`xmvsf_trace_view`) |
| `010-button-config-menu` | Menu interativo de mapeamento de teclado e controle USB |
| `011-training-mode-pro` | Visualizador de hitboxes, histórico de inputs, HUD de frame data e gravação/loop do P2 |
| `012-native-3v3-hud` | 3ª barra de vida nativa no framebuffer CPS-2 e mini-retratos diagonais da ROM |
| `013-memory-patch-debug` | Patches declarativos de RAM, watches, toggles de camada PPU, inspetor OBJ, viewers de tile/paleta e captura PPM+JSON |
| `014-universal-air-dash` | Dash Aéreo Universal `8-Way MvC2` estilo Magneto/Storm com cancelamento aéreo, pushbox aérea, exclusão de nativos e snapshot GGPO |
| `015-user-launcher` | Launcher Gráfico Clean-Room em CustomTkinter + empacotamento portátil Linux `.AppImage` e Windows `.exe` |
| `023-custom-character-colors` | Sistema de 6 cores independentes por lutador (LP..HK) com máscaras de roupa exatas e preview ao vivo via `LB`/`LT` |
| `024-stage-select` | Seletor de Fase Clean-Room para todas as 11 fases nativas (`0x00FF5113`) via Menu de Pausa e `xmvsf_config.ini` |

---

## Compilando e Executando (Linux)

### 1. Dependências
- Compilador C++20 (`g++` 12+ ou `clang++` 15+)
- `cmake` (≥ 3.20), `ninja-build` (ou `make`), `pkg-config`
- Bibliotecas de desenvolvimento `SDL2` (`libsdl2-dev`) e OpenGL (`libgl-dev`)

### 2. Configurar e Compilar as Ferramentas
```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

### 3. Extrair os Assets da Sua ROM Legal
Coloque os arquivos da ROM `xmvsf` (Euro `961004`) + `xmvsf.key` em uma pasta local (ex.: `./roms/`) e execute:
```bash
./build/xmvsf_extract --rom-dir ./roms --out-dir extracted
```

### 4. Gerar a Recompilação Estática C++20 e Recompilar o Runtime
```bash
./build/xmvsf_recomp --assets extracted --out-dir recomp_out
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

### 5. Executar o Jogo (Launcher Gráfico ou CLI)
```bash
# Launcher Gráfico Moderno em CustomTkinter (recomendado para testes!)
./xmvsf-launcher

# Ou executar diretamente via terminal:
./build/xmvsf_runtime --assets extracted --3v3 --air-dash 8way
```

### 6. Gerar Distribuições Portáteis Clean-Room (Releases Alpha)
As compilações portáteis usam `-DXMVSF_ENABLE_RECOMP=OFF` e contêm **zero** ROMs, chaves ou código C++ gerado da Capcom:
```bash
# Linux x86_64 AppImage -> dist/XMVSF-Hyper-Reborn-v0.2.0-alpha.18-x86_64.AppImage
./packaging/build_appimage.sh
```
```powershell
# Windows x64 Portátil (.exe) -> dist\XMVSF-Hyper-Reborn-v0.2.0-alpha.18-win64-portable.zip
.\packaging\build_windows_portable.ps1
```
Os builds automáticos no **GitHub Actions** para **Linux `.AppImage`** e **Windows Portátil `.exe`** estão configurados em [`.github/workflows/release.yml`](.github/workflows/release.yml).

### 7. Executar Testes e Benchmark de Determinismo Rollback
```bash
ctest --test-dir build --output-on-failure
./build/xmvsf_rollback_bench --assets extracted
```

---

## Controles e Atalhos

| Ação | Teclado P1 | Controle USB (XInput / X360) |
| :--- | :--- | :--- |
| Movimento | `W` `A` `S` `D` | D-Pad / Analógico Esquerdo |
| Socos (`LP` / `MP` / `HP`) | `J` / `K` / `L` | `X` / `Y` / `RB` |
| Chutes (`LK` / `MK` / `HK`) | `U` / `I` / `O` | `A` / `B` / `RT` |
| Macro 3P / Segurar Tag `A1` | `Q` | `LB` (Toque = `3P` / Dash Aéreo, Segurar = Tag `A1`) |
| Macro 3K / Segurar Tag `A2` | `E` | `LT` (Toque = `3K`, Segurar = Tag `A2`) |
| Assist 1 / Assist 2 (3v3) | `LK+MK` / `MK+HK` | `LK+MK` / `MK+HK` |
| Especial Triplo (3v3) | `Q+E` | `LB+LT` (requer 2–3 barras de Super) |
| Ficha / Start | `5` / `1` | `Back` / `Start` |
| Menu de Pausa e Config | `TAB` (ou segurar `1` 3s) | Segurar `Start` 3s |

**Atalhos de Vídeo e Debug:** `F3` CRT/Scanlines · `F4` Proporção · `F8` Filtro de Textura · `F9` Gravar Dummy P2 · `F10` Loop Dummy P2 · `F11` / `Alt+Enter` Tela Cheia · `F5` SaveState · `F7` LoadState · `F12` Captura (PPM+JSON) · `Shift+1..7` Visualizadores de Debug · `ESC` Sair.
