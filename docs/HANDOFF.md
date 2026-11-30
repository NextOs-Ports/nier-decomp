# Continuação do NieR de Xbox 360

## Publicação para Retro Elite 2 em 30/11/2026

O R2 privado e o catálogo receberam `NieR (RT2).tar.gz`, versão 1.0.0. O executável instalado e aprovado no Aquário veio de `d097f90`. O pacote preserva o runtime, os dados e os shaders aquecidos, com o lançador de distribuição de cinco segundos. [Identidade e localização dos recibos](../evidence/publicacao-r2-20261130.md)

## Materiais do templo em 30/11/2026

O PS das duas estátuas misturava a luz difusa com o RGB fictício de uma leitura cúbica indisponível. O fallback mantém a luz difusa no material e é reversível com `NIER_TEMPLE_REFLECTION_FALLBACK=0`. Replay A/B e reprodução headless usando cópia do save no PC. [Recibo técnico](../evidence/templo-materiais-20261130.md)

## Neblina de distância em 30/11/2026

`NIER_NO_FOG=1` remove a fórmula de neblina do VS e continua filtrando as partículas de névoa conhecidas na encosta. `NIER_FOG_KEEP_VS` preserva as chaves hexadecimais listadas. PC conferido na encosta e no prólogo. [Corpus, imagens e compilação](../evidence/neblina-20261130.md)

## Missão de 1 hora em 29/11/2026, 19:38–20:42 (branch equipe/1h-maestro)

Instalado no 132: `nier` eaff63d4 + runtime/plugin sem polling + som NEON + PGO vila1h. Pelo menu, mesmas condições: 25,3/25,5/19,5 → 27,1/27,8/23,4 e 0 cortes de som. FIFO e CRI de 8 ms chegam a 29, mas cortam o som: desligados no lançador (o padrão do runtime é CRI 8/tick 4; só o lançador põe 0/1). [Números e próximos passos](../evidence/equipe1h-20261129.md)

## Missão 300 interrompida em 29/11/2026 ~19h (PC reiniciado pelo dono)

Instalado no 132: `nier` `70df7849` (equipe dos 30 FPS; o anterior está em `rollback-e30-9475fb43`). A missão 300
(reconstruir funções quentes) **não foi integrada nem medida**. Estado de cada branch:

- `equipe/r300-maestro` (esta): **receita única de build `tools/nextos/build-nier.sh`** (regra do dono: toda build sai
  dela, com conferência que falha) + reverb em blocos com as operações simples em float (memória igual byte a byte no A35, 1,30×).
- `equipe/r300-PIXEL`: lotes 1 (21 funções da thread de gravação) e 2 (4 funções), aprovados no `nierverify` com tempo
  menor no x86, mais a correção do comparador (`verify_main.cpp`: destino de chamada indireta com o ctr local). Falta o A×B no .132 feito pela receita.
- `equipe/r300-turbo`: consultas da lógica (esfera e outras), ver o fecho do TURBO em `nier-team/e30/entregas/`.

Lições medidas: reescrever VMX com as mesmas operações SIMDe da tradução ficou **mais lento** (1,08× e 2×); só rende
mudar o algoritmo. Ao retomar: `tools/nextos/build-nier.sh` com as rodadas `evidence/verify/r300-*.json` de cada
branch, um par A×B na vila a 400 MHz (`nier-team/e30/lab`) e instalar só se não piorar. Listas por thread e donos: `nier-team/e30/r300/`.

## Equipe dos 30 FPS em 29/11/2026, 14h–17h (branch equipe/integra-20261129)

O 132 está com `nier` `70df7849`, que soma a lógica declarada, a colisão compacta, o índice de materiais e o reverb em
blocos. O anterior está em `rollback-e30-9475fb43`. Na bancada a 400 MHz, a média de dois pares foi 27,3 / 26,7 / 22,1 /
27,6, contra 27,1 / 26,0 / 22,1 / 27,3, com 18 % menos quadros acima de 50 ms. O giro continua perto de 22 e a meta de 30 não foi
atingida: os quatro núcleos estão a ~83 %, e o teto é a CPU total. A régua (400 MHz pelo estado 4 do resfriamento da
GPU; o estado 6 trava o aparelho), os números e os próximos passos estão em
[equipe30-20261129](../evidence/equipe30-20261129.md). Equipe, régua e fechos de cada frente: `ports_compile/nier-team/e30/`.

