# Perfil de CPU do NieR na vila — TURBO, 29/11/2026

Binário medido: `arm/nier` do worktree turbo, SHA-256 `9d6446ad632f077e…`, commit `f06c71f` com PGO vila-v3 (mesma base
do instalado `9475fb43`, que não tem símbolos nem Build ID e por isso não pode ser simbolizado).
Coleta: amostrador do próprio jogo (`NIER_CPU_PROFILE`, 200 Hz por thread de CPU, 10 s) + ftrace do escalonador de 4 s
(`tools/prof/janela.sh`, por idade do processo). Análise: `tools/prof/rk.py`, `tools/prof/linhas.py`, `tools/prof/sono.py`
(branch `equipe/turbo-20261129`).

**Atenção ao relógio:** a pfA2 rodou antes da régua nova, com a Mali em **846 MHz** (`gpu.txt`). Nessa frequência quem
limita é a CPU, o que serve para ranquear a thread de lógica, mas o FPS desta rodada não se compara com o histórico de
400 MHz. FPS da rodada, com perfil e ftrace ligados: 24,9 / 23,3 / 20,1 / 25,6.

## Threads (caminhada, 75–85 s, pfA2)

| Thread | Papel | CPU | Fila | Sono |
|---|---|---:|---:|---:|
| XThread68E73D20 (tid 2236) | **lógica do jogo** | 75 % | **16,8 %** | 8 % |
| XThread76F23D20 (tid 2403) | replay/desenho (host, Vulkan) | 56 % | 15,7 % | — |
| XThread6BEA3D20 (tid 2175) | som (XMA/mixagem guest, 824E–8250) | 43 % | 6,1 % | — |
| XThread76F23D20 (tid 2136) | thread guest que grava os desenhos | 40 % | 14,4 % | — |
| mali-cmar-backend | driver | 13 % | 24,8 % | — |

**A lógica é o caminho crítico.** Ela dorme **uma vez por quadro** (96 sonos em 4,01 s, igual ao número de quadros), e é
sempre a Main XThread quem a acorda (p50 2,9 ms, p90 5,4 ms). Fora isso fica rodando ou na fila: são cerca de 700
preempções por segundo, por alsa-sink-SPDIF, Audio Worker, pulseaudio, a thread principal `nier-*` e as threads guest de
som e desenho.

Conta por quadro, a 24 qps: **31 ms de CPU + 7 ms de fila + 3,3 ms de espera pela Main = 41,7 ms.**
- Com um núcleo só para a lógica, sem fila, ficaria em ~34,6 ms. Isso é do MAESTRO (política de threads); a declaração
  da lógica já foi entregue em `b473f49`.
- Para caber em 33 ms com folga, a CPU da lógica precisa cair de 31 para ~26 ms (−16 %) **e** a fila precisa sumir.

## Ranking da thread de lógica (1223 amostras = 6,1 s de CPU em 10 s)

O perfil é **plano**: 50 % do tempo está em 26 funções e 80 % em 118, com 317 funções distintas. Só 26 % das amostras
caem em funções nativas (decomp).

| # | Função | % lógica | ms/quadro* | Estado | Onde vai o tempo |
|---:|---|---:|---:|---|---|
| 1 | `825C3C20` colisão (varredura do hash espacial) | **12,6** | 3,9 | nativa | ~40 % em `ld32`/load de vetor: faltas de cache na lista ligada de nós |
| 2 | `82189968` pose de ossos | 4,8 | 1,5 | nativa | ~40 % em `ld32` (memória) |
| 3 | `825BF150` | 2,9 | 0,9 | nativa | |
| 4 | `823D63D0` (68 B) | 2,9 | 0,9 | traduzida | função minúscula chamada muitas vezes |
| 5 | `82144588` partículas | 2,8 | 0,9 | nativa | |
| 6 | `821B0EA0` | 2,3 | 0,7 | traduzida | |
| 7 | `821FDA48` | 1,7 | 0,5 | traduzida | |
| 8 | `825C4160` (consulta espacial vizinha) | 1,6 | 0,5 | traduzida | |
| 9 | `821BDB68` | 1,6 | 0,5 | traduzida | |
| 10 | `82152920` | 1,5 | 0,5 | traduzida | |
| | demais 307 funções | ~65 | ~20 | | |

