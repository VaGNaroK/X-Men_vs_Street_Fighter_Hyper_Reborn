# Changelog — X-Men vs. Street Fighter: Hyper Reborn

Todas as mudanças notáveis deste projeto são documentadas neste arquivo.
O projeto segue versionamento semântico em fase **Beta** (`0.x.y-beta.N`).

---

## [v0.3.0-beta.2] — 2027-01-01

### Adicionado
- **Exclusão de Replays & Filmes TAS no Menu In-Game (`include/xmvsf/hal/overlay_menu.hpp`, `src/hal/overlay_menu.cpp`, `src/runtime/main.cpp`):**
  - Agora é possível apagar replays e gravações TAS diretamente em `TAB` → `REPLAYS / TAS` usando confirmação em 2 toques (`Delete` no teclado ou `HP` no controle/Hitbox), atualizando a lista imediatamente.

### Corrigido
- **Crash no Windows ao Iniciar (`0xC00000FD` / `STATUS_STACK_OVERFLOW`) (`CMakeLists.txt`, `src/runtime/main.cpp`, `include/xmvsf/net/replay_player.hpp`, `src/net/replay_player.cpp`, `tools/xmvsf_launcher.py`):**
  - Alocados na heap (`std::make_unique` / `std::vector`) os containers grandes com `FullMachineState` (`MemoryBus`, `ReplayPlayer`, `tas_slots_`, `ReplayRecorder`, `SpectatorBroadcaster`, `SpectatorReceiver`, `NetplaySession` e `saved_full`), reduzindo o uso de stack de `main()` de >3 MB para <64 KB.
  - Adicionado `-Wl,--stack,8388608` (MinGW/GCC) e `/STACK:8388608` (MSVC) no build `WIN32`, equiparando a stack do Windows aos 8 MB padrão do Linux.
  - Launcher agora exibe `[ERRO]` com o código hexadecimal (ex.: `0xC00000FD`) sempre que o runtime encerrar com código diferente de `0`.
- **Escolha Rápida de Ordem 3v3 na Tela VS (`src/hal/mvc2_team_system.cpp`):**
  - Segurar `LB`/`LK` ou `LT`/`MK` na tela VS agora troca `0xFF4052`/`0xFF4852` e `alt_color` ao vivo antes da inicialização de combate (`sub_00FCFC` → `sub_00FEB2`), fazendo o personagem escolhido já entrar nativamente desde o `READY!` sem troca atrasada no `FIGHT!` nem corrupção de sprites.
- **Bloqueio do Especial Duplo/Triplo (`LB + LT`) e Tag-In durante Defesa (`src/hal/mvc2_team_system.cpp`):**
  - Verificados `$A0(A6) == 0x24/0x26` (Ground/Air Guard), `$F1(A6) != 0` (guardstun de `sub_015916`) e `0xFF500A != 0` (Super Freeze do oponente), impedindo que `LB + LT` ou Direct Tag-In cancelem defesa contra especiais como o *Yoga Inferno* do Dhalsim.
- **Proteção Contra Travamento e Corrupção de OBJRAM em `sub_01DDE2` (`src/m68k/cpu_context.cpp`):**
  - Adicionada guarda determinística em `M68kContext::push32` (`0x01DDE6`) para zerar ponteiros de sprite `$40(A0)` corrompidos (ímpares, fora da ROM ou com contagem de tiles inválida), evitando loop descontrolado em `L_01DF20` que sobrescrevia todos os 1024 sprites de OBJ e travava o M68k.

### Testes & Verificação
- Build C++20 com **0 warnings**, `ctest` **3/3 PASS** (incluindo regressões para exclusão de Replay/TAS, bloqueio de Team Hyper em guardstun e sanitização de `$40(A0)` em `sub_01DDE2`) e determinismo GGPO Rollback **100.00% bit-exact** (`CRC-32 = 0xB6F324F5`, rollback 8f `< 16.77 ms`).

---

## [v0.3.0-beta.1] — 2026-12-31

### Adicionado
- **Replays Determinísticos (`.xvsrep`), Replay Takeover (SF6) & Modo TAS (BizHawk) — Spec 025 (`include/xmvsf/net/replay.hpp`, `src/net/replay.cpp`, `include/xmvsf/net/replay_player.hpp`, `src/net/replay_player.cpp`, `src/runtime/main.cpp`):**
  - Gravação automática de partidas **Online GGPO** e **Arcade/VS locais** em `<perfil_do_usuario>/replays/` (`auto_replay=1` por padrão, configurável em `TAB` → `AUTO REPLAY`) com compressão RLE + snapshot inicial zero-RLE validado por CRC-32 e rotação automática dos **últimos 50 replays** (protegendo permanentemente favoritos e filmes TAS).
  - Reprodutor determinístico no jogo (`TAB` → `REPLAYS / TAS` ou `--replay <arquivo.xvsrep>` / botão **Replays / TAS** no Launcher) com **Play/Pause (`Space`)**, **Avanço +1 frame (`.`)**, **Rewind -3s (`←`)**, **Velocidades `0.25x..4x` (`→`/`,`)**, toggle de **Hitboxes/Frame Data (`H`)** e barra HUD em Tipografia Arcade (Spec 022).
  - **Replay Takeover:** assumir P1 (`F1`) ou P2 (`F2`) em qualquer momento do replay enquanto o oponente repete exatamente os inputs gravados, com retry instantâneo (`Backspace`) e retorno ao Watch (`F3`).
  - **Modo TAS:** rerecord a partir de qualquer frame (`R` ou `+ INICIAR MODO TAS`), 4 slots de SaveState acoplados à timeline (`F5`–`F8` / `1`–`4`), contador de rerecords e exportação `tas_*.xvsrep` (`S`).
- **Modo Treino 2.0 (Fighting Game Lab) — Spec 026 (`include/xmvsf/hal/training_mode.hpp`, `src/hal/training_mode.cpp`, `src/hal/overlay_menu.cpp`, `src/runtime/main.cpp`):**
  - **Reset Rápido de Posição:** 1 botão no controle (`Coin/Select`) ou teclado (`Backspace`) reseta instantaneamente no **Centro**, **Canto Esquerdo (`← + Coin`)** ou **Canto Direito (`→ + Coin`)**, restaurando HP/Super e zerando combo/hitstun.
  - **Auto-Block (`DUMMY GUARD`):** modos `OFF`, `ALWAYS` (inclusive defesa baixa contra golpes agachados) e `AFTER 1ST` (toma o 1º golpe e bloqueia automaticamente qualquer gap de combo, desarmando após 45f fora de stun).
  - **Dummy Multi-Slot (`Slot 1 / 2 / 3` + `RANDOM`):** 3 gravações independentes de até 10s (`F9` grava, `Shift+F9` troca de slot, `F10` reproduz em loop sorteando aleatoriamente os slots preenchidos no modo `RANDOM`).
  - Todos os badges do Modo Treino (`GUARD`, `DUMMY`, `ST/ACT/ADV`, `RESET`) padronizados na **Tipografia Arcade XMVSF (Spec 022)**.
- **Evolução do Modo Online (Lobby `F1`, Sinal, Quick Chat & Modo Espectador) — Spec 027 (`include/xmvsf/net/spectator.hpp`, `src/net/spectator.cpp`, `include/xmvsf/net/lobby_client.hpp`, `src/net/online_overlay.cpp`, `tools/xmvsf_lobby_server.py`):**
  - **Indicador Discreto de Sinal:** bolinha 5×5 px (verde `< 75ms`, amarela `75..140ms`, vermelha `> 140ms`) no placar online compacto, sem números de debug.
  - **Frases Rápidas no Lobby `F1`:** 6 mensagens (`GGS!`, `ONE MORE!`, `WAIT 1 MIN`, `NICE COMBO!`, `BRB / AFK`, `LETS PLAY!`) acionáveis direto no controle/Hitbox (`←/→` + `MP/C`) com rate-limit de 1.5s e feed ao vivo.
  - **Modo Espectador (Spectator):** assistir lutas em andamento no Lobby `F1` (`WATCH`), tanto desde o **Frame 0** (`XVSP`) quanto **entrando no meio da luta** (snapshot `FullMachineState` zero-RLE fatiado em chunks `XVSS` com `SPEC_NACK` + CRC-32), com buffer suave de 60 frames (~1s) e zero impacto no ping dos jogadores.
- **Polimento Visual & Escolha Rápida de Ordem 3v3 — Spec 028 (`src/hal/ppu_renderer.cpp`, `src/hal/custom_palette.cpp`, `src/hal/mvc2_team_system.cpp`):**
  - **Escolha Rápida de Ordem na Tela VS 3v3 (estilo MvC2):** segurar `LB`/`LK` ou `LT`/`MK` na tela VS 3v3 destaca `1ST` e promove o 2º ou 3º personagem para Point via Tag-In nativo (`sub_013AA8`) no 1º frame do combate.
  - **Revisão fina das paletas `NOIR`:** contraste e brilho refinados nos 9 personagens restantes (**Gambit, Magneto, Ryu, Ken, Dhalsim, Zangief, M. Bison, Akuma, Cammy** + Zero Chun-Li).
- **Launcher & Qualidade de Release — Spec 029 (`tools/xmvsf_launcher.py`):**
  - **Verificação Automática de Nova Versão:** consulta em background a última GitHub Release e exibe botão dourado **`Nova: vX.Y.Z`** para abrir o download (`--check-update`).
  - **Backup & Restauração Clean-Room (`.zip`):** botão **`Backup`** exporta/restaura configurações, perfil online e paletas customizadas sob whitelist estrita (zero ROMs ou `.key`).
  - **Ícone Oficial & Atalho no Menu do Sistema:** botão **`Atalho`** (`--install-shortcut`) gera o ícone oficial PNG 64×64 e cria atalho `.desktop` (Linux) / `.lnk` (Windows).

### Corrigido
- **Tela `STAGE 02` na Campanha 3v3 (`src/hal/ppu_renderer.cpp`):** expandida a máscara `0xFDu` para `pal <= 23`, limpando o vazamento de retratos/miniaturas residuais da tela anterior atrás dos 6 lutadores.
- **Cores Customizadas na Tela de Vitória (`src/hal/custom_palette.cpp`):** `apply_palette_overrides()` agora cobre `game_mode == 0x000C` (Win Pose), preservando a roupa `NOIR` (e demais cores) no encerramento da luta.
- **Finalização do Especial Triplo 3v3 (`src/hal/mvc2_team_system.cpp`):** eliminada a piscada de invulnerabilidade (`kOffInvuln = 0`) nos parceiros ao concluir o Super e disparado o pulo de saída (`Leap-Out`) imediatamente após ambos concluírem seus especiais.
- **Seletor de Fase no Chefe Apocalypse & `F12` em Replay/TAS (`src/runtime/main.cpp`):** `stage_select` agora preserva automaticamente o cenário nativo do chefe Apocalypse (`0x0010`), e `F12` agora salva screenshots + JSON também dentro de Replay/Takeover/TAS.

