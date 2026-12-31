# Spec 029 — Launcher & Qualidade de Release (Rumo à `v0.3.0-beta.1`)

## 1. Objetivo
Concluir a Seção 5 do Roadmap com 3 recursos de acabamento e usabilidade no `tools/xmvsf_launcher.py` (100% Python stdlib, sem dependências externas, 100% Clean-Room):
1. **Verificação Automática de Nova Versão:** consulta em background a API de Releases do GitHub (`check_latest_github_release`, suportando pre-releases `alpha`/`beta`/`rc`) e exibe botão dourado **`Nova: vX.Y.Z`** para abrir a página de download quando existir build mais nova. Também disponível via `--check-update`.
2. **Backup & Restauração Clean-Room (`.zip`):** exporta e restaura apenas arquivos de usuário na whitelist (`xmvsf_config.ini`, `xmvsf_custom_palettes.ini`, `xmvsf_patches.ini`, `xmvsf_identity.ini`, `xmvsf_blocked.ini`), garantindo que ROMs, chaves `.key` e assets extraídos **nunca** sejam incluídos.
3. **Ícone Oficial & Atalho no Menu do Sistema:** gera o ícone oficial 64×64 PNG em Python puro (`zlib` + `struct`) e instala o atalho no menu de aplicativos (`.desktop` no Linux em `~/.local/share/applications/` e `.lnk` no Menu Iniciar do Windows), via botão **`Atalho`** no Launcher ou CLI `--install-shortcut`.

## 2. Critérios de Aceitação
- `ctest --test-dir build --output-on-failure` **3/3 PASS** (incluindo `test_update_check_backup_restore_and_shortcut`).
- Zero arquivos proprietários ou locais no `git status --short`.