\* ms/quadro = % × 31 ms (CPU da lógica por quadro na caminhada).

A família espacial inteira (`825C3C20`, `825C4160`, `825C3A30`, `825C4878`, `825D41D0`, `825C91B0`) soma **~17 %**
(~5,3 ms/quadro).

## Conferência com o PC (x86, rota igual, gpu null, `tools/prof/pc_vila.sh`)

Mesma thread no topo (XThread61FF96C0 no PC): `825C3C20` 8,8 %, `825BF150` 5,3 %, `8218D330` 4,3 %. No PC, a gravação
dos desenhos (`RecordDraw` e o cache de buffers) roda em outra thread guest, e não na de lógica: **o custo por desenho
não está na thread da lógica**. Ele está na thread guest de gravação (40 % de CPU no A35) e no replay (56 %), que não
são o caminho crítico nesta rodada.

## Ordem do resto (decidida por este perfil)

1. **cpu-colisao**: ~5 ms/quadro de família espacial, presa em latência de memória. A cópia compacta ataca exatamente
   isso. Falta conferir com `NIER_SQ_VERIFY=1` e cobrir as escritas que não passam pelos ganchos: a cópia só se invalida
   quando a cabeça da lista muda ou por um dos três ganchos, então uma caixa alterada direto na memória fica velha.
2. **cpu-memoria**: as duas maiores funções nativas são presas em memória, e 65 % do tempo está espalhado. Ordem de
   funções pelo perfil, páginas grandes e faltas de TLB/cache (`perf stat`) podem ganhar no conjunto, onde função por
   função não ganha.
3. **cpu-quentes**: `82189968` (ossos), `823D63D0` (68 B, chamada demais: candidata a inline ou à causa no chamador),
   `821B0EA0`, `821FDA48`.

## Giro (85–90 s, pfB2, 400 MHz)

FPS com perfil e ftrace ligados: 26,8 / 25,1 / **18,8** / 26,4. A lógica mantém o mesmo ranking (`825C3C20` 10,6 %,
`82189968` 4,4 %, `823D63D0` 2,7 %, `825C4160` 2,7 %, `825C4878` 1,8 %) e roda **24 ciclos/s** (CPU 30 ms + fila
7,6 ms) enquanto a tela mostra 18,8 qps: **no giro, quem segura é o desenho**, não a lógica. No replay (tid 13133)
aparecem `DecodeLevelAt` 4,4 % (textura decodificada na CPU), um `std::regex` 2,1 % no caminho do quadro e
`CompileSpirv`. Isso foi passado ao PIXEL. Os quadros longos da lógica também vêm da fila: 74 ms foram 26 de CPU e 48
de fila; 71 ms foram 32 + 39.

## Travadinhas = fila (ciclos de quadro da lógica, `tools/prof/ciclos.py`)

| Caminhada (pfA2) | duração | CPU | fila |
|---|---:|---:|---:|
| p50 | 35,7 | 33,3 | 2,4 |
| p90 | 45,6 | 31,4 | 14,1 |
| mais longo | 86,0 / 81,1 | 66,7 / 35,0 | 19,2 / 46,1 |

Quem ocupa a vez da lógica quando ela está pronta (`tools/prof/quem.py`): o replay, o som guest e a gravação dos
desenhos, e um núcleo **ocioso** por 300 ms em 4 s. Os 4 núcleos estão de 79 a 88 % ocupados. A declaração da lógica
(`b473f49`) permite à política do MAESTRO dar núcleo e prioridade certos.

## Resultado do item 2 (cpu-colisao, `8ce1615`, chave `NIER_SQ_CACHE=0`)

