# Custo de texturas e análise de vértices no giro

Base da missão `equipe/1h-maestro` (`4ad513a`). O perfil do giro na vila do Aquário, a 400 MHz, atribuiu 4,4% da CPU do replay à decodificação de textura e 2,1% a expressões regulares. A referência de timing do Xbox 360 consta em [identidade do executável](identity-20261107.md).

## Validação no PC

- `NIER_TEXTURE_BLOCK_FAST=0` restaura o caminho escalar por texel. O caminho rápido grava linhas inteiras nos blocos de 4×4 e usa NEON para expandir índices de cor no ARM64. O teste x86-64 cobre os sete formatos em blocos, texturas lineares e tiled, tamanhos de borda, mips empacotados, endianness e swizzle. Os sete hashes coincidiram nas quatro execuções, na ordem A–B–B–A. A primeira amostra deu 55,32 → 47,41 ms na soma dos formatos. Uma nova amostra sob carga de builds deu 86,38 → 74,39 ms. Esses tempos medem o caminho x86-64.
- `NIER_SHADER_FAST_PARSE=0` restaura a análise por expressões regulares da matriz de posição. O analisador percorreu as instruções geradas, encontrou as mesmas 18 matrizes entre 85 fontes VS distintas e devolveu os mesmos campos em cada caso. A medição A–B–B–A deu 52,15 → 10,56 ms por lote. A análise antiga fica como fallback para o padrão raro de descarte por ossos.
- O banco Vulkan de `frame-g3.bin`, em llvmpipe e sem tela, gerou capturas com o mesmo SHA-256 com a decodificação em blocos desligada e ligada, `8248ca4246820e228ce42baaff9965f84813497af2805af22c1a6b8071f8acc3`. As capturas antecederam a troca do analisador de matrizes. O banco completou a captura e a medição, mas ficou preso no encerramento. O segundo processo tinha um limite de 45 s.

## Diagnóstico de bancada

`NIER_STALL_MS=60` registra o intervalo do quadro na thread de replay e o tempo de produção, espera para enfileirar, residência na fila, programas, pipelines, texturas e apresentação. Usa o relógio monotônico para cruzar com `frames.csv`. A contagem de submissões inclui a cerca da apresentação DRM. Nos logs anteriores da vila, o desenho fazia 1,0 submissão por quadro em média. A apresentação pede uma submissão adicional para o seu sinal de conclusão.

### Aquário .132, rodada PIXEL-h1-stall

O executável `f359d87cd6a85beec651b9ad33502e14013445eaf45eb0595f2d87109f0394c8` marcou **27,4 / 26,9 / 22,8 / 27,1 FPS** nas quatro janelas da vila. No giro de 85 a 90 s, p95 de 67 ms, 32 intervalos acima de 50 ms e pior intervalo de 150 ms. GPU a 400 MHz, CPU a 1,8 GHz e temperatura de 78,7–79,5 °C na câmera. A rodada é diagnóstica e usa o runtime da base da missão. Ela antecede as build integradas com o runtime sem polling e que passam a medir a 846 MHz.

| Quadro | Intervalo no DRM | Entre envios / até cerca | Classificação |
| --- | ---: | ---: | --- |
| 3811 | 83 ms | 74 / 56 ms | Produção do jogo 61 ms e replay 62 ms, com textura de 15 ms |
| 3827 | 67 ms | 58 / 42 ms | Envio tardio e espera da apresentação, subdivisão do replay abaixo do limiar |
| 3830 | 67 ms | 46 / 55 ms | Cerca tardia somada ao intervalo de envio, sem medição de replay acima de 60 ms |
| 3839 | 133 ms | 126 / 83 ms | Texturas 66 ms, incluindo 24 ms de decode base, e programas 14 ms |
| 3842 | 83 ms | 91 / 59 ms | Texturas 41 ms, incluindo 12 ms de decode base, e programas 14 ms |
| 3843 | 117 ms | 110 / 75 ms | Texturas 68 ms, incluindo 26 ms de decode base, programas 15 ms e fila com 74 ms de residência |
| 3844 | 66 ms | 76 / 54 ms | Texturas 24 ms, programas 20 ms e fila, com 46 ms até enfileirar e 112 ms de residência |
| 3845 | 150 ms | 126 / 90 ms | Texturas 83 ms, incluindo 27 ms de decode base, programas 12 ms e 87 ms até enfileirar |
| 3899 | 67 ms | 55 / 35 ms | Envio tardio e espera da apresentação, subdivisão do replay abaixo do limiar |
| 3902 | 67 ms | 61 / 42 ms | Replay 51 ms, com 2 ms de textura, mais 8 ms ociosos antes do replay |
| 3916 | 67 ms | 59 / 42 ms | Envio tardio e espera da apresentação, subdivisão do replay abaixo do limiar |
| 3920 | 67 ms | 60 / 41 ms | Envio tardio e espera da apresentação, subdivisão do replay abaixo do limiar |

