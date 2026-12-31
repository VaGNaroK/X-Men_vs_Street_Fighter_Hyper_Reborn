# Constituição do Projeto — XMVSF Native PC Port (CPS-2)

> Documento normativo máximo do Spec Kit. Todas as especificações (`specs/`), planos técnicos, implementações e revisões deste repositório devem obedecer a estes artigos.

---

## Artigo I — Engenharia Clean-Room e Desacoplamento Legal
1. O repositório contém **exclusivamente** código-fonte original da engine, HAL, decodificadores/descriptografadores, recompilador estático M68k→C++20, emulador Z80/QSound, netcode, testes e especificações.
2. **É estritamente proibido commitar** ROMs da Capcom (`xvs.*`, `xvse.*`, `*.zip`), chaves (`*.key`), assets extraídos (`extracted/`), código derivado de ROM (`recomp_out/`), binários de build (`build/`) ou capturas de tela (`*.png`, `*.ppm`, `*.wav`).
3. O usuário fornece seus próprios arquivos legais da revisão alvo (*X-Men vs. Street Fighter* Euro 961004 `xmvsf`) localmente, extraídos em tempo de setup via `xmvsf_extract`.

## Artigo II — Padrão de Qualidade C++20 (Zero-Warning Gate)
1. Todo código deve compilar em **C++20** via CMake + Ninja com **0 warnings** sob `cmake/CompilerWarnings.cmake` (`-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion`).
2. Toda nova feature ou correção de bug relevante deve adicionar ou atualizar testes unitários em `tests/test_core_hal.cpp` e passar `ctest --test-dir build --output-on-failure` em **100%**.

## Artigo III — Determinismo Bit-Exact e Orçamento GGPO Rollback
1. A simulação completa do frame (`MemoryBus` + `Eeprom93C46` + `HybridRunner` M68k + `AudioSystem` Z80/QSound + `SecretRoster` + `ParrySystem`) deve ser **100% determinística** dada a mesma sequência de `FrameInput`.
2. Todo novo estado mutável que influencie a simulação deve possuir um `Snapshot` POD determinístico serializado em `net::FullMachineState` e incluído no cálculo de `net::compute_full_state_crc32()`.
3. Efeitos estritamente cosméticos de saída no host (como DRC de áudio SDL, síntese de chime de Parry na saída SDL e shaders OpenGL pós-paleta) **nunca** podem alterar o estado determinístico da simulação ou da VRAM.
4. O tempo de rollback de **8 frames** com áudio Z80+QSound ativo deve permanecer estritamente abaixo de **`16.77 ms`** (`59.637405 Hz`).

## Artigo IV — Fidelidade de Hardware CPS-2 e Verificação Forense
1. Alterações na PPU (Scroll 1/2/3, Rowscroll, Level 4 Raster IRQ, OBJ linebuffer, CRAM), no barramento M68k, no Z80/QSound ou em subsistemas acoplados à Work RAM (`SecretRoster`, `ParrySystem`) devem ser baseadas em evidência verificada (`recomp_out/`, `xmvsf_diff`, `xmvsf_rollback_bench`).
2. O modo Arcade original deve permanecer 100% preservado e selecionável quando features extras (`Secret Roster`, `Secret Boost`, `SF3 Parry`) estiverem desligadas no Menu de Pausa (`extracted/xmvsf_config.ini`).

## Artigo V — Fluxo Spec-Driven Development (Spec Kit)
1. Toda nova feature de escopo médio/grande segue o ciclo:
   `Specify (specs/NNN-nome/spec.md)` → `Plan (plan.md)` → `Tasks (tasks.md)` → `Implement` → `Verify` → `Commit`.
2. Templates padronizados residem em `.specify/templates/`.

## Artigo VI — Regra Obrigatória de Commit Atômico em Toda Modificação (Retorno de Regressão)
1. **Toda modificação funcional, correção ou ajuste no projeto DEVE gerar um commit Git atômico e isolado** assim que validada — nunca acumular múltiplas mudanças não relacionadas sem commit, garantindo retorno rápido e seguro em caso de regressão (`git revert` / `git bisect`).
2. Antes de cada commit:
   - Compilar com **0 warnings** (`cmake --build build`).
   - Executar `ctest --test-dir build --output-on-failure` (e `xmvsf_rollback_bench` quando aplicável).
   - Validar `git status --short` para confirmar ausência de assets proprietários/temporários.
3. Usar mensagens no padrão **Conventional Commits** (`feat:`, `fix:`, `refactor:`, `test:`, `docs:`, `chore:`) descrevendo o *porquê* e o *escopo* da alteração, permitindo identificar e reverter qualquer regressão cirurgicamente.

## Artigo VII — Padrão Visual de Tipografia Arcade XMVSF (Spec 022)
1. Todo texto de destaque ou callout de gameplay/seleção (`PARRY!`, `COMBO BREAK!`, `3V3 TEAM SELECT`, `TRAIN: FULL` e futuras features) **DEVE** utilizar o renderizador compartilhado `xmvsf::hal::draw_xmvsf_arcade_text(...)` e `draw_xmvsf_speed_bars(...)` de `include/xmvsf/hal/arcade_text.hpp` (fonte 7×9 bold itálica, contorno preto grosso, sombra 3D e gradiente metálico `GoldFire` / `ElectricCyan`, sem caixas retangulares simples).
2. Consultar `specs/022-xmvsf-arcade-typography/spec.md` antes de adicionar qualquer novo texto em tela.

## Artigo VIII — Releases, Versionamento e Changelog por Build
1. Toda nova tag/release (`vX.Y.Z-alpha.N`, `vX.Y.Z-beta.N` ou `vX.Y.Z`) **DEVE** atualizar sincronizadamente `VERSION`, `CHANGELOG.md`, `README.md`, `README.en.md` e `tools/xmvsf_launcher.py` (`DEFAULT_VERSION`).
2. Cada build de release **DEVE** possuir sua própria seção `## [vX.Y.Z-...]` em `CHANGELOG.md` listando de forma clara tudo o que foi **Adicionado**, **Melhorado** e **Corrigido** naquela build.
3. O pipeline `.github/workflows/release.yml` extrai automaticamente a seção correspondente de `CHANGELOG.md` e a publica no corpo da **GitHub Release** de cada tag, garantindo rastreabilidade completa de mudanças para quem baixa o AppImage ou o Portable `.zip`.

## Artigo IX — Documentação Local na Raiz do Projeto (Fora do Git)
1. Sempre que o usuário solicitar a criação de um documento de acompanhamento, checklist, roadmap ou anotação local na **raiz do projeto** (ex.: `ROADMAP_MELHORIAS.md`, scripts locais, notas), esse arquivo **NUNCA** deve ser adicionado ao Git (`git add`) nem listado no `.gitignore` versionado.
2. Todo arquivo local desse tipo criado na raiz **DEVE** ser excluído exclusivamente via `.git/info/exclude`, mantendo o repositório público limpo (`git status --short` vazio) sem alterar `.gitignore`.