| .132, 400 MHz | parado | caminhada | giro | depois | quadros >50 ms |
|---|---:|---:|---:|---:|---:|
| A1 / A2 (desligada) | 26,6 / 26,6 | 25,7 / 24,5 | 20,2 / 17,9 | 22,9 / 24,8 | 167 / 154 |
| B1 / B2 (ligada) | 27,1 / 26,8 | 26,3 / 23,6 | 21,7 / 21,9 | 27,1 / 27,4 | 134 / 153 |

No PC, 2,5 milhões de baldes sem diferença e a função −46 %. A A2 teve 8 s a 846 MHz no fim, o que favorece o lado
desligado.

## Item 3 (cpu-materiais, `ec394be`, chave `NIER_MAT_INDEX=0`)

`823D63D0` (2,9 % da lógica) chama a busca linear `823D5770` numa tabela de **1950 registros** de 108 bytes. Na vila
ela anda em média 851 registros por busca, e 9 % das buscas não acham nada e varrem a tabela inteira. A versão nova usa
um índice chave → primeiro registro, conferido no próprio registro a cada acerto; chave ausente cai na busca linear.
PC: 80 mil buscas iguais, e a função caiu de 0,50 % para 0,18 % das amostras.

| .132, 400 MHz | parado | caminhada | giro | depois | quadros >50 ms |
|---|---:|---:|---:|---:|---:|
| A1 / A2 (desligado) | 27,1 / 27,2 | 26,5 / 24,5 | 22,0 / 20,8 | 27,8 / 27,0 | 121 / 138 |
| B1 / B2 (ligado) | 27,3 / 27,4 | 26,4 / 26,9 | 22,5 / 18,5 | 27,9 / 18,9 | 117 / 174 |

**Empate.** Na B2, a janela "depois" ficou em ~50 ms por quadro do início ao fim, depois do `x` aos 90 s, com relógio
e temperatura iguais aos das outras rodadas. Parado e caminhada da mesma rodada saíram melhores, o que aponta para cena
e não para o índice, mas isso não está provado. Pela regra (empate, reduz trabalho, risco baixo), fica.

## Conferência no ARM (rodada ver1, binário `6179e70d` = `8ce1615` + `ec394be`)

`NIER_SQ_VERIFY=1 NIER_MAT_VERIFY=1` na rota da vila do .132: **1,5 milhão de baldes e 60 mil buscas, 0 diferenças**.

## Item 4 (cpu-memoria): o que foi medido

- O kernel 5.15 do .132 não tem THP nem hugetlbfs (`CONFIG_TRANSPARENT_HUGEPAGE` desligado). Páginas grandes exigem
  mudança na ROM.
- O código quente da lógica tem ~943 KB espalhados por 353 páginas de 4 KB, numa faixa de 17,6 MB; arrumado, caberia
  em 236. A ordenação pelo perfil (lld `--symbol-ordering-file`) não foi medida.
- `tools/prof/pmu.c` e `tpmu.sh` contam a PMU da lógica (faltas de L1I/L1D/L2/TLB). Estão prontos, mas não rodaram por
  falta de vaga no aparelho.
- As trocas de modo de arredondamento (FPCR) custam ~1 % no A35: não é alavanca.

## Item 5 (cpu-perfil-largo): só o roteiro

`tools/prof/pgo_largo.sh NOME TAG` faz a build instrumentada, roda a vila (105 s) e o prólogo (`ROTA=prologo`, 290 s),
junta os perfis com peso 1:1 em `nier-build/pgo/largo-TAG.profdata` (nome novo) e faz a build de uso. A prova de que
não piora a vila (2 × 2) **não foi feita**: não houve vaga no .132 antes do corte.

## Ganchos fora da minha frente (passados aos donos)

- MAESTRO: fila da lógica (núcleo próprio ou peso maior com a lógica declarada) e som do guest, 43 % de um núcleo,
  cujo topo é o reverb `824E1800`.
- PIXEL: gravação dos desenhos (~44 µs por desenho, `RecordDraw` 31 % da thread) e, no giro, `DecodeLevelAt` e
  `std::regex` na thread de replay.

NextOS — TURBO