O tempo da cerca inclui espera em fila até o DRM observar o sinal. As medições concorrentes de produção, replay, fila e GPU podem se sobrepor. Nenhum dos quadros anotados gastou tempo criando pipelines. Todos os quadros de replay anotados nessa janela fizeram duas submissões Vulkan. A métrica de decode da primeira rodada cobre o nível base. O decode dos níveis autorais aparecia no tempo de envio. O diagnóstico atualizado registra decode dos mips, envio e assinatura em colunas separadas.

Logs, código dos testes isolados e capturas no acervo em `Xbox-360/NieR-Xbox360/provas/giro-pixel-1h-20261129/`.

## Três faixas de textura, compilação Vulkan e vértices dinâmicos

- `NIER_TEX_PARALLEL=0` torna a decodificação em blocos serial. Por padrão, dois auxiliares reutilizados e a thread de desenho dividem texturas em três faixas de linhas de blocos a partir de 65.536 texels. A textura e os mips autorais são enviados no mesmo quadro depois de concluídas as faixas. No PC, em quatro núcleos, os sete formatos mantiveram os hashes nas repetições A–B–B–A. Para faixas de 512 a 2.048 texels, a soma dos sete tempos foi 1.946,51 e 1.467,22 ms em série, contra 1.395,42 e 1.352,64 ms em paralelo, 19,5% a menos na média.
- `NIER_SHADER_WORKER=0` executa conversão e compilação Vulkan em série na thread de replay. O caminho padrão converte e compila os estágios independentes em dois auxiliares, usa o cache persistente SPIR-V, conserva novos resultados em memória dentro do teto existente de 24 MiB e lê as substituições de shader na abertura. O desenho espera o compilador quando encontra um estágio inédito. No replay a frio com 28 programas, as duas somas de tempo de parede foram 111,36 e 107,71 ms em série, contra 79,72 e 80,30 ms em paralelo. Na thread de replay, a média foi de 108,57 para 5,80 ms de CPU.
- `NIER_VERTEX_CONTENT_CACHE=0` desliga o reaproveitamento por conteúdo quando muda o endereço do stream. Um candidato só é usado após comparação de todos os bytes do atributo. As cópias com endereços diferentes ocupam uma vez o orçamento do cache. Em 6.400 snapshots de uma sequência sintética de endereços rotativos, a média caiu de 23,21 para 13,07 ms e de 52.531.200 para 328.320 bytes convertidos. Um caso com assinatura de amostragem igual e um vértice distinto fora das posições amostradas produziu uma cópia separada. O teste de vida útil do cache passou.
- No banco Vulkan, A–B–B–A em `frame-g3.bin`, a imagem foi idêntica nas quatro aberturas Vulkan. SHA-256 do PPM `8248ca4246820e228ce42baaff9965f84813497af2805af22c1a6b8071f8acc3`. As quatro execuções terminaram com código 0 e aplicaram as mesmas duas substituições de shader. A build ARM64 com PGO vila-v3 e ThinLTO ligou todas as funções aprovadas. SHA-256 do ELF `55136913958e972159c7bb7d5ea15937d187a47cfd63b45cf1d87de1bdb7f66e`. A medição integrada a 846 MHz pelo menu cabe ao MAESTRO.