### Testes & Verificação
- Build C++20 com **0 warnings**, `ctest` **3/3 PASS** (novos testes para `.xvsrep`/Takeover/TAS, Training 2.0, Spectator mid-match/Quick Chat, `0xFDu`/Ordem 3v3 e Update/Backup/Shortcut do Launcher) e determinismo GGPO Rollback **100.00% bit-exact** (`CRC-32 = 0xB6F324F5`, rollback de 8 frames em `11.93 ms` < `16.77 ms`).

---

## [v0.2.0-alpha.18] — 2026-12-31

### Adicionado
- **Cancelamento de Especial Triplo / Duplo no Meio de um Hyper Ativo (`include/xmvsf/hal/mvc2_team_system.hpp`, `src/hal/mvc2_team_system.cpp`):**
  - Ao executar um Hyper normal de 1 barra (ex.: 3 barras → 2 barras restantes) e apertar **`LB + LT`** no meio do especial (`$257 != 0` rastreado em `point_hyper_paid`), o jogo reconhece a barra já paga pelo Point e usa as **2 barras restantes** para trazer **os 2 parceiros restantes** (3 lutadores na tela, 3 barras totais) ou a **1 barra restante** para trazer **1 parceiro** (2 lutadores na tela, 2 barras totais).

### Corrigido
- **HUD 3v3 — Barra 3 e Nomes Nativos da Capcom após Tag-In e KO (`src/hal/mvc2_team_system.cpp`):**
  - A Barra 3 agora seleciona sempre o lutador fora dos 2 slots nativos (`slot_member[0]` e `slot_member[1]`), corrigindo a duplicação de personagem após Tag e garantindo que a Barra 3 fique imediatamente vazia/KO assim que o 1º lutador morre.
  - Zerada a trava oficial de nomes da Capcom (`0x00FFFC65 = 0`) em toda troca de Tag-In ou promoção de KO para que `sub_006B8E` redesenhe os nomes autênticos das Barras 1 e 2 (`SABRETOOTH`, `AKUMA`, etc.), eliminando nomes duplicados com a Barra 3.
  - Barra 3 agora também se oculta automaticamente durante o Super Freeze (`0x00FF500A != 0`), acompanhando o HUD nativo da Capcom.
- **Paletas do Especial Triplo 3v3 (`src/hal/mvc2_team_system.cpp`):**
  - Mantida limpa a Pal 0 do corpo do Partner 1 (`kAddrPartnerCram[t]`) durante Team Hyper (corrigindo o Cyclops ficando roxo/bugado no Mega Optic Blast) e atualizada a Pal 1 (`+0x20`) do Sabretooth no Partner 2 (corrigindo os tiros da Birdy ficando pretos/ciano).
- **Profundidade de Sprite na Esquiva / Rolamento KOF (`include/xmvsf/hal/roll_system.hpp`, `src/hal/roll_system.cpp`):**
  - Durante toda a rolagem (`1..kTotalFrames`), o lutador passa para a fila de profundidade de fundo da Capcom (`$49(A6) = 3` → `sub_01DD82`), rolando visualmente **por trás** de projéteis (Hadouken) e do oponente, restaurando o `$49(A6)` original ao finalizar.
- **Segurança contra `OBJ_RAM_CORRUPT` e Atalhos de Debug Acidentais (`src/hal/air_dash.cpp`, `src/runtime/main.cpp`, `src/hal/overlay_menu.cpp`):**
  - Bloqueado o disparo de Air Dash durante KO (`HP == 0`) ou queda de knockdown aéreo (`$A0 == 0x2E`), evitando corrupção de objetos/OBJ RAM em transições de KO e Tech Roll.
  - Atalhos de debug de camadas/OBJ/tiles (`Shift+1..7/0`) agora só ficam ativos com `--debug-hotkeys`, impedindo desligar `Scroll3` acidentalmente durante o gameplay no teclado.
  - Corrigido warning `-Wformat-truncation` no GCC 15.2 em `overlay_menu.cpp` (`patch_val[48]`).

### Testes & Verificação
- Build limpo com **0 warnings** no GCC 15.2, `ctest` **3/3 PASS** (com novo teste unitário garantindo que `HP == 0` bloqueia Air Dash) e determinismo GGPO Rollback **100.00% bit-exact** (`CRC-32 = 0xB6F324F5`).

---

## [v0.2.0-alpha.17] — 2026-12-25

### Adicionado
- **Placar Online Compacto e Centralizado com Contador Automático de Vitórias (`include/xmvsf/net/online_overlay.hpp`, `src/net/online_overlay.cpp`, `src/runtime/main.cpp`):**
  - A barra superior do modo Online foi redesenhada como um placar compacto centralizado logo acima do relógio (`y = 1..14`, `13 px` de altura), exibindo bandeiras, nicknames e contagem de vitórias da sessão (`[BR] VAGNAROK 3 - 2 KALLEW [BR]`) sem texto de debug (`MS / D / RB`) durante a luta — deixando **100% livres** os nomes dos personagens (`WOLVERINE`, `RYU`), retratos e barras de vida.
  - Detecção automática do vencedor na transição oficial `round_state: 0x08 -> 0x0A` (KO ou Time Over, somando o HP restante de todos os membros do time tanto em **2v2** quanto em **3v3**), com proteção contra contagem dupla em rollbacks e reset automático ao iniciar uma nova sessão online.
- **Resumo Automático de Telemetria GGPO nos Logs (`include/xmvsf/net/netplay_session.hpp`, `src/net/netplay_session.cpp`, `src/runtime/main.cpp`):**
  - Ao encerrar ou retornar de uma luta online ao Modo Arcade, grava automaticamente no `last_runtime.log` e no `debug_flight_recorder.log` (`[NETPLAY]`) o resumo completo da sessão: `frames`, `role`, `transport` (`P2P` vs `UDP_RELAY`), `delay`, `avg_rtt`, `last_rtt`, `rollbacks` (`max` e `resim`) e `desyncs`.

### Testes & Verificação
- Novo teste unitário em `tests/test_core_hal.cpp` cobrindo contagem de vitórias P1/P2, empate por HP igual, proteção contra contagem dupla e reset de placar em `OnlineOverlay`.

---

## [v0.2.0-alpha.16] — 2026-12-24

### Corrigido
- **Menu `BUTTON CONFIG` (`DEVICE < GAMEPAD >`) para Hitbox / Arcade Stick / Gamepad (`include/xmvsf/hal/overlay_menu.hpp`, `src/hal/overlay_menu.cpp`):**
  - Corrigida a contagem de itens roláveis no modo `GAMEPAD` (`kBtnConfigPadItems`: `14 -> 18`), restaurando o acesso completo às linhas **`START`**, **`COIN / SELECT`**, **`RESET DEFAULTS`** e **`BACK TO MENU`** após a adição dos 4 direcionais remapeáveis (`UP / DOWN / LEFT / RIGHT`).
  - Corrigido o rebote de 1 frame ao capturar direcionais customizados (como **`DIR (RIGHT)` → `RS_RIGHT`** em controles Hitbox): ao concluir a captura, todas as bordas de navegação (`prev_up_/down_/left_/right_`) são travadas até o botão ser solto, impedindo que o direcional recém-mapeado cicle imediatamente para `< AUTO >`.

### Testes & Verificação
- Novo teste de regressão em `tests/test_core_hal.cpp` cobrindo captura de `RS_RIGHT` em `DIR (RIGHT)` com o botão mantido pressionado no frame seguinte e rolagem completa até `START`, `COIN`, `RESET DEFAULTS` e `BACK TO MENU`.

---

## [v0.2.0-alpha.15] — 2026-12-24

### Adicionado
- **Fallback Automático UDP Relay para CGNAT / NAT Simétrico (`include/xmvsf/net/netplay_session.hpp`, `src/net/netplay_session.cpp`, `include/xmvsf/net/lobby_client.hpp`, `src/net/lobby_client.cpp`, `src/net/online_overlay.cpp`, `src/runtime/main.cpp`, `tools/xmvsf_lobby_server.py`):**
  - Ao aceitar um desafio no Lobby, ambos os clientes continuam tentando **UDP Hole Punching P2P direto** primeiro (0 sobrecarga e menor latência possível).
  - Se o NAT/CGNAT de algum dos lados bloquear a conexão direta por `3,0s` (`kRelayFallbackDelayMs = 3000 ms`), `NetplaySession` chaveia automaticamente para o **UDP Relay** embutido no próprio [tools/xmvsf_lobby_server.py](tools/xmvsf_lobby_server.py) na mesma porta `7777/UDP` com cabeçalho binário ultraleve de **9 bytes (`XVRL` + `match_id` + `role`)**, exibindo o indicador **`RLY`** em dourado no HUD de Netplay.
- **Bloqueio / Desbloqueio Persistente de Jogadores por `player_id` (`include/xmvsf/net/lobby_client.hpp`, `src/net/lobby_client.cpp`, `include/xmvsf/net/online_overlay.hpp`, `src/net/online_overlay.cpp`, `src/runtime/main.cpp`):**
  - Recusar um desafio (`BACK`) ou deixar os 10s expirarem continua sem bloquear o adversário.
  - Na tela **`ONLINE CHALLENGERS` (`F1`)**, selecionar um jogador e apertar **`HP` (controle/stick) ou tecla `B`** alterna **Bloquear / Desbloquear** aquele `player_id` (persistido em `extracted/xmvsf_blocked.ini`, mantendo o bloqueio mesmo se o jogador trocar de nickname). Jogadores bloqueados aparecem como **`BLOCKED`** em vermelho e seus desafios são recusados silenciosamente sem abrir o banner **`NEW CHALLENGER!`**.
- **Persistência do Endereço do Lobby + Input Delay Automático (`AUTO`) por Ping (`include/xmvsf/net/player_identity.hpp`, `src/net/player_identity.cpp`, `include/xmvsf/net/udp_transport.hpp`, `src/net/udp_transport.cpp`, `tools/xmvsf_launcher.py`, `src/runtime/main.cpp`):**
  - O último endereço `Lobby:` usado e o estado de `Desafios Arcade` ficam salvos em `extracted/xmvsf_identity.ini` e são pré-carregados automaticamente no Launcher.
  - Novo seletor **`Delay: AUTO / 0f / 1f / 2f / 3f / 4f`** no Launcher (`--delay auto` por padrão), recomendando automaticamente o delay ideal pelo RTT do adversário (`<=25 ms -> 0f`, `<=55 ms -> 1f`, `<=105 ms -> 2f`, `<=155 ms -> 3f`, `>155 ms -> 4f`).
- **Retorno Limpo da Luta Online ao Modo Arcade + Alerta Sonoro no `"NEW CHALLENGER!"` (`include/xmvsf/net/netplay_session.hpp`, `src/net/online_overlay.cpp`, `src/runtime/main.cpp`):**
  - Chegada de desafio no Arcade dispara alerta sonoro arcade (`trigger_parry_sfx(2u)`).
  - Pressionar **`Shift+F1`** (ou **`Reset Game`** no menu `TAB`), ou aguardar `2,5s` após desconexão/timeout do adversário, encerra a sessão online de forma limpa, re-arma o socket NAT `p2p_sock_` para o próximo adversário e devolve o jogador ao Modo Arcade/Treino local sem reiniciar o jogo.
