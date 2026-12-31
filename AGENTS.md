# AGENTS.md — Regras do Projeto XMVSF Native PC Port

Este repositório segue **Spec-Driven Development (Spec Kit)** com especificações em `.specify/` e `specs/`.
Leia `.specify/memory/constitution.md` antes de projetar ou implementar qualquer mudança arquitetural.

---

## 1. Regra Obrigatória de Commit Git (Auto-Commit em Toda Mudança)

**SEMPRE que houver qualquer alteração nos arquivos do projeto** (código-fonte, headers, CMake, testes, especificações, templates ou regras), você **DEVE**:

1. **Compilar com 0 warnings:**
   ```bash
   cmake --build build
   ```
2. **Validar a suíte de testes:**
   ```bash
   ctest --test-dir build --output-on-failure
   ```
   *(Se a alteração tocar CPU M68k, HAL, PPU, Áudio, Rollback, `SecretRoster` ou `ParrySystem`, execute também `./build/xmvsf_rollback_bench --assets extracted` para comprovar determinismo 100% bit-exact.)*
3. **Auditar `git status --short`** antes do `git add`, garantindo que **nenhum** arquivo proprietário ou temporário (`xvs.*`, `xvse.*`, `xmvsf.key`, `extracted/`, `recomp_out/`, `build/`, `*.bin`, `*.ppm`, `*.png`, `*.wav`) esteja rastreado.
4. **Fazer um commit Git atômico imediatamente ao concluir cada modificação**, sem acumular múltiplas alterações distintas no working tree (facilitando retorno rápido de regressão via `git revert` / `git bisect`), usando mensagem clara no padrão **Conventional Commits** (`feat:`, `fix:`, `refactor:`, `test:`, `docs:`, `chore:`).
5. **Nunca** fazer `git push` ou operações destrutivas (`reset --hard`, `push --force`) sem pedido explícito do usuário.

---

## 2. Invariantes de Engenharia do Projeto

- **Desacoplamento Legal (Clean-Room):** Nunca embutir nem commitar ROMs proprietárias da Capcom, chaves `.key`, assets extraídos (`extracted/`) ou código C++ gerado da ROM (`recomp_out/`).
- **Qualidade C++20:** Padrão `C++20`, build limpo com **0 warnings** sob `-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion`.
- **Determinismo GGPO Rollback:** Todo estado mutável que afete simulação, vídeo de gameplay ou áudio determinístico deve constar em `FullMachineState` (`include/xmvsf/net/rollback.hpp`) e entrar no CRC-32 de `compute_full_state_crc32()`. Rollback de 8 frames deve permanecer abaixo do orçamento de 1 frame (`16.77 ms` @ `59.64 Hz`).
- **Precisão de Hardware CPS-2:** Nunca chutar endereços de RAM/VRAM/CRAM do M68k — sempre validar via código recompilado (`recomp_out/`), `xmvsf_diff` ou testes unitários.
- **Fluxo Spec Kit:** Para novas features relevantes, criar/atualizar a spec em `specs/NNN-<feature>/spec.md` seguindo os templates em `.specify/templates/` antes (ou junto) da implementação.
- **Tipografia Arcade XMVSF (Spec 022):** Todo texto de destaque ou callout em tela (`PARRY!`, `COMBO BREAK!`, `3V3 TEAM SELECT`, `TRAIN: FULL` e futuras features) deve usar `xmvsf::hal::draw_xmvsf_arcade_text(...)` e `draw_xmvsf_speed_bars(...)` de `include/xmvsf/hal/arcade_text.hpp` (ver `specs/022-xmvsf-arcade-typography/spec.md`).
- **Releases & Changelog por Build (Artigo VIII):** Toda nova tag/release (`vX.Y.Z-...`) deve atualizar `VERSION`, `CHANGELOG.md` (seção `## [vX.Y.Z-...]`), `README.md`, `README.en.md` e `tools/xmvsf_launcher.py`, garantindo que a **GitHub Release** publique o changelog detalhado daquela build (extraído automaticamente pelo `.github/workflows/release.yml`).
- **Documentação Local na Raiz (Artigo IX):** Sempre que o usuário pedir para criar uma documentação, checklist ou roadmap local na raiz do projeto, mantê-lo **sempre fora do Git usando `.git/info/exclude`** (nunca fazer `git add` e nunca alterar `.gitignore`).
