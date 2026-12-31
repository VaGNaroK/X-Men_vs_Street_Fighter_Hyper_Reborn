# Spec 028 — Polimento Visual & 3v3 / Arcade

## 1. Objetivo
Entregar o pacote de polimento visual e qualidade de vida da Seção 4 do Roadmap:
1. **Limpeza da tela `STAGE 02` na Campanha 3v3:** expandir a máscara de supressão `0xFDu` no `PpuRenderer` (`pal <= 23u`) para eliminar qualquer retrato/miniatura residual do mapa da tela anterior atrás dos 6 lutadores, preservando 100% intactos o logo `VS` (`pal 24..25`) e o texto `PRESS START` / HUD (`pal 26..31`).
2. **Revisão fina das paletas `NOIR`:** elevar a luminosidade/contraste nos 9 personagens restantes (**Gambit, Magneto, Ryu, Ken, Dhalsim, Zangief, M. Bison, Akuma, Cammy** + Zero Chun-Li) para a faixa carvão nítida (`0.52–0.64`) já aprovada em Storm, Juggernaut, Charlie e Sabretooth.
3. **Escolha rápida de ordem do time na tela VS / Revanche (estilo MvC2):** segurar `LB` (`Assist 1` / `LK`) na tela VS 3v3 promove o 2º membro para Point; segurar `LT` (`Assist 2` / `MK`) promove o 3º membro para Point, com indicador `1ST` e dica `LB/LT:ORDER` em Tipografia Arcade (Spec 022) e aplicação determinística no `Mvc2TeamSystem::Snapshot`.

## 2. Critérios de Aceitação
- Build C++20 com **0 warnings**, `ctest` **3/3 PASS** (`test_visual_polish_and_3v3_quick_order`) e `xmvsf_rollback_bench` **100.00% bit-exact** (`< 16.77 ms`).