## Movimento e som em 29/11/2026

O lançador liga `NIER_DT_SMOOTH=1` (passo do jogo suavizado em `port/src/timing_probe.cpp`, soma igual ao tempo real), `NIER_SHADOW_RATE=1` (sombra em todo quadro) e carrega `libnier-audio.so` por `LD_PRELOAD` com `NIER_AUDIO_GAIN=2` (`tools/nextos/audio_gain.c`: estéreo em float, dobro do volume, limitador). A biblioteca é compilada à parte com o GCC do toolchain do NextOS (`-O3 -mcpu=cortex-a35 -shared -fPIC`) e fica ao lado do executável; sem ela o jogo abre com o volume antigo. A política de threads escolhe a lógica pela thread de jogo mais pesada e estável; mixagem e desenho se declaram e ficam fora da disputa. Falta medir som e movimento fora da vila: na partida do dono, com a versão anterior, havia de 34 a 51 buracos de som em 25 s numa área a 19 quadros/s. [Medições](../evidence/movimento-som-20261129.md)

## FPS da vila em 29/11/2026

Registradores do guest em variáveis locais, PGO e cortes no renderizador levaram a caminhada na vila de 17,6 para cerca de 25 FPS pelo menu. O giro de câmera está perto de 20. A geração exige `tools/recomp/funclet_r12.py` depois do ReXGlue, e o CMake já chama. Na build, use `-DNIER_PGO=use` e `-DNIER_PGO_PROFILE` com um nome novo a cada perfil, porque trocar o perfil sob o mesmo nome mistura objetos e quebra a ligação. Os próximos alvos medidos são a geometria da cena na Mali, a colisão `825C3C20` e o reverb do áudio. [Medições e conferência](../evidence/fps-registradores-20261129.md)

## Giro de câmera em 29/11/2026

O Aquário 132 usa o executável do lote 15 com preparação de pipelines Vulkan e a lista aprendida na vila. A caminhada marcou 17,61 FPS. No giro, ainda houve sete intervalos acima de 100,5 ms, e o log registrou ligações de programas durante a revelação de novos materiais. [Tempos do HDMI e identificação da versão](../evidence/giro-camera-20261129.md)

Na rodada PIXEL-h1-stall, a 400 MHz, o giro deu 22,8 FPS e o maior intervalo foi de 150 ms; a textura consumiu até 83 ms em um quadro. A entrega seguinte divide a decodificação de texturas grandes no mesmo quadro, prepara os estágios Vulkan em auxiliares e reutiliza buffers de vértices idênticos. A comparação no PC conservou a imagem. A prova integrada usa 846 MHz. [Classificação dos quadros e chaves A/B](../evidence/giro-pixel-1h-20261129.md)

## Rodadas de 100 funções em 29/11/2026

O Aquário 132 está com o lote 15 instalado, totalizando 700 funções nos lotes da série. [Medições e identificação dos executáveis](../evidence/cpp-lotes-11-15-20261129.md)

## Lotes 6 a 10 em 29/11/2026

As funções 101 a 200 abrangem consultas de estado, listas, bases de partículas, curvas e constantes de desenho. O recibo reúne as duas medições no PC e identifica os casos que mais contribuíram para a diferença. [Resultados das 100 novas](../evidence/cpp-101-200-20261129.md)

## Personagem de corpo inteiro no Aquário em 29/11/2026

O renderizador corrige a ordem dos canais CTX1. No Vulkan, os materiais identificados do corpo e equipamento recebem uma curva de cor na difusa e, quando a resolução interna é menor que 1280 de largura, um viés de meio mip em direção ao nível mais detalhado. `NIER_CHARACTER_DETAIL=0` desliga a personalização de materiais. O banco usou a mesma pose com a espada em mãos. [Prova visual e tempos na Mali](../evidence/personagem-inteiro-20261129.md)

## Reconstruções em lotes de 20

