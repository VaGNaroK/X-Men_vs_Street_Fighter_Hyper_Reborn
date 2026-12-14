# Spec 022 — Padrão Oficial de Tipografia Arcade XMVSF (`arcade_text.hpp`)

> **Status:** Aprovada e Obrigatória para todas as features de gameplay, seleção e callouts.  
> **Componente:** `include/xmvsf/hal/arcade_text.hpp`

---

## 1. Objetivo

Padronizar todos os textos e callouts desenhados em overlay pela engine **X-Men vs. Street Fighter: Hyper Reborn** (`PARRY!`, `COMBO BREAK!`, `3V3 TEAM SELECT`, e quaisquer futuras mecânicas) com uma identidade visual **autêntica de arcade Capcom CPS-2**, substituindo caixas retangulares simples de fonte 5×7.

---

## 2. Especificação Visual Obrigatória

Sempre que uma feature exibir texto de destaque em tela (callouts de combate, banners de seleção de personagens, avisos de estado de batalha), ela **DEVE** usar `xmvsf::hal::draw_xmvsf_arcade_text(...)` e `xmvsf::hal::draw_xmvsf_speed_bars(...)` definidos em `include/xmvsf/hal/arcade_text.hpp`:

1. **Fonte & Geometria:**
   - Fonte bitmap bold **7×9** completa (`A-Z`, `0-9`, `!`, `-`, `+`, `/`, `:`).
   - **Inclinação itálica dinâmica** (slant para a direita de cima para baixo).
   - **Escalas:**
     - `scale = 2` (14×18 px por caractere) para **callouts laterais de combate** (`PARRY!`, `AIR PARRY!`, `LOW PARRY!`, `2X PARRY!`, `COMBO BREAK!`), posicionados na zona de hits (`y = 66`, esquerda para P1 / direita para P2).
     - `scale = 1` (7×9 px por caractere) para **cabeçalhos compactos de tela** (`3V3 TEAM SELECT` no topo central da tela de seleção).
2. **Contraste & Profundidade:**
   - **Sombra projetada 3D** diagonal (`+3,+3` em `scale=2` ou `+2,+2` em `scale=1`, azul-marinho escuro `RGBA(6,10,26,200)`).
   - **Contorno preto grosso** (`1 px` ao redor de cada texel escalado, `RGBA(8,8,16,alpha)`).
   - **Sem caixas retangulares sólidas** atrás do texto — usar apenas `draw_xmvsf_speed_bars(...)` (linhas de velocidade angulares com taper suave).
3. **Paletas Metálicas CPS-2:**
   - `ArcadeTextPalette::GoldFire`: brilho branco-amarelo no topo → ouro → laranja-fogo → vermelho-rubi na base (usado em `COMBO`, `AIR`, `LOW`, `2X/3X`, `TEAM SELECT`).
   - `ArcadeTextPalette::ElectricCyan`: branco puro no topo → ciano-elétrico → azul-arcade → azul-real na base (usado em `BREAK!`, `PARRY!`, `3V3`).
4. **Animação para Callouts de Combate (`age >= 0`):**
   - **Slide-in** rápido (6 frames) vindo da borda lateral do jogador.
   - **Impact flash** branco nos primeiros 4 frames (`age < 4`).
   - **Brilho especular diagonal (sheen)** varrendo as letras durante a exibição.
   - **Fade-out** suave nos últimos 12–14 frames.
   - Para cabeçalhos estáticos (`3V3 TEAM SELECT`), usar `age = -1` (sem flash/sheen contínuo).

---

## 3. Onde Não Aplicar

- Menus de pausa/configuração densos (`OverlayMenu`), tabelas de Frame Data / Debug (`TrainingOverlay`, `ObjInspector`) continuam usando fonte compacta de alta densidade para legibilidade tabular.
