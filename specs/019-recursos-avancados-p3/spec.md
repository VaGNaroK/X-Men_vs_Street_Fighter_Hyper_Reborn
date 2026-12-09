# Spec `019`: Recursos Avançados (P3)

- **Status:** `Draft`
- **Criado em:** `2026-12-09`
- **Constituição Aplicável:** `.specify/memory/constitution.md`
- **Origem:** `ANALISE_BUGS_E_MELHORIAS.md` (Fase P3 e seção 5.5)
- **Bloqueios (verificar na 961004):** RF-03 (tabela `0x1145A8`) e RF-02 (tabela `0x9006`) dependem de endereços da análise. RF-01 depende de CRCs de outras revisões, ainda não verificados. Ver `docs/VERIFICACAO_ENDERECOS_961004.md`.

---

## 1. Objetivo e Motivação
Ampliar o alcance do port: suportar outras revisões da mesma ROM, permitir trilha sonora e paletas customizadas, e habilitar 4 jogadores em modo co-op ou 2v2 Tag Team.

## 2. Requisitos Funcionais (User Stories & Critérios de Aceitação)
- **RF-01:** Como usuário de outra região, quero extrair a ROM das revisões `xmvsfur1` (USA), `xmvsfjr2` (Japão), `xmvsfar1` (Ásia) e `xmvsfh` (Hispânico).
  - **Critério de Aceitação:** `xmvsf_extract` aceita as quatro revisões. GFX, Z80 e QSound são idênticos; só mudam `03`/`04` e a `.key`. Os CRCs de cada revisão devem ser confirmados antes da implementação.
- **RF-02:** Como jogador, quero trocar a trilha sonora por arquivos `.ogg`/`.wav` externos e ter um Sound Test.
  - **Critério de Aceitação:** a tabela de músicas do driver QSound `1.16b` (`0x9006` no Z80) é lida; faixas substituídas vêm de uma pasta do usuário.
- **RF-03:** Como artista, quero paletas customizadas por personagem.
  - **Critério de Aceitação:** `palettes/<char>.txt` sobrepõe as cores de `xvs.05a` (tabela `0x1145A8`, 3×16 cores por variante), compatível com a convenção do PalMod.
- **RF-04:** Como jogador, quero jogar 2v2 Tag Team ou co-op com 4 controles.
  - **Critério de Aceitação:** o roteador lê 4 controles USB e distribui para os 2 jogadores da placa, usando `0xFF5180+0x03` na seleção e `FF4000+0x220` na luta. O slot da luta usa a regra corrigida no BUG-01 (`point_slot`), não o pick index.

## 3. Contratos de Hardware CPS-2 / Memória M68k
| Endereço / Registrador | Tipo | Descrição Verificada |
|---|---|---|
| Z80 `0x9006` (`0x700` entradas) | tabela Z80 | Tabela de músicas do driver QSound `1.16b` (temas `0x0B..0x1C`, menus `0x01..0x2B`) |
| `0x1145A8` (`xvs.05a`) | tabela ROM | Paletas por personagem (`3 × 16` cores por variante) |
| `0xFF5180` + `0x03` | `u8` | Contagem de personagens travados na seleção |
| `0xFF4000` / `0xFF4400` + `0x220` | `u8` | Pick index (**não** flag de fora de tela, ver BUG-01) |

Os CRCs de cada revisão e os endereços da tabela Z80 devem ser confirmados no Linux antes da implementação (Artigo IV).

## 4. Requisitos Não-Funcionais e Invariantes
- **Build:** 0 warnings.
- **Determinismo / Rollback:** trilha e paletas são **cosméticas** (Artigo III.3); não podem alterar a simulação nem a VRAM de forma determinística. O roteador de 4 jogadores muda a origem do input, por isso precisa do mesmo `FrameInput` nos dois peers.
- **Modo Arcade Puro (Artigo IV.2):** tudo desligado por padrão.
- **Segurança Legal:** nenhuma trilha, paleta ou revisão da Capcom vai para o Git. Só o código de leitura e a documentação.
- **Controle de Regressão:** um commit por requisito.

## 5. Fora de Escopo (Non-Goals)
- Distribuição de trilhas ou paletas da Capcom.
- 3v3 Co-op (fica para depois do 2v2).

## 6. Estratégia de Verificação
- `ctest` para leitores de tabela e para o roteador de input.
- Extração das revisões com `xmvsf_extract` (Linux, com as ROMs do usuário).
- `xmvsf_rollback_bench` no modo 2v2 com `FrameInput` de dois peers.