A primeira rodada reuniu 20 rotinas presentes no perfil da vila, incluindo o teste de distância VMX e a divisão de blocos de áudio. A segunda rodada cobriu mais 20, incluindo a procura de blocos livres, a busca de identificadores e os limites de malhas. Os três lotes seguintes levaram a contagem a 100. As 60 novas rotinas cobrem campos de estado da GPU, matrizes, interpolação de posição, consultas de registros e filas de áudio. Na rodada de 28/11 ficaram instaladas as primeiras 40. A atualização visual de 29/11 levou ao 132 a versão acumulada com as 100. A prova de ligação ARM64 identifica quais substituições entram no jogo. [Resultados dos lotes](../evidence/lotes-cpp-20261128.md)

## Água e neblina da vila em 28/11/2026

O atalho do Aquário ativa `NIER_NO_FOG=1`. Para comparar a mesma cena com os efeitos originais, use `NIER_NO_FOG=0`. A prova usa o quadro da caixa de correio e o da encosta com a névoa visível. Inclui a reprodução da faixa de água com a cópia e a limpeza de cor combinadas. [Imagens e medições da vila](../evidence/agua-neblina-vila-20261128.md)

## Som e fluidez no Aquário em 28/11/2026

Na entrega instalada, a caixa de correio passou de 15,01 para 17,28 FPS e o percurso de 74 s passou de 18,34 para 20,20 FPS. O monitor HDMI registrou seis cortes de pelo menos 1 ms na amostra final de 11,15 s. O lançador Vulkan do 132 usa a espera por evento no plugin, o mixer em prioridade `nice -10`, pacotes de áudio espaçados em pelo menos 5 ms e teto de dois vblanks. No quadro reproduzido junto ao rio, o corte por distância apagava a muralha e parte do morro. O banco de replay e o roteiro com o slot da vila ficam no HD de projetos. [Comparação no HDMI e identidade da entrega](../evidence/som-fps-vila-20261128.md)

Para retomar o trabalho, compare os intervalos de 65–75 s na caixa de correio e de 76–150 s no trajeto. `NIER_FRAME_TIMES` grava as trocas reais no CSV. Use a cópia privada do save, reserve a fila de testes do aparelho e mantenha os arquivos de medição em tmpfs durante a coleta. A tarefa de disco de 32 KiB que levou 1,74 s em `layer1.cpk` é um ponto concreto para investigar se aparecerem novas pausas.

## Vila em cores e slot de gameplay em 28/11/2026

A versão desta rodada carrega o save da vila, apresenta as texturas de terreno e mantém o controle durante caminhada, salto e ataque. A prova reúne as correções do tradutor, os estados de material e as medições do mesmo ponto. O acervo guarda as imagens comparáveis e o save privado. [Prova da vila em cores](../evidence/vila-cor-fps-20261128.md)

A comparação da versão instalada na caixa de correio mede mediana de 14,65 FPS na vila, contra 13,7 na build anterior. Para continuar a otimização, use a cena salva e compare tempo de gameplay com o replay isolado. A imagem comparativa está no acervo indicado na prova de cor.

## Aquário Vulkan em 28/11/2026

A transição do prólogo para a vila chegou à casa de Yonah e ao controle do personagem. A reprodução encurtou o combate em dados de laboratório e usou um perfil separado. A versão mantém as sombras do jogo, consome a limpeza de profundidade antes de ler o mapa e decodifica a cadência de apresentação do XDK. As medições, os limites e os identificadores da build estão em [prova da vila](../evidence/vila-vulkan-20261128.md).

## Estado anterior — 07/11/2026 22:15 (fim da rodada da tarde/noite)

## Onde estamos
- **Imagem até a gameplay: FECHADA, PC ≈ Mali-450 (.164).** Prólogo com cor (sala nevada, prateleiras, destroços), Nier inteiro e texturizado, HUD, tutorial "Controls", tarjas de cutscene fiéis (preto 30% do próprio jogo). Prova: `nier-build/c1/provas/i3-pc-vs-164-gameplay.png`, `marco1-164-*.png`.
- **FPS na gameplay do .164: 3-7 quadros/s** (lógica a 100% do tempo real; o jogo usa Δt real). Frameskip existe (`NIER_FRAMESKIP=auto|2|3|4`), padrão desligado: no NieR mais updates não aumentam o desenhado.
- **Decomp:** 3216 funções verificadas e ligadas no jogo (≈3,16%), incluindo as quentes da gameplay (partículas 82144588, 82154D88, 821569E8, cache/estado de shader, Draw indexado/não indexado pela ponte de ganchos). D1-C6 (82578568, BeginVertices 82571070) em prova no fim da rodada.