- **Direcionais `UP / DOWN / LEFT / RIGHT` Remapeáveis para Gamepad / Hitbox / Arcade Stick (`include/xmvsf/hal/input_manager.hpp`, `src/hal/input_manager.cpp`, `src/hal/overlay_menu.cpp`):**
  - `BUTTON CONFIG` no modo **`DEVICE < GAMEPAD >`** agora exibe e permite remapear **`UP / DOWN / LEFT / RIGHT`** (padrão `AUTO` = D-Pad + Analógico Esquerdo), com captura ao vivo de **D-Pad (`DPAD_*`), Analógico Esquerdo (`LS_*`), Analógico Direito (`RS_*`) ou qualquer botão físico** — resolvendo controles **Hitbox** e arcade sticks com mapeamento customizado.
- **Perfil Online Persistente Fora da Pasta da Versão/ROM (`include/xmvsf/net/player_identity.hpp`, `src/net/player_identity.cpp`, `tools/xmvsf_launcher.py`, `src/runtime/main.cpp`):**
  - `xmvsf_identity.ini` e `xmvsf_blocked.ini` agora são salvos no diretório de perfil do usuário (`%APPDATA%\xmvsf-hyper-reborn\` no Windows e `~/.config/xmvsf-hyper-reborn/` no Linux/macOS), com migração automática na primeira execução a partir de `extracted/` — evitando rotação acidental de `player_id` e erro `NICKNAME IN USE` ao atualizar o jogo ou reextrair a ROM.

### Testes & Verificação
- Novos testes automatizados em `tests/test_core_hal.cpp` e `tests/test_launcher.py` cobrindo encaminhamento binário `XVRL` do UDP Relay, gatilho automático de fallback CGNAT após 3s, persistência de bloqueio por `player_id`, migração de perfil persistente fora de `extracted/`, direcionais remapeáveis de Gamepad/Hitbox (`DPAD`/`LS`/`RS`/botões) e recomendação de delay por RTT.

---

## [v0.2.0-alpha.14] — 2026-12-24

### Adicionado
- **Netplay Online GGPO Rollback P2P via UDP + Lobby com Bandeiras de Países, Nickname Fixo por ID e `"NEW CHALLENGER!"` no Modo Arcade (`include/xmvsf/net/udp_transport.hpp`, `src/net/udp_transport.cpp`, `include/xmvsf/net/netplay_session.hpp`, `src/net/netplay_session.cpp`, `include/xmvsf/net/player_identity.hpp`, `src/net/player_identity.cpp`, `include/xmvsf/net/lobby_client.hpp`, `src/net/lobby_client.cpp`, `include/xmvsf/net/online_overlay.hpp`, `src/net/online_overlay.cpp`, `include/xmvsf/hal/country_flags.hpp`, `src/hal/country_flags.cpp`, `tools/xmvsf_lobby_server.py`, `tools/xmvsf_launcher.py`, `src/runtime/main.cpp`):**
  - **Transporte UDP P2P Rollback (`Spec 005`):** socket UDP não-bloqueante com 8 inputs redundantes por pacote, handshake automático de regras (`3v3`/`2v2`, `Parry`, `AirDash`, `Roll`, `ComboBreaker`, `PatchSystem`), verificação periódica de CRC-32 a cada 60 frames para detecção instantânea de desync, supressão de SFX duplicado durante resimulação e suporte a resolução de DNS (`getaddrinfo`).
  - **NAT Traversal (UDP Hole Punching) pronto para internet real:** socket P2P dedicado com `P2P_PROBE` periódico + transferência do mesmo socket mapeado no NAT para `NetplaySession::start_punched(...)` + envio simultâneo de pacotes `Punch` a cada 120 ms.
  - **Identidade Persistente & Reserva Exclusiva de Nickname:** gera `player_id` único (64-bit hex) e `auth_token` privado em `extracted/xmvsf_identity.ini`; o servidor de Lobby ([tools/xmvsf_lobby_server.py](tools/xmvsf_lobby_server.py)) vincula cada `Nickname` exclusivamente ao seu `player_id` (via hash SHA-256), bloqueando impostores com `NICK_IN_USE`.
  - **Tela In-Game `ONLINE CHALLENGERS` (`F1`) + 24 Bandeiras Pixel-Art (`16×11`):** exibe jogadores online (`BR`, `AR`, `CL`, `CO`, `PE`, `UY`, `MX`, `US`, `CA`, `PT`, `ES`, `FR`, `UK`, `DE`, `IT`, `JP`, `KR`, `CN`, `AU`, `NL`, `SE`, `PL`, `RU`, `XX`), nickname, modo (`3v3`/`2v2`), ping e status; durante o Modo Arcade, receber um desafio abre o banner **`NEW CHALLENGER!`** no topo (`START` aceita / `BACK` recusa) com entrada direta em luta P2P GGPO.
  - **Launcher atualizado:** novos campos **Online Nick**, **País**, **Lobby (`ip:port`)** e switch **Desafios Arcade**.
- **Tela de Apresentação da Fase 3v3 (`STAGE 01 — THE CATARACT`) com os 6 Lutadores Animados em Sincronia Exata (`src/hal/mvc2_team_system.cpp`):**
  - Renderiza o 3º lutador de ambos os lados na tela do mapa da fase (`loop_phase == 2`) executando a animação oficial de apresentação da Capcom (`Bank 0x32, Seq 0x06`) com decodificação de `flip_x`/`flip_y` por tile (`0x20`/`0x40`), paletas customizadas `C3..C6`, Shadow e cor oficial de P1/P2.
  - Promove `0x00FF5140: 1 -> 2` no Frame 1 sem alterar os timers originais da Capcom (preservando 100% da duração original de 95f/155f) para que todos os 6 lutadores apareçam e façam suas apresentações no exato mesmo frame.
- **Pose Oficial de Confirmação (`Bank 0x32, Seq 0x06`) para o 3º Lutador na Tela de Seleção de Personagem (`include/xmvsf/hal/mvc2_team_system.hpp`, `src/hal/mvc2_team_system.cpp`):**
  - Ao confirmar o 3º personagem no modo 3v3, ele agora executa sua animação oficial de confirmação da Capcom com a paleta exata escolhida (Soco, Chute, Shadow ou Custom `C3..C6`).

### Melhorado
- **Refinamento Completo das Paletas Customizadas `NOIR` (`C4`) (`src/hal/custom_palette.cpp`):**
  - **Wolverine, Cyclops, Sabretooth e Rogue:** preservam bit a bit o **amarelo/bege vibrante original da Capcom** (`hue_deg < 0`), com Cyclops `NOIR` escurecido (`val_scale = 0.18f`) para igualar o grafite stealth do Wolverine.
  - **Sabretooth, Charlie, Storm e Juggernaut:** curvas de luminosidade calibradas a partir dos índices exatos da ROM (`0x001145A8`) para manter dobras, bolsos, capas, botas e pernas de trás 100% nítidos sem áreas esmagadas em preto chapado.
  - **Chun-Li:** preservação de destaques pastel/especulares (`v > 0.95 && s < 0.70`) em `remap_cloth_pixel`, restaurando os 6 níveis distintos de luz e sombra nas botas e no vestido.
- **Tela de VS 3v3 & Mapa da Fase (`src/hal/mvc2_team_system.cpp`):**
  - Preservação de **`PRESS START` / `INSERT COIN`** (`y < 28`) sempre na frente dos retratos superiores da tela de VS 3v3, com o par do topo ancorado rente às bordas originais da Capcom (evitando corte reto nas costas) e reposicionamento lateral dos lutadores no Mapa da Fase.
- **Cobertura Nativa C++20 ampliada para `7.564` funções (`302.473` instruções, `2.484` jump tables):**
  - `+12` novos seeds incorporados (`7.153` seeds únicas) e novos testes automatizados (stress test real de UDP Loopback com `60 ms` RTT + `3%` packet loss e `0` desyncs + teste de reserva exclusiva `Nickname -> player_id`).

### Corrigido
- **Tela de VS 3v3 cobrindo o Mapa da Fase 1P Arcade (`src/hal/mvc2_team_system.cpp`):**
  - Restringida a ativação da tela de VS 3v3 para `loop_phase >= 4`, deixando o Mapa da Fase (`loop_phase == 2`) 100% limpo.
- **Paletas Customizadas (`C3..C6`) ausentes nos Lutadores #1 e #2 no Mapa da Fase (`src/hal/custom_palette.cpp`, `tests/test_core_hal.cpp`):**
  - Habilitado `CustomPaletteSystem` também em `loop_phase == 2` (mantendo a tela de VS `loop_phase >= 4` e telas pós-luta `mode > 8` intactas).
- **Cor de Chute Fraco (`alt_color`) não aplicada ao 3º Lutador na Tela de Seleção (`src/hal/mvc2_team_system.cpp`):**
  - O 3º lutador confirmado agora recarrega sua paleta oficial/customizada da ROM em vez de ficar preso na paleta de preview do cursor.

---

## [v0.2.0-alpha.13] — 2026-12-23

### Adicionado
- **Tela de VS / Loading 3v3 com os 3 Personagens Oficiais por Time (`include/xmvsf/hal/mvc2_team_system.hpp`, `src/hal/mvc2_team_system.cpp`, `src/hal/ppu_renderer.cpp`, `src/runtime/main.cpp`, `specs/012-native-3v3-hud/spec.md`):**
  - No modo **3v3**, a tela de VS / Loading exibe todas as **6 ilustrações multi-paleta oficiais da Capcom** (3 por time: Point, Assist 1 e Assist 2) decodificadas diretamente da ROM (`0x000F9DE6`, bancos de 5 paletas `0x0011A27C` / `0x0011AE9C`, com suporte a Shadow), escaladas a ~78% e ancoradas rente às bordas laterais (sem linha reta flutuante).
  - Alinhamento individual por topo real do rosto (`kVsFaceTopPx` para todos os 19 personagens) para dar espaço limpo entre personagens menores (Wolverine, Gambit) e grandes (Magneto, Sabretooth, M. Bison, Zangief, Juggernaut).
  - Animação determinística de slide-in escalonado + deriva lenta para o centro (`±0,11 px/f`), fade-out sincronizado em tempo real com o brilho CRAM da Capcom, preservação do logo **`VS`** (`pal 24`) na frente e oclusão pixel a pixel pelas **duas metades da porta metálica "X-MEN vs STREET FIGHTER"** (`Scroll1 pal 32..63` + `Scroll2 pal 64..95`, `prio >= 6`) ao fechar. Modo **2v2** e chefe **Apocalypse (`0x10`)** permanecem 100% nativos.
- **Animações de Pulo de Entrada e Saída estilo MvC2 nos Especiais Duplos e Triplos (`src/hal/mvc2_team_system.cpp`):**
  - Parceiros (`Partner 1` e `Partner 2`) agora saltam de fora para dentro da tela com pose oficial de pulo da Capcom (`Bank 0x02`) antes de disparar o Hyper e saltam para fora da tela ao finalizar, em vez de aparecer/desaparecer instantaneamente.
- **Especial Duplo (`↓ ↘ → + HP+HK`) no Modo 3v3 com Vozes Oficiais de Todos os 19 Lutadores + Barra Laranja Dupla (`src/hal/mvc2_team_system.cpp`):**
  - No modo **3v3**, `↓ ↘ → + HP+HK` (com 2+ barras) agora dispara o Especial Duplo de 2 barras com `$259 = 0x00` no Point — restaurando as falas icônicas de startup (*"Let's go, bub!"*, *"Messatsu!"*, *"Mega Optic Blast!"*, *"Shinku Hadoken!"*, *"Yoga Inferno!"*, etc.) para todo o elenco, acompanhado da barra laranja dupla de 44 frames e do pulo de entrada/saída do parceiro.
- **Partículas Azuis Oficiais do Super Pulo no Air Dash Universal (`src/hal/air_dash.cpp`, `src/runtime/main.cpp`, `specs/014-universal-air-dash/spec.md`):**
  - Substituídos os traços brancos de overlay pelo emissor nativo de partículas azuis cintilantes do Super Pulo da Capcom (**`sub_065A20`**, objeto `$24 = 0x0034`) em todas as 8 direções, com histórico de commits de referência documentado na Spec 014.

### Melhorado
- **Wave-Dash no Chão com `LB` em Latência Zero (`src/hal/mvc2_team_system.cpp`):**
  - No modo 3v3, pressionar `LB` no chão agora injeta um pulso limpo de **1 frame de `3P (LP+MP+HP)` no Frame 1 do aperto** (sem esperar soltar o botão e sem frames residuais ao agachar), deixando o wave-dash (`LB → Baixo → LB → Baixo`) e o Advancing Guard idênticos à fluidez do `3P` nativo, mantendo **Segurar LB (0,60s) = Tag-In** e **`LB + LT` = Team Hyper**.
- **Filtro Bilinear Aplicado aos Overlays de Jogo (`src/hal/video_gl.cpp`):**
  - Overlays na resolução do jogo (`384×224` / `480×224`, incluindo a tela de VS 3v3 e callouts arcade) agora respeitam o filtro ativo (**`GL_LINEAR` no Bilinear**, `GL_NEAREST` no Nearest/Sharp) e o viewport de aspecto (`Native` / `4:3` / `Stretch`), mantendo o Menu de Pausa `640×480` sempre nítido.
- **Cobertura Nativa C++20 ampliada para `7.552` funções (`302.240` instruções, `2.484` jump tables):**
  - `+170` novos seeds incorporados (`7.141` seeds únicas), mantendo **100.00% de execução nativa** e determinismo GGPO bit-exact.

### Corrigido
- **Corrupção de Cores no Cenário (Cachoeira e Samambaia da Savage Land) Durante Especial Triplo (`src/hal/mvc2_team_system.cpp`, `src/hal/custom_palette.cpp`):**
  - Realocado o bloco CRAM do Virtual Partner 2 de `Pal 28..30` para o slot ocioso do Partner adversário (`Pal 21..23` para P1 / `Pal 18..20` para P2) com backup/restore automático, eliminando qualquer conflito com props de cenário em todas as 11 fases.
- **Paletas Quebradas na Tela de VS / Loading com Cores Customizadas (`src/hal/custom_palette.cpp`):**
  - Restringido o override de cores customizadas à grade de seleção (`mode == 0x04, loop_phase == 0`) e à batalha ativa (`mode == 0x08`), deixando intactos os retratos multi-paleta da tela de VS e telas pós-luta.
- **Glitch na Apresentação (Attract Mode) com Seletor de Fase Fixo (`src/runtime/main.cpp`):**
  - O override de `stage_select` (`0x00FF5113`) agora só atua quando há partida humana ativa (`0x00FF5100 == 1`), preservando 100% da introdução/Attract Mode.
- **Preservação de Toggles no Restore Manual (`F7` / Menu LoadState) e Logs de Menu (`src/runtime/main.cpp`, `src/debug/flight_recorder.cpp`):**
  - Restores manuais preservam os toggles ativos do usuário (`air_dash_mode`, `roll_mode`, `combo_breaker_mode`, `parry_mode`) sem afetar `net::restore_full_state` do GGPO, e alterações no Menu de Pausa agora são registradas com `[MENU]` no Flight Recorder.

---

## [v0.2.0-alpha.12] — 2026-12-22

### Adicionado
- **Air Dash Universal 8-Way para M. Bison, Rogue, Chun-Li e Zero Chun-Li (`include/xmvsf/hal/air_dash.hpp`, `src/hal/air_dash.cpp`):**
  - **M. Bison (`0x1C`):** habilitado o Air Dash Universal completo em 8 direções com animações oficiais de dash no chão da Capcom (`Bank 0x04`, frente e trás).
  - **Rogue (`0x06`), Chun-Li (`0x16`) e Zero Chun-Li (`0x24`):** preservam intacto o Air Dash frontal nativo da Capcom e ganham Air Dash Universal para trás, diagonais e verticais (Chun-Li / Zero Chun-Li mantêm pose aérea limpa sem cambalhota no ar).
- **Animações Oficiais de Backdash no Air Dash para Trás (`src/hal/air_dash.cpp`):**
  - Aplicados os sprites oficiais do backdash da Capcom (`Bank 0x04, D1=0x02`) exclusivamente no Air Dash para trás para **Wolverine** (`kf[0..1]` puros sem giro no ar), **Ryu & Ken** (`kf[1..2]` pose icônica do pulo para trás sem frames de caminhada), **Rogue**, **Gambit**, **Sabretooth**, **Juggernaut**, **Dhalsim**, **M. Bison**, **Akuma** e **Charlie/Shadow**, mantendo o Air Dash frontal original inalterado.

### Melhorado
- **Otimização do Renderizador OBJ da PPU (`src/hal/ppu_renderer.cpp`):**
  - Adicionado culling de sprite inteiro fora da tela, checagem de limites por tile em `gfx_4bpp` e early-out para células vazias `(cell & 0x80)` antes do acesso à GFX, eliminando engasgos em picos de 1.024 sprites (mantendo ordem exata de nibbles 4bpp par=low / ímpar=high).
- **Cobertura Nativa C++20 ampliada para `7.404` funções (`297.719` instruções, `2.472` jump tables):**
  - `+68` novos seeds incorporados a partir de relatos da comunidade (`6.971` seeds únicas), mantendo **100.00% de execução nativa** em sessões prolongadas.

### Corrigido
- **Bug Clássico de Dano do LK Tatsumaki do Akuma (`include/xmvsf/hal/memory_bus.hpp`, `src/hal/memory_bus.cpp`, `src/runtime/main.cpp`):**
  - Corrigido em memória (via `patch_rom_data_u8` seguro com verificação do byte original, sem alterar nenhum arquivo de ROM em disco) o erro da tabela de dano da Capcom (`0x000971C2`, Akuma `0x1E` ID `0x3A`): o LK Tatsumaki causava `16` (`0x10`) por hit — mais que o dobro do MK (`7`) e HK (`6`) — e agora causa **`7` (`0x07`) por hit** (paridade com o MK e com o LK/MK do Ken).
- **Som Nativo ao Mover o Cursor na Tela de Seleção (`include/xmvsf/hal/secret_roster.hpp`, `src/hal/secret_roster.cpp`, `src/runtime/main.cpp`):**
  - Restaurado o efeito sonoro QSound oficial da Capcom (`sub_078A5C`: `0x84` para P1 e `0x85` para P2) a cada movimento no grid 4×5 expandido.
- **Tom de Pele Original Preservado nas Cores Customizadas `C3..C6` (`src/hal/custom_palette.cpp`):**
  - Todas as cores customizadas (`BROWN`, `NOIR`, `VIOLET`, `SILVER`) agora leem a paleta base P1 oficial da ROM (`0x001145A8`) preservando o brilho de fade/Super Freeze da VRAM, garantindo **100% do tom de pele original** nos lados P1, P2 e em mirror matches.
- **Assist Travando em Tela no Modo 3v3 (`src/hal/mvc2_team_system.cpp`):**
  - Bloqueado o Tag-In nativo (`HP+HK`) enquanto um Assist ou Team Hyper estiver ativo, com guarda contra troca inesperada de Point/Partner e timeout de segurança de 150 frames em `AssistHit`.
- **Telemetria do Flight Recorder (`src/debug/flight_recorder.cpp`):**
  - Corrigido o endereço de `game_mode` (`0x00FF5104`) e adicionados detectores automáticos de `GAMEPLAY_SOFTLOCK` (sem exigir botão pressionado) e `OBJ_RAM_CORRUPT`.

---

## [v0.2.0-alpha.11] — 2026-12-21

### Adicionado
- **Seletor de Fase Clean-Room (`Spec 024`) (`include/xmvsf/hal/overlay_menu.hpp`, `src/hal/overlay_menu.cpp`, `src/runtime/main.cpp`, `specs/024-stage-select/spec.md`):**
  - Nova opção **`SELETOR FASE` / `STAGE SELECT`** no Menu de Pausa (`TAB` / segurar `START` 2s), persistida em `xmvsf_config.ini` (`stage_select=auto|0..10`), permitindo escolher qualquer uma das **11 fases nativas da ROM Euro `961004`** (`00: APOCALYPSE` até `10: MALL MAYHEM`) ou manter `AUTO (ARCADE)`.
  - Escreve diretamente no endereço oficial verificado **`0x00FF5113` (`-$2EED(A5)`)** antes da carga da luta para que o motor nativo da Capcom inicialize 100% dos tiles, paletas, paralaxe, altura do chão e trilha QSound da fase — com determinismo GGPO Rollback automático (zero campos extras em `FullMachineState`).
- **Exibição Simultânea dos 3 Lutadores na Tela de Seleção 3v3 (`include/xmvsf/hal/mvc2_team_system.hpp`, `src/hal/mvc2_team_system.cpp`):**
  - Captura os sprites OBJ nativos + paleta final (incluindo **Cores Customizadas** e **Shadow**) do 2º e 3º lutadores escolhidos e os compõe em formação escalonada de **3 lutadores em pé juntos** nas laterais (P1 esquerda / P2 direita), com prioridade nativa à frente do losango da grade 4×5 (`live_pal[232..235]`).
  - **Card `#3` ao vivo no topo (`[1] [2] [3]`):** exibe em tempo real o retrato oficial do 3º personagem sob o cursor durante `PICK 3RD!`.

### Melhorado
- **HUD de Batalha 3v3 Mais Limpo e Alinhado (`src/hal/mvc2_team_system.cpp`):**
  - O **2º raio azul (`y = 39..56`)** agora exibe diretamente o **3º lutador (Assist 2)** alinhado ao lado da **própria barra de vida e nome dele** (`y = 48..54`), removendo o 3º raio órfão que ficava abaixo sem barra na frente.
- **Documentação (`README.md`, `README.en.md`):**
  - Removida referência antiga ao modo `2-Way` no Dash Aéreo Universal (consolidado em **`8-Way MvC2`** estilo Magneto/Storm) e adicionadas as Specs `023` (Cores 6 Botões) e `024` (Seletor de Fase).

### Corrigido
- **Preview de Cores ao Vivo (`LB`/`LT`) no 2º e 3º Personagem (`src/hal/custom_palette.cpp`, `src/hal/secret_roster.cpp`):**
  - Corrigido o índice de paleta OBJ no Character Select seguindo exatamente a rotina da Capcom (`04B77A..04B7B2`): Pick #2/#3 usa **pal `13`** (ou **`14`** quando o Pick #1 é Wolverine) para P1 e **pal `16`** (ou **`17`**) para P2 — eliminando a alteração acidental nos retratos da grade (`pal 18` Sabretooth / `pal 21` Zangief) e fazendo a troca em tempo real funcionar em todos os slots.
- **Enquadramento do Retrato do Ken na Grade 4×5 (`src/hal/secret_roster.cpp`):**
  - Ajustado o retrato do **Ken** no canto inferior direito (`+4 px`, `104%`) para manter o braço erguido visível e alinhado rente à borda diagonal direita da célula.

---

## [v0.2.0-alpha.10] — 2026-12-20

### Adicionado
- **Grid 4×5 Expandido no Character Select (20 Slots, Clean-Room CPS-2 Nativo) (`include/xmvsf/hal/secret_roster.hpp`, `src/hal/secret_roster.cpp`):**
  - Coluna central dedicada no trapézio 3D com **`?` Random** (em tipografia arcade **Spec 022 GoldFire**), **Zero Chun-Li (`0x24`)**, **Shadow** (paleta obsidiana com visor brilhante) e **Akuma (`0x1E`)** — totalmente navegável em 4 direções, 100% determinístico no GGPO Rollback.
  - Renderização 100% nativa no framebuffer indexado CPS-2 usando os próprios sprites oficiais de seleção da ROM (`0x2A355C` + offsets exatos `0x2BD510`), fade-in sincronizado no Frame 0 (zero flash da grade 4×4 original), fundo em **gradiente suave Cosmic Sapphire de 15 tons (`kPalGridBg = 231`)**, selos oficiais `1P`/`2P` limpos (`ty = 1`) e recomposição de primeiro plano respeitando a prioridade real de hardware CPS-2 (`spr_prio > sc2_prio`, mantendo mãos, pernas e nomes dos lutadores na frente da grade).
- **Sistema de Cores Personalizadas nos 6 Botões (`Spec 023`) (`include/xmvsf/hal/custom_palette.hpp`, `src/hal/custom_palette.cpp`, `specs/023-custom-character-colors/spec.md`):**
  - Expande as 2 cores nativas para **6 cores independentes por personagem** em 2v2 e 3v3: `LP` (Arcade P1), `MP` (Arcade P2), `HP` (**BROWN**), `LK` (**NOIR**), `MK` (**VIOLET**) e `HK` (**SILVER**).
  - **Preview ao vivo** no Character Select com `LB`/`LT` (`Q`/`E` no teclado P1) exibindo selo `C1..C6` em **Spec 022**.
  - **Máscaras exatas de 15 bits de roupa (`kCharClothMasks`)** para todos os 18 lutadores jogáveis (verificadas na tabela CPS-2 `0x1145A8`), garantindo **100% da pele, olhos, dentes, garras, cabelo e contornos originais intocados**, além de curva de contraste com realce especular em temas escuros (`NOIR`), preservação de flashes de impacto/Super/Shadow/Parry, suporte opcional a paletas editáveis em `extracted/palettes/custom_colors.ini`, toggle `6-BTN COLORS` no Menu de Pausa e serialização completa em `FullMachineState` (GGPO Rollback).

### Melhorado
- **Cobertura Nativa C++20 ampliada para `7.342` funções (`294.646` instruções, `2.442` jump tables):**
  - `+141` novas funções nativas recompiladas a partir das seeds coletadas em testes (`6.903` seeds únicas), mantendo **100.00% de execução nativa com 0 fallbacks** em sessões contínuas.

### Corrigido
- **Air Dash Cancel estilo Magneto/Storm & Pushbox Aérea (`src/hal/air_dash.cpp`):**
  - Adicionada pushbox aérea (`|dy| < 56 px`, separação mínima `40 px`) durante o Air Dash horizontal para impedir que o lutador atravesse o tronco do oponente em combos aéreos (`j.LP → j.LK → j.MK → Dash`), preservando cross-ups legítimos por cima da cabeça.
  - Cancelamento imediato de golpes aéreos (`0x24`/`0x26`) para salto neutro (`0x06`/`0x1C`) com limpeza da trava de Magic Series (`$A7`), flags de ataque (`$64`), hitstop (`$85`) e lockout (`$147`), permitindo encaixar `j.LP → j.LK → j.MP → j.HP` logo após o Air Dash.
- **Esquiva Roll (`LP+MP`) em agarrões e ao levantar (`src/hal/roll_system.cpp`):**
  - Impedido o cancelamento acidental de agarrões/montarias ativas (ex.: agarrão na cabeça do Wolverine) via checagem de `opp_ctrl == 0x0008 / 0x0004` e altura do chão.
  - Corrigida a orientação ao levantar do roll (frames `16..26`), encarando o oponente imediatamente sem ficar de costas.

---

## [v0.2.0-alpha.9] — 2026-12-20

### Adicionado
- **Combo Breaker Anti-Infinita & Anti-Spam de Projéteis (`include/xmvsf/hal/combo_breaker.hpp`, `src/hal/combo_breaker.cpp`):**
  - Corrigida a checagem de `is_opponent_in_super()` para bloquear apenas **Hyper Combos reais** (`$259 >= 0x08` ou `$257 != 0`), liberando especiais normais (`$259` em `0x02..0x06`, como *Gene Splice* / Shoryuken e *Optic Blast* do Cyclops).
  - **Juggles aéreos (`posture == 4`) e combos corpo-a-corpo (`<= 110 px`):** Combo Breaker (`MP+MK`, 1 barra de Super) liberado imediatamente contra especiais/magias, quebrando a infinita do Cyclops e loops equivalentes.
  - **Projéteis à distância no chão (`> 110 px`):** preserva o **Parry** nas 3 primeiras repetições (`<= 3`) e libera o **Combo Breaker a partir da 4ª magia consecutiva (`> 3`)** na janela rolante de `180` frames (3s), tanto em hitstun quanto em defesa — 100% determinístico no GGPO Rollback.
- **Licença GNU GPL v3.0 (`LICENSE`):**
  - Adicionado o texto oficial integral da **GNU General Public License v3.0** na raiz do repositório.

### Corrigido
- **Teleporte em Roll, Air Dash, Assist e Combo Breaker na metade esquerda das fases (`src/hal/roll_system.cpp`, `src/hal/air_dash.cpp`, `src/hal/mvc2_team_system.cpp`, `src/hal/combo_breaker.cpp`):**
  - Coordenadas `world_x` em XMVSF são `i16` com sinal centradas em `0` (negativas na metade esquerda das fases, ex.: Fábrica `B-5`). Substituído o piso positivo hardcoded (`0x0028` / `0x0040`) pelo envelope assinado **`[-0x0400, +0x0600]`**, eliminando definitivamente o teletransporte ao rolar no canto esquerdo, o teleporte no Air Dash pra trás do Wolverine e o spawn recuado do Assist do Sabretooth.
- **Roll autoritativo (`roll_x`), animação preservada, cross-through completo e Guard Cancel (`include/xmvsf/hal/roll_system.hpp`, `src/hal/roll_system.cpp`):**
  - Travada a posição X autoritativa `roll_x` em `pre_frame` e `post_frame`, `cross_through` em todos os 26 frames, zero hitstop (`$85`/`$4E`), `$34`/`$38` fixados no keyframe de roll com `$08=2`/`$A4=0`, sincronização de **`$A3` e `$4B`** ao terminar o roll e suporte a **Guard Cancel Roll** em `ctrl == 4` (blockstun de projétil).
- **Atalhos `LB` e `LT` no modo Gravação/Loop de Macro do P2 (`include/xmvsf/hal/training_mode.hpp`, `src/hal/training_mode.cpp`, `src/runtime/main.cpp`):**
  - `training_sys.apply_dummy_pre(bus)` agora roda **antes** de `mvc2_team`, `air_dash`, `roll` e `parry`, garantindo que os atalhos `LB`/`LT` (Dash 3P, Super Pulo 3K, Tag, Team Hyper) funcionem normalmente durante a gravação (`F9`) e o loop (`F10`) do dummy P2.
- **Spawn de Assist na metade direita das fases (`src/hal/mvc2_team_system.cpp`):**
  - `camera_x_for_layer` agora usa fallback na câmera principal real (`0xFF51CC`) em vez de `0` e valida `facing` contra o oponente para evitar assistentes nascendo longe do Point.

---

## [v0.2.0-alpha.8] — 2026-12-19

### Adicionado
- **Dump `F12` com registradores de prioridade CPS-B & upload automático no Launcher (`src/hal/ppu_renderer.cpp`, `tools/xmvsf_launcher.py`):**
  - `extracted/frame_native_<frame>.json` gerado pela tecla **`F12`** agora inclui `vid_ctrl`, `prio_ctrl`, `scroll_prios` (`[sc1, sc2, sc3]`), os 4 `hi_mask[0..3]` (`cps_b[0x28..0x2E]`) e todos os `raster_slices` ativos.
  - O botão **Reportar Bug (GitHub)** no launcher agora detecta automaticamente o dump `F12` mais recente (`frame_native_*.json`), envia via serviço de paste e anexa o link na Seção 2 da Issue.

### Melhorado
- **Cobertura Nativa C++20 ampliada para `7.201` funções (`289.616` instruções, `2.414` jump tables):**
  - Sessões completas de gameplay agora atingem **100.00% de execução nativa C++20 com 0 fallbacks** (validado em sessão contínua de 11m56s / 74M+ chamadas nativas).

### Corrigido
- **Travamento após Parry / warm-reset Z80 (`src/m68k/hybrid_runner.cpp`, `src/hal/memory_bus.cpp`):**
  - `HybridRunner::call_subroutine()` agora isola os 128 bytes abaixo de `A7`, mascara IRQs (`SR=0x2700`, `pending_irq_mask=0`) e usa retorno sentinela limpo (`0x00000000`), evitando corrupção de pilha/crash para Boot/Title ao disparar VFX de Parry.
  - Escrita de `0x00` em `0x619FFB` sempre confirma `0x77` em `0x619FFF` mesmo com áudio Z80 real ativo, eliminando o deadlock no loop de espera em `0x0859A2`.
- **Chefe solo Apocalypse (`0x10`) não encerrava a luta em modo 3v3 (`src/hal/mvc2_team_system.cpp`):**
  - `Mvc2TeamSystem` agora reconhece o Apocalypse como chefe solo (`members[1]`/`members[2]` marcados como `Ko` com `0 HP`), impedindo a promoção automática de um 3º parceiro CPU fantasma (`Juggernaut`) em `0xFF4C00` e ocultando os retratos/barra falsos de reserva no HUD do chefe.
- **Prioridade CPS-2 de sprites (`OBJ`) vs camadas de fundo (`Scroll`) na fase da Selva (`src/hal/ppu_renderer.cpp`):**
  - Corrigido o desempate de prioridade igual (`spr_prio == scroll_prio`) para corresponder ao hardware real CPS-2 (MAME `cps1.cpp`: `OBJ(p)` é desenhado antes de `Scroll(p)`), mantendo as ondinhas azuis da água (`prio 5`) apenas na água atrás das pedras amarelas (`Scroll 2`, `prio 5`) enquanto lutadores (`prio 6`) e HUD (`prio 7`) permanecem na frente.
- **3º lutador (ex.: Sabretooth / Birdy) falhando no Especial Triplo 3v3 (`src/m68k/cpu_context.cpp`):**
  - Aumentado o orçamento de ciclos por frame do *Virtual Partner 2* (`run_mvc2_partner2_pass`) de `15.000` para **`90.000`** ciclos (e `45.000` para draw) para que o loop de escurecimento de CRAM (`sub_01140C` → `sub_009C70`) termine em 1 frame e permita o spawn completo de projéteis/parceiros (ex.: Birdy do Sabretooth) independentemente da ordem da equipe.
- **Air Dash curto em modo 2v2 e exibição `A1`/`A2` no Treino (`src/hal/air_dash.cpp`, `src/hal/input_manager.cpp`):**
  - `AirDashSystem` agora mantém a velocidade horizontal do Air Dash enquanto o macro `3P` (`LB`) está pressionado em modo **2v2**, igualando a física e animação ao modo **3v3**, e preserva as flags `assist1`/`assist2` para o histórico de inputs (`A1`/`A2`) no Modo Treino.
- **Links do Pastebin no corpo da Issue do GitHub (`tools/xmvsf_launcher.py`):**
  - Movidos todos os links externos (Flight Recorder, PPU Dump `F12`, Seeds, Log completo) e linhas `[FREEZE]`/`[STALL]` para a **Seção 2 (topo)** do relatório, garantindo que o truncamento de URL do GitHub nunca corte os links de diagnóstico.

---

## [v0.2.0-alpha.7] — 2026-12-18

### Adicionado
- **Gameplay Flight Recorder sempre ativo (`include/xmvsf/debug/flight_recorder.hpp`, `src/debug/flight_recorder.cpp`, `src/runtime/main.cpp`):**
  - Gravador leve em *ring buffer* (últimos `1.500` eventos, 100% *read-only*, zero impacto no GGPO Rollback) que registra em `extracted/debug_flight_recorder.log`:
    - Transições de modo/round (`[MODE]`), inputs P1/P2 por delta (`[INPUT]`), golpes especiais (`[SPECIAL]`), Hypers (`[HYPER]`), `Super Freeze` (`[SUPER_FREEZE]`), agarrões/arremessos (`Thrown/Grab(0x0008)`), hits/defesas (`[STATE]`), Tech Hits (`[TECH_HIT]`), trocas (`[TAG]`), KOs (`[KO]`) e mecânicas HAL (`PARRY`, `COMBO_BREAKER`, `AIR_DASH`, `ROLL`, `TEAM_HYPER`, `ASSIST_CALL`).
    - Detecção automática de travadas: **`[STALL]`** (frame `> 50 ms`), **`[FREEZE] SUPER_FREEZE_STUCK`** (`SuperFreeze` preso `> 180` frames) e **`[FREEZE] GAMEPLAY_SOFTLOCK`** (lutadores e timer congelados `> 180` frames com input do jogador), com snapshot completo de RAM dos dois lutadores e `PC` do M68k.
    - Auto-flush periódico a cada 5 segundos (`300` frames) e imediato em qualquer `[STALL]`/`[FREEZE]`, preservando o diagnóstico mesmo se o usuário precisar fechar a janela à força.
- **Upload automático do Flight Recorder no botão `Reportar Bug (GitHub)` (`tools/xmvsf_launcher.py`):**
  - O relatório em 1 clique do launcher agora envia automaticamente o `debug_flight_recorder.log` via serviço de paste (`dpaste.com` → `dpaste.org` → `paste.c-net.org`), insere o link + `[raw]` na Issue do GitHub e destaca todas as linhas `[FREEZE]`/`[STALL]` detectadas.

### Melhorado
- **Clareza nos rótulos de Esquiva (Roll) no Launcher (`tools/xmvsf_launcher.py`):**
  - Renomeados os modos de `Off | Classic | KOF+Guard` para **`Off (Arcade) | Roll | KOF+Guard`**, deixando claro que `Off (Arcade)` desativa a esquiva rolada.

### Corrigido
- **Macro 3P (`LB` Dash) e 3K (`LT` Super Pulo) no Teclado em modo `2v2` (`src/hal/input_manager.cpp`):**
  - `poll_kb` agora converte `Assist1`/`Assist2` em **3P (`LP+MP+HP`)** e **3K (`LK+MK+HK`)** quando o jogo está em modo **2v2 Arcade** (igual ao comportamento já existente no gamepad USB), permitindo dar dash no chão com `LB` no teclado sem habilitar troca de assistentes em `2v2`.

---

## [v0.2.0-alpha.6] — 2026-12-17

### Adicionado
- **Relatório de Bug & Envio Automático de `runtime_new_seeds.txt` em 1 clique no Launcher (`tools/xmvsf_launcher.py`):**
  - Clicar em **Reportar Bug (GitHub)** agora coleta automaticamente o diagnóstico técnico Clean-Room (ambiente, backend de vídeo detectado `OpenGL 3.3/3.1/3.0/SDL_Renderer`, cascata de fallback, telemetria `[NativeStats]`, erros/avisos extraídos do `last_runtime.log`, `xmvsf_config.ini` sanitizado e seeds únicos de `runtime_new_seeds.txt`).
  - Upload automático em segundo plano via cascata HTTPS sem chave de API (**`dpaste.com`** → **`dpaste.org`** → **`paste.c-net.org`**) para o `runtime_new_seeds.txt` completo e logs longos (incluindo link `raw`), mantendo a Issue do GitHub limpa e dentro do limite de URL — com fallback automático para backup local (`extracted/reports/`) + área de transferência caso o usuário esteja offline.
  - Parser de seeds compatível tanto com o formato nativo do runtime (`0000E2`, 6 dígitos hex sem prefixo `0x`) quanto `0x0000E2`.
- **Flag CLI `--2v2` no Runtime (`src/runtime/main.cpp`, `tools/xmvsf_launcher.py`):**
  - O launcher agora envia explicitamente `--3v3` ou `--2v2` conforme o modo escolhido, garantindo que selecionar **2v2 Arcade** no launcher sobrescreva corretamente um `team_mode=3v3` salvo anteriormente em `xmvsf_config.ini`.

### Melhorado
- **UX do botão `Preparar ROM` no Launcher (`tools/xmvsf_launcher.py`):**
  - Assim que os assets (`rom_data.bin` e `gfx_4bpp.bin`) já estão extraídos em `extracted/`, o botão **Preparar ROM** fica automaticamente desativado e oculto, deixando o botão **▶ JOGAR (PLAY)** pronto para clique direto nas próximas sessões (reaparecendo automaticamente se os arquivos não existirem em `extracted/`).
- **Confiabilidade do Hold-LB / Hold-LT Tag-In em 3v3 (`src/hal/mvc2_team_system.cpp`):**
  - Se o assistente pedido ao segurar `LB`/`LT` já estiver KO, o sistema faz fallback automático para o outro reserva vivo.
  - Pulso sintético de `HP+HK` ampliado para até 4 frames (`tag_pulse_frames = 5u`) com encerramento imediato assim que a troca nativa (`sub_010250`) é confirmada.

### Corrigido
- **Travamento intermitente do Air Dash Universal, Hold-LB/LT Tag-In, Team Hyper e Roll (`src/hal/air_dash.cpp`, `src/hal/mvc2_team_system.cpp`, `src/hal/roll_system.cpp`):**
  - Corrigida a checagem indevida do byte `$D5(A6)` fora do estado de dano (`$06(A6) == 0`): no hardware CPS-2 original da Capcom (`00D764`), `$D5(A6)` guarda o subtipo de reação (`0x02`/`0x04`) e pode permanecer diferente de zero após golpes especiais até a próxima troca com `HP+HK`. Agora todos os sistemas confiam na palavra autoritativa de controle `$06(A6)`, eliminando a perda do Air Dash universal e o bloqueio do Hold-LB durante a luta.
- **Popup "GAME SPEED: NORMAL / TURBO" definitivamente eliminado em PCs novos (`src/runtime/main.cpp`):**
  - A EEPROM de fábrica da ROM Euro `961004` inicializa `0xFFFCFC` com `0x04` (Free Select) em vez de `0x03`; a verificação foi corrigida para `>= 3u` (forçando Turbo 2 = `0x02` em qualquer EEPROM recém-criada).
- **Higiene do repositório (`.gitignore`):**
  - Removidos documentos de análise/plano locais do rastreamento no GitHub e protegidos no `.gitignore`.

---

## [v0.2.0-alpha.5] — 2026-12-17

### Adicionado
- **Mapeamento interativo de Teclado (P1 e P2) no Menu de Pausa (`input_manager.hpp/.cpp`, `overlay_menu.hpp/.cpp`, `main.cpp`):**
  - Remapeamento completo de todas as 14 ações por jogador (**Cima, Baixo, Esq, Dir, LP, MP, HP, LK, MK, HK, 3P/A1, 3K/A2, Start, Coin**) direto no menu **Controles**, com captura de qualquer tecla e salvamento automático em `extracted/xmvsf_config.ini` (`p1_key_*` / `p2_key_*`).
  - Seletor separado em 2 linhas (**`JOGADOR: < PLAYER 1 / 2 >`** e **`DISPOSITIVO: < GAMEPAD / TECLADO >`**) com detecção automática por jogador (ex.: P1 no controle arcade + P2 sem controle USB já abre P2 direto em `< TECLADO >`).
  - Proteção anti-colisão entre P1 e P2: vincular uma tecla desvincula automaticamente do outro jogador, e o P1 tem prioridade no `poll()` caso um `.ini` antigo tenha teclas repetidas.

### Melhorado
- **Modo Widescreen `416×224` (estilo CPS2Turbo) sem bordas nem barras pretas (`ppu_renderer.cpp`, `mvc2_team_system.cpp`, `main.cpp`, `overlay_menu.cpp`):**
  - Resolução padrão do modo **Widescreen** ajustada para **`416×224`** (`< 416X224 WIDE >`, com `--ws-width <416|480|512>` disponível via CLI).
  - **Scroll 1 (`8×8`)** recortado para a janela central de `384 px` em Widescreen, eliminando as sobras laterais de `"X-MEN VS STREET FIGHTER"`.
  - Extensão limpa da borda de cenário (`Scroll 2/3`) nos cantos extremos das fases, removendo a faixa preta lateral de `16 px`.
  - Retratos dos assistentes 3v3 (caixas 2 e 3) e a **3ª barra de life** agora ficam rente às bordas externas seguindo a mesma diagonal da 1ª foto em `416×224` e `384×224`.
- **Calibração da troca manual em `LB` / `LT` (`mvc2_team_system.hpp/.cpp`):**
  - Tempo de segurar `LB` ou `LT` para troca direta recalibrado de `12` frames (`0.20s`) para **`36` frames (`~0.60s`)**, evitando trocas acidentais ao dar Dash (`LB`) ou Super Pulo (`LT`) sem deixar a troca intencional lenta.

### Corrigido
- **Popup "Free Select" eliminado em PCs novos (`main.cpp`):**
  - Além de `0xFFFCFC = 2` (Turbo 2), o runtime agora também garante **`0xFFFCFF = 0` (Control Manual)** em EEPROMs zeradas, evitando que a tela de seleção de modo/velocidade apareça na primeira execução em um PC novo.
- **Retrato nativo nos Especiais Solo (`mvc2_team_system.cpp`):**
  - Limpeza garantida de `team_hyper_flash_timer` e `team_hyper_participants` ao encerrar o Especial Triplo, garantindo que especiais individuais (como o do Zangief e demais personagens) nunca exibam o banner dividido de 3 painéis e mostrem 100% o retrato nativo da Capcom.

---

## [v0.2.0-alpha.4] — 2026-12-16

### Adicionado
- **Atalho nativo de Tech Hit (Ukemi) nos botões de rolagem `LP + MP` (`roll_system.cpp`):**
  - Integração cirúrgica com o motor original da Capcom (`$134(A6) = 0xFF`, idêntico à instrução `013898: ST $134(A6)`): apertar ou segurar **`LP + MP`** (sem `HP`) durante qualquer queda recuperável, arremesso (`$06 == 0x0008`, ROM `0133AA`) ou `Super Freeze` arma o **Ground Tech Roll nativo da Capcom** (`Action 0x22` / `sub_012CAA`) ao tocar o chão — com zero conflito e zero bytes extras no GGPO Rollback.
- **Fallback automático `SDL_Renderer` (Direct3D 9/11 / Software) para GPUs antigas (`video_gl.cpp` / `video_gl.hpp`):**
  - Adicionado 4º nível automático na cascata de vídeo (`OpenGL 3.3 Core` → `3.1` → `3.0` → **`SDL_Renderer` Direct3D / Software**), permitindo rodar o jogo a 60 FPS em PCs antigos como **Intel HD Graphics 2000** no Windows 10/11 mesmo sem o driver OpenGL ICD da Intel instalado.
  - Suporte completo no modo `SDL_Renderer` a fullscreen, aspect ratio (`Native / 4:3 / Stretch`), filtro (`Nearest / Bilinear`), scanlines e menu de pausa, além da variável opcional `XMVSF_VIDEO_BACKEND=sdl` para teste.

### Corrigido
- **Validação real da versão OpenGL na cascata de contexto (`video_gl.cpp`):**
  - `parse_gl_version_string()` agora verifica `glGetString(GL_VERSION)`, carregamento de funções e compilação dos shaders **dentro** do loop de fallback, rejeitando corretamente contextos legados como `1.1.0 | GDI Generic` no Windows (que antes falhavam em `glGenVertexArrays`) e avançando automaticamente para `3.1` / `3.0` / `SDL_Renderer`.

---

## [v0.2.0-alpha.3] — 2026-12-16

### Melhorado
- **Acesso mais rápido ao Menu de Pausa (`overlay_menu.hpp`):**
  - Tempo de **Hold START** reduzido de `3.0s` (`180` frames) para **`2.0s` (`120` frames)**, com barra de progresso aparecendo a partir de `~0.33s`.
- **Balanceamento de dano do Especial Triplo (`mvc2_team_system.cpp`):**
  - Escalonamento recalibrado para **`0.60x`** (`40%` de refund com divisão inteira sem zerar ticks multi-hit de `1..2 HP`), entregando dano consistente de **~4 blocos cinzas da barra de life (~64 HP)** em um Triplo de perto.
- **Responsividade do Roll KOF (`roll_system.cpp` / `roll_system.hpp`):**
  - Janela de simultaneidade de `LP+MP` ampliada para **`6` frames (~83 ms)** para controle/arcade stick.
  - Agora aceita todos os estados terrestres de movimentação (**Idle `0x00`, Walk `0x02`, Agachando `0x0A`, Agachado `0x0C`, Levantando `0x0E`, Corrida/Dash `0x14`, Backdash `0x16`**), cancelamento limpo de startup por desfasamento e permanece ativo durante Hyper Combos (Guard Cancel Roll).

### Corrigido
- **Air Dash Universal restrito a 3P / LB (`air_dash.cpp`):**
  - Removido o disparo acidental por *double-tap* direcional no ar (`f,f` / `b,b`); o Air Dash agora dispara **estritamente** com **3 Socos (`LP+MP+HP`)** ou **`LB`**.
- **Combo Breaker bloqueado em Supers e Agarrões (`combo_breaker.cpp`):**
  - Impede acionar Combo Breaker durante **Hyper/Super Combos** do oponente (`$259 != 0` / `$257 != 0` no Point ou Partner) ou enquanto o defensor estiver preso em **Agarrão / Command Grab** (`Control == 0x0004` ou `0x0008`, como Final Atomic Buster e Spinning Piledriver do Zangief).
- **Persistência do trio 3v3 entre fases do Modo Arcade (`mvc2_team_system.cpp`):**
  - Corrigido bug onde promover/trocar para o 3º lutador escolhido (ex.: `{Ryu, Wolverine, Cyclops}`) fazia a fase seguinte sortear um 3º personagem aleatório — agora o trio original escolhido pelo jogador é preservado em todas as fases do Arcade.
- **Especial Triplo do Gambit (`Royal Flush`) sem loop nem teleporte (`mvc2_team_system.hpp` / `.cpp`):**
  - Aumentado `kTeamHyperPointMaxFrames` para **`210` frames (~3.5s)** para que o Royal Flush completo do Gambit (rajada + mortal fora da tela + chuva de cartas + aterrissagem) finalize 100% nativamente, restaurando `Bank 0x00` Standing Idle caso algum Hyper realmente atinja o teto de segurança.
- **Abertura / Attract Mode 100% imune aos botões (`roll_system.cpp`, `combo_breaker.cpp`, `air_dash.cpp`, `parry_system.cpp`):**
  - Todos os 4 sistemas de combate agora exigem **`kAddrInGame (0xFF5100) == 1`**, impedindo que apertar esquiva ou outros comandos durante a intro afete os personagens da demonstração.

---

## [v0.2.0-alpha.2] — 2026-12-15

### Adicionado
- **Compatibilidade ampliada de GPU — Cascata OpenGL 3.3 Core → 3.1 → 3.0 (`video_gl.cpp`):**
  - Detecção automática de contexto OpenGL com fallback progressivo (`OpenGL 3.3 Core` / `#version 330 core` → `OpenGL 3.1` / `#version 140` → `OpenGL 3.0` / `#version 130`), permitindo rodar o jogo em vídeos onboard básicos (Intel HD 2000/3000, GPUs antigas e VMs) mantendo 100% dos filtros (Nearest, Bilinear, Sharp Bilinear, Scanlines, CRT Cabinet).
- **Regra de Release & Changelog por Build no Spec Kit (Artigo VIII):**
  - Adicionado Artigo VIII na Constituição (`.specify/memory/constitution.md`) e em `AGENTS.md`, além da extração automática da seção correspondente de `CHANGELOG.md` para o corpo de cada **GitHub Release** no workflow `.github/workflows/release.yml`.

### Melhorado
- **Tipografia Arcade XMVSF (Spec 022) no Training Mode (`training_mode.cpp`):**
  - Substituída a caixa simples 5×7 pelo texto estilizado oficial (`TRAIN: FULL`, `TRAINING` e `DMG:XX HIT:XX`) na base central da tela.
- **Launcher Clean-Room (`xmvsf_launcher.py`):**
  - Janela agora abre **centralizada na tela** (`_center_window`) com largura **`880x600`** (`minsize 840x540`) para exibir o switch **Combo Breaker** inteiro sem cortes.

### Corrigido
- **Combo Breaker — Animação nativa 3P Advancing Guard (`Bank 0x0E`):**
  - Travado `Hitstop = 2` durante os 20 frames do defensor para impedir o M68k de sobrescrever o sprite com Idle/Queda, tocando a animação nativa `Bank 0x0E` (`D1=0x00` chão / `D1=0x04` ar) com as durações reais da ROM.
- **Combo Breaker — Queda aérea natural e controle total pós-breaker:**
  - Restaurada a animação nativa de queda livre (`Bank 0x02 / D1 = 0x12`, `SubState = 2`) e reset completo das flags de recuperação aérea da Capcom (`$102 = 0x11`, `$142 = 0`, `$131 = 0`, `$100 = 0`, `$130 = 0`, `$AA = 1`, `ActionState = 0x1C`) + limpeza de `swallow_mp_mk`, liberando os **6 botões** (incluindo MK), especiais aéreos (Tornado Claw), Air Dash e direcional Esquerda/Direita no ar.
- **Bloqueio de mecânicas durante Intro / `"READY... FIGHT!"`:**
  - `RollSystem`, `ComboBreakerSystem` e `AirDashSystem` agora exigem `kAddrRoundState (0xFF5000) == 0x08`, impedindo acionar esquiva (`LP+MP`) antes da luta começar.
- **Abertura e Tela de Título 100% limpas:**
  - Barras de life 3v3 (`mvc2_team_system.cpp`) e indicador `TRAIN: FULL` (`training_mode.cpp`) agora exigem `kAddrInGame (0xFF5100) == 1` e ambos os Point fighters ativos, permanecendo ocultos durante toda a abertura e tela de título.

---

## [v0.2.0-alpha.1] — 2026-12-14

### Adicionado
- **Sistema de Combo Breaker (Spec 021 — `ComboBreakerSystem`):**
  - Acionado com **`MP + MK`** (`Y + B` / `K + I`) durante *hitstun* ou *juggle* aéreo ao custo de **1 barra de Super** (`+0x214`, sincronizada entre Point e Partner).
  - Usa a **pose nativa de defesa + animação real de Advancing Guard (`Bank 0x0E`)** e o **sprite nativo do anel verde-ciano da Capcom (`sub_06B7F2`)** em OBJ RAM.
  - Aplica dano balanceado (`7 HP`, sincronizado com o HUD) quando o atacante não está defendendo e executa um **pushback horizontal estilo Advancing Guard 3P** simétrico nos dois lados da tela (mantendo o controle e a gravidade nativa do oponente sem travar no ar).
  - Callout animado **`"COMBO BREAK!"`** na lateral dos hits, opção no Menu de Pausa (`COMBO BREAKER: ON / OFF`), CLI (`--combo-breaker on|off`), Launcher e integração completa no **GGPO Rollback (`FullMachineState` + CRC-32)**.
- **Padrão Oficial de Tipografia Arcade XMVSF (Spec 022 — `arcade_text.hpp`):**
  - Novo renderizador compartilhado (`draw_xmvsf_arcade_text` + `draw_xmvsf_speed_bars`) em fonte 7×9 bold itálica com contorno preto grosso, sombra 3D, gradientes metálicos `GoldFire` / `ElectricCyan` e brilho especular animado — registrado na Constituição do Projeto (Artigo VII) e em `AGENTS.md`.
- **`TURBO 2` como velocidade padrão da placa CPS-2 (`0x00FFFCFC = 2`):** pula automaticamente a janela `"GAME SPEED: NORMAL / TURBO"` na tela de seleção de personagens em instalações novas (mantendo respeito a alterações manuais via Test Switch `F2`).

### Melhorado
- **SF3: 3rd Strike Parry totalmente reformulado:**
  - Substituída a pose genérica de defesa pelo **sprite de braço estendido do Soco Fraco (`LP`)** da tabela universal CPS-2 (`Bank 0x10` em pé, `0x14` agachado, `0x18` no ar) durante os 12 frames do Parry Freeze.
  - Substituído o anel de software pelo **sprite nativo da Capcom (`sub_06B7F2`)** + callout estilizado **`"PARRY!"`** / **`"AIR PARRY!"`** / **`"LOW PARRY!"`** / **`"2X/3X PARRY!"`** (Spec 022).
  - Janelas mais técnicas e autênticas: **Classic `5f` chão / `4f` ar** e **Easy `10f` chão / `8f` ar** (atualizado nos 6 idiomas do Menu de Pausa), com decaimento real por frame e **anti-mash durante o Parry Freeze**.
- **Tela de Seleção 3v3 redesenhada:**
  - Cabeçalho **`3V3 TEAM SELECT`** na nova tipografia arcade (Spec 022).
  - Cards dos 3 personagens elevados para o topo (`y = 2..23`) com o **design angular de raio azul-elétrico da Capcom** (idêntico ao HUD de batalha), números `1 / 2 / 3 / ?` e status `PICK 3RD! / 3V3 READY!` no padrão Spec 022.
- **Air Dash Universal (`AirDashSystem`):**
  - Deslocamento horizontal aplicado diretamente em `PosX` (`11 px/f` frente / `10 px/f` trás) para contornar o clamp de `VelX` do pulo/Super Jump nativo do M68k, com diagonais calibradas no padrão Storm/Magneto (`8 px/f` X + `7.0 px/f` Y) e teto seguro no topo da tela.
  - Restrito estritamente a **3 Socos (`LP+MP+HP`)** ou **`LB`** (removendo disparos acidentais por 2 socos).
- **Launcher (`xmvsf_launcher.py`):** removida a opção legada `"2-Way (F/B)"` do seletor de Air Dash (mantendo `Off (Arcade)` e `8-Way MvC2`).

### Corrigido
- **Roll KOF invencível a projéteis (`sub_010FB4`):** zeradas as 4 hurtboxes nativas (`$74..$7B`) durante os *i-frames* (`1..19`) do rolamento para que Hadouken, Yoga Fire, Optic Blast e demais projéteis atravessem o personagem limpo.
- **Parry em projéteis/beams multi-hit:** não congela mais o corpo do atirador quando `$85 == 0`, corrigindo o loop infinito de Parries no **Messatsu-Gou Hadou** do Akuma (`qcb + 3P`).
- **Zangief no Team Hyper (Triplo):** corrigido o loop infinito do Spinning Lariat (`L_03C8E6` quando `$259 == 0x0C`) usando `$259 = 0x08` e limpeza completa de `$06/$08/$0A/$A2`.
- **Paletas do cenário após Team Hyper (Triplo):** backup da CRAM original do estágio (`0x914300`/`0x914360`) agora capturado uma única vez no início calmo do round, evitando que refletores/elementos do cenário fiquem branco-azulados após Triplos em meio a Super Flash.

---

## [v0.1.0-alpha.6] — 2026-12-13

### Melhorado
- **Air Dash Universal — Distância e Duração no padrão Magneto/Storm:** calibrado para `16 frames` × `10,5 px/f` (`~168 px` p/ frente), `14 frames` × `9,5 px/f` (`~133 px` p/ trás) e `16 frames` nas diagonais (`8,5 px/f` X / `7,0 px/f` Y), mantendo o cancelamento por ataque a partir do frame 2.
- **Air Dash Universal — Flashes Brancos Estilo Capcom:** substituídas as antigas barras ciano/douradas por **2 flashes horizontais afilados com núcleo branco puro e halo azul-gelo** (inspirados na corrida do Wolverine), exibidos apenas em dashes horizontais (frente/trás, sem poluição nas diagonais) e perfeitamente alinhados às costas do personagem em ambos os sentidos (subtraindo `origin_x = 64` e `origin_y = 16` do viewport CPS-2).

### Corrigido
- **Animação do Roll KOF (`abaixa > rola > levanta`):** estendido o Tech Roll nativo (`Bank 0x24`) até o frame 26 (`kRollAnimEnd = 26`), removendo o agachamento duplo extra que ocorria nos últimos 4 frames antes de voltar ao Idle em pé.

---

## [v0.1.0-alpha.5] — 2026-12-12

### Adicionado
- **Sistema de Rolamento / Esquiva estilo KOF (Spec 020 — `RollSystem`):**
  - Comando **`LP + MP` (sem `HP`)** no chão com engolimento total dos botões (zero socos aleatórios e sem interferir no `LB`/`3P` de Dash/Air Dash).
  - **Forward Roll** (neutro ou frente + `LP+MP`) atravessando o oponente via bypass nativo de pushbox (`+0x0105` em `sub_0104D0`) com acompanhamento suave de câmera e troca automática de direção (*facing*) ao cruzar.
  - **Back Roll** (trás + `LP+MP`) recuando rapidamente com a sequência nativa de rolamento para trás (`Bank 0x24, D1=0x02`).
  - **Animação autêntica em 2 estágios** para todos os 18 lutadores jogáveis (tabela ROM `0x0008A918`): preparação de agachamento (`Bank 0x0A`) → tech roll nativo (`Bank 0x24, D1=0x04 / 0x02`) → retorno limpo ao Idle (`sub_01291E`).
  - **Guard Cancel Roll (`KOF+Guard`, ligado por padrão):** durante a defesa de qualquer golpe normal, especial ou Hyper Combo, gasta **1 barra de Super** (`+0x214`), cancela *blockstun*/*hitstop* e rola invencível atravessando o oponente.
  - Integração completa no **Menu de Pausa (`ESQUIVA ROLL`: `Off / Classic / KOF+Guard`)**, `xmvsf_config.ini` (`roll_mode=`), CLI (`--roll off|classic|kof`), **Launcher (`xmvsf_launcher.py`)** e **GGPO Rollback (`FullMachineState` + CRC-32)**.
  - Documentação das descobertas de animação e pushbox da ROM Euro `961004` em `docs/DESCOBERTAS_RUNTIME_961004.md` e plano em `PLANO_020_ESQUIVA_ROLL_KOF.md`.

### Corrigido
- **Empacotamento Windows Portable (`Failed loading SDL3 library.`):** `packaging/build_windows_portable.ps1` agora resolve e empacota recursivamente **todas as DLLs transitivas do MinGW64** (via `objdump -p`) para `xmvsf_*.exe`, `SDL2.dll` e `SDL3.dll`, e executa um teste real de `LoadLibraryW` com MSYS2 removido do `PATH` no próprio CI; `tools/xmvsf_launcher.py` também injeta a pasta dos binários no `PATH` ao lançar o jogo.
- **Dash Aéreo após Especial Triplo do P2:** corrigido decay de hitstun do Team Hyper em `mvc2_team_system.cpp` que gravava `$D5` mesmo fora de hitstun (ex.: *chip damage* na defesa), o que travava o `AirDashSystem` até o fim do round.
- **Capa da Storm durante o Roll:** zerado o flag `$66` (`0x0100 -> 0x0000`) durante a rolagem e restaurado no retorno ao Idle, eliminando a capa destacada flutuando acima do corpo sem disparar efeitos indevidos de vento.

---

## [v0.1.0-alpha.4] — 2026-12-10

### Adicionado
- **Opção de placa Free Play (RF-06):** `0xFF5460=1` por frame no menu, CLI (`--free-play`), INI e Launcher.
- **Modo Widescreen `512×224` (BUG-07 / RF-04):** `--ws-width 480|512` + testes de largura do renderer.
- **Documentação consolidada da ROM Euro `961004`** (`docs/DESCOBERTAS_RUNTIME_961004.md`) e suíte `xmvsf_verify_addresses_tests`.

### Corrigido
- **Empacotamento Windows:** inclusão inicial de `SDL3.dll` (MSYS2 `sdl2-compat`) e script `build_windows_portable.ps1` 100% ASCII.
- **BUG-02 / BUG-06 / BUG-08:** tabela de câmera por estágio (`0x002182`), checagem de IRQ após `DIVU`/`DIVS` no código recompilado e padronização do rótulo para **Euro `961004`**.

---

## [v0.1.0-alpha.3] — 2026-12-09

### Corrigido
- **Builds portáteis Clean-Room (Linux AppImage / Windows `.exe`):** unificação dos loops de execução em `src/runtime/main.cpp` para usar o `HybridRunner` completo também com `-DXMVSF_ENABLE_RECOMP=OFF`, ativando 100% das features Hyper Reborn (3v3 MvC2, HUD nativo, Cut-In Triplo, Dash Aéreo Universal, Parry, Secret Roster, Menu de Pausa e Modo Treino) nos pacotes portáteis.

---

## [v0.1.0-alpha.2] — 2026-12-09

### Adicionado
- **Documentação bilíngue:** `README.md` (Português principal) e `README.en.md` (Inglês).
- **CI/CD Windows MinGW64:** correção de localização do MSYS2 (`msys2-location`) e fallback `find_package(SDL2 CONFIG)`.

---

## [v0.1.0-alpha.1] — 2026-12-09

### Adicionado
- **Primeira release Alpha pública** do *X-Men vs. Street Fighter: Hyper Reborn*:
  - Port nativo C++20 Clean-Room + Recompilador Estático M68k (3.657 funções nativas) + Áudio Z80/QSound + GGPO Rollback 100% bit-exact.
  - Modo **3v3 MvC2** completo (HUD nativo 3 barras, Assists `LK+MK`/`MK+HK`, Team Hyper Combo `LB+LT` com Cut-In Triplo 3-em-1, 3 retratos no Character Select).
  - **Dash Aéreo Universal** (2-Way / 8-Way MvC2), **SF3 Parry**, **Secret Roster** (Zero Chun-Li & Shadow), **Modo Treino Pro**, **Menu de Pausa** em 6 idiomas e **Launcher GUI CustomTkinter** com builds portáteis Linux `.AppImage` e Windows `.zip`.