## Correções de imagem desta rodada (causas reais)
1. Quadrado num quarto da tela: Resolve ignorava o nível de mip (r8) → nível próprio (7cb5f63).
2. Corpo do personagem sumindo: tradutor aplicava o bit de negação só à constante nas ops escalares (clip(alpha-0.5) virava kill total) — corrigido no tradutor privado compartilhado (sha 12d5d8a3).
3. Gameplay branca: o jogo lê pela CPU o mip 8 (2x2) da cadeia de luminância (825A3668, ponteiro FEC21000, bytes A,R,G,B, pixels 0/1/4/5) para a autoexposição; no port a memória ficava zero → PC0 ~1200. Correção: cópia de volta do Resolve pequeno para a memória do guest **no físico certo** (faixa virtual 0xE0000000+ tem +0x1000, PhysicalOf). C1 42850fc. Origem achada pelo D1 (messages/D1-exposicao-origem.json) e GDB do X1 (X1-GDB-exposure.json).
4. Reduções liam sempre 512²: LOD constante por desenho (X1 81902e5).
5. Gamma Xenos das texturas (X1 36efd81); alpha preservado nos Resolve (9fe02aa); Resolve 1/2/4 px (3d17107); endereços de textura/VB com PhysicalOf (X1 215d237).
6. Textura half (fmt 29, até 325): HDR8 = um RGBA8 com sqrt + escala por textura (X1, fechando no fim da rodada).

## FPS: a régua é o BANCO DE REPLAY (não abrir o jogo para medir)
- `NIER_FRAME_DUMP=<dir> NIER_FRAME_DUMP_AT=<s>` grava um quadro; `nier_replay_bench frame.bin` reproduz em laço por modo (8 s/modo). Quadro da gameplay: `nier-build/c1/k1-dump/dump/frame.bin` (84 MB; no .164 vai em /tmp, o cartão tem ~77 MB livres).
- **.164 (BENCH1/BENCH2 em nier-team/messages):** base 176-183 ms | sem-cenário 23 | sem-personagens 74 | PS chapado 70 | tesoura 74 | texturas 1x1 142 | personagens: ~102 ms, dos quais ~75 PIXEL e **~56 só do discard** (alpha-test), ~27 vértice+skin+envio. O agrupamento do cenário (C1-J1) deu só 5-10 ms; LOD por distância não ajuda.
- **Próximo:** (1) C1: discard dos personagens (variante sem discard onde alpha=1; blend no cabelo/roupa como preset Mali); (2) X1: PS leves dos personagens e do cenário; (3) captura ~30 ms/update; (4) D1 segue a lista quente (messages/D1-quentes-gameplay.json).

## Atenção na retomada
- `main` d558df0 juntou o HDR8 do X1 (6613bf1) com o banco/discard do C1 (d0830e7) resolvendo 3 conflitos em `port/render/renderer.cpp` (ProgramFor com `hdrChannels` e `noDiscard`). **Compila (sintaxe), mas ainda NÃO rodou no PC nem no .164**: primeiro passo da retomada = build host+ARM da main e uma prova PC até a gameplay.
- TEXTURAS (REGRA DA CASA, memória feedback_etc1_dupla_camada_regra_texturas): na Mali-450 é ETC1 (opacas) + ETC1 DUPLA CAMADA (alpha como 2ª textura cinza); NUNCA RGBA8888; RGB565/RGBA4444 só como fallback (dimensão não múltipla de 4 ou recusa do driver). Hoje o NieR VIOLA a regra: DXT/CTX1 descomprimidos em RGBA8 de 32 bits (até 8x a banda/RAM do ETC1); `NIER_TEX565=1` existe mas é só fallback. PRIORIDADE junto com o discard: conversão DXT->ETC1 (+camada de alpha) feita uma vez e guardada em cache por hash (no pacote final, preparo do NXExtract), medida no banco com quadro da sala E da cidade (teto na sala: texturas-1x1 142 vs base 176; a cidade tem lightmaps 1024²/2048² RGBA8).
- FRAMESKIP (receita da casa x2/x3/x4): existe (`NIER_FRAMESKIP=auto|2|3|4`), padrão DESLIGADO desde o H4 porque no .164 o auto subiu updates para 15-16/s mas derrubou desenhados para 2-4/s (CPU de 4 núcleos disputada; lógica já é por Δt real). CRITÉRIO DO DONO (07/11): só retestar frameskip x2 quando a gameplay passar de 10 fps ESTÁVEIS sem pular quadro (10-12 fps); até lá, só deixar o desenho mais leve. Retestar frameskip x2 FIXO, medindo desenhados/s e o dt por update (hoje 120-160 ms = controle aos saltos).
- Skinning com direções em byte (C1 d0830e7) só provado no PC; A/B `NIER_SKIN_FLOAT_DIR=1`.

## Infra
- Equipe por D-Bus no Konsole `org.kde.konsole-1687`: coord aba 3, X1 Codex aba 4, D1 Codex aba 5, C1 Claude aba 6 (`nier-team/bin/mandar.sh`, `avisar-coord.sh`, REGRAS-COMUNS.md).
- Aparelho: `nier-ab/run_ab.py` (NFS do jogo; descobre o IP do PC sozinho — o PC trocou .239→.218 no Wi-Fi). Corte duro 280 s do processo. ES mascarado.
- Regra do dono: imagem até a gameplay antes de FPS; aparelho só em marco visível ou no banco; decomp sem parar.

---

# Estado para continuação — 07/11/2026, fim da rodada de 6 horas

## Resumo

Em uma noite, o NieR de Xbox 360 saiu do arquivo compactado para **gameplay no PC com o nosso renderizador GLES2**, **execução no Mali-450 com imagem correta nos menus e lógica a 100% do tempo real**, e uma **decompilação verificada por equivalência** que começou do zero. Os números do painel estão em `docs/generated/STATUS.md`.

## Equipe e método

Três terminais coordenados por D-Bus no Konsole (regras, missões e entregas fora do Git, em `/mnt/ARQUIVOS/HOME-FELIPE/ports_compile/nier-team/`).

| Papel | Branch | Frente |
| --- | --- | --- |
| Coordenação (Claude) | `main` | integração, identidade, timing, inventário, comparador, decomp por templates, painel |
| X1 (Codex) | `work/x1` | PE decifrada, codegen ReXGlue, inventário, runtime ARM64, áudio, controles, saves, decomp de bibliotecas |
| C1 (Claude) | `work/c1` | renderizador GLES2 Mali-450, shaders, assets CRI, testes no .164 |

## Estado por frente

### Identidade e timing
- `default.xex` SHA-256 `f375d506…`, Title ID `535107E8`, XDK D3D 9328. Prova: `evidence/identity-20261107.md`.
- Xbox 360 original apresenta 30 quadros distintos/s; destravado roda a 60. O jogo tem vsync adaptativo (`0x825A6F48`) e o passo de tempo da lógica vem do relógio real (`mftb`). No .164 a lógica mediu **100,1%** do tempo real.

### Recompilação e runtime (X1)
- Codegen ReXGlue sem avisos; inventário completo de 22.441 entradas e 5.372.176 bytes, revisado byte a byte em 4 rodadas (`evidence/inventory-review-20261107.md`): auxiliares do CRT, 251 funções só de vtable, 135 thunks de ajuste de `this`, 18 stubs com endereço montado no código.
- Boot no PC e ARM64 no .164 (`evidence/runtime-arm64-164-20261107.md`). Thread de áudio: 47 s → 0,4 s de CPU por minuto. Música e efeitos provados no PC. Controles, SELECT+START e saves persistentes provados. Teclado do sistema devolve "Nier" quando o jogo não passa nome.

### Renderizador GLES2 (C1)
- Código próprio MIT em `port/render`; tradutor de shaders Xenos é dependência PRIVADA fixada (port do DMC3 de outro autor, sem licença) e nunca entra neste repositório.
- PC: logos, vídeo, título, menus, nome, NOW LOADING com modelo 3D, prólogo 3D (cidade sob neve) e **gameplay com HUD e tutorial**.
- PC: o jogo é desenhado até o prólogo 3D completo (cidade, "Summer 2049", sala, livro) e a primeira tela de gameplay com HUD.
- .164 (Mali-450), 5 rodadas com corte mecânico, todas encerradas limpas: todos os shaders compilam e linkam, 0 desenhos pulados, sem erro de GL. Logos 10–20 ms/quadro, menus 23–37 ms, vídeo 28–45 ms. **Lógica 100,0–100,1% do tempo real**. RAM 386–511 MB, até 76 °C.
- A cena 3D no aparelho ainda não foi alcançada. A primeira rodada parou por roteiro contado em quadros, a segunda pelo perfil não conectado com dois controles (corrigido: todos os controles no perfil 0, DLL ARM `f828329c…`). A última parou em "No system data has been saved… Create a new file? Yes", que volta à mesma tela: a criação do save não conclui no ARM. A primeira hipótese (save dentro do NFS só leitura) **não se confirmou**: a receita já gravava fora dele. O lançador agora fixa `/storage/roms/ports/nier-dev/user-data` e exige escrita real antes de abrir o jogo; no QEMU, `XamContentCreateEx`, criar, gravar, ler e reabrir em outro processo funcionam. **Resolvido em 07/11 de manhã:** era o roteiro de prova (`left` levava a "No"); com `tools/render/roteiro-3d.txt` o .164 criou o save e chegou à cena 3D do prólogo (~1,3 fps no 1º bloco 3D). Ver `evidence/save-e-3d-arm64-164-20261107.md`.
- Pendências visíveis: texturas de cenário brancas (formatos), shaders 3D restantes (CUBE/op.18, fetch 24, textura no VS).

### Decompilação verificada
- Comparador `tools/verify`: a reconstrução roda contra a tradução do original no mesmo estado aleatório (registradores da ABI, memória tocada, chamadas virtuais, NaN/infinitos, limite de tempo e tratamento de falhas). Determinístico; teste de mutação feito.
- Reconstruções à mão em `src/decomp/` (CRT, Lua 5.1, D3D, listas, pools, UI, estados) e **templates** cujas instâncias são localizadas pela estrutura das instruções e provadas uma a uma (`tools/decomp/gen_*_instances.py`).
- Só conta como verificada a função que passou sem nenhuma divergência e com ao menos 500 execuções válidas.

## Próximos passos

1. **Save no ARM**: aplicar a receita do X1 (`messages/X1-C6-C1-recipe.patch` na pasta da equipe), registrar o status real de cada chamada XContent durante a tela "Create a new file" no .164 e corrigir o que falhar; então chegar à cena 3D no .164 com o mesmo roteiro por relógio, medindo FPS e velocidade no prólogo e na gameplay. Depois corrigir texturas brancas e shaders 3D restantes (CUBE/op.18, fetch 24, textura no VS).
2. **Integrar `src/decomp` ao build do jogo** (`port/CMakeLists.txt`): hoje as reconstruções estão provadas, mas o ELF ainda roda as traduções. Fazer isso por grupos, com A/B no aparelho.
3. **Decomp**: seguir os grupos de templates restantes (`tools/decomp` lista ~380 grupos de mesma estrutura, ~280 KB) e os quentes do perfil de gameplay quando houver gameplay no aparelho.
4. **Espaço no .164**: `/storage/roms` tem ~1,4 GB livres e o jogo tem 6 GB; testes usaram NFS só leitura. Para entrega, reduzir dados (texturas convertidas) e decidir o aparelho/espaço.
5. **Funções fora da contagem**: inicializadores estáticos e cadeias de inicialização (templates `static_init`/`chain3_global`) e destrutores cujo corpo falha com objeto aleatório precisam de entradas estruturadas antes de contar.

## Limites

Nenhuma entrega/ZIP foi feita. Nada foi apagado do aparelho; todo teste usou trava, corte mecânico ≤ 300 s, ES parado e mascarado, e terminou limpo. Dados do jogo, código gerado e o tradutor privado ficam fora do Git.
