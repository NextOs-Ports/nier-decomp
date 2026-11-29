# Custo de texturas e análise de vértices no giro

Base da missão `equipe/1h-maestro` (`4ad513a`). O perfil do giro na vila do Aquário, a 400 MHz, atribuiu 4,4% da CPU do replay à decodificação de textura e 2,1% a expressões regulares. A referência de timing do Xbox 360 consta em [identidade do executável](identity-20261107.md).

## Validação no PC

- `NIER_TEXTURE_BLOCK_FAST=0` restaura o caminho escalar por texel. O caminho rápido grava linhas inteiras nos blocos de 4×4 e usa NEON para expandir índices de cor no ARM64. O teste x86-64 cobre os sete formatos em blocos, texturas lineares e tiled, tamanhos de borda, mips empacotados, endianness e swizzle. Os sete hashes coincidiram nas quatro execuções, na ordem A–B–B–A. A primeira amostra deu 55,32 → 47,41 ms na soma dos formatos. Uma nova amostra sob carga de builds deu 86,38 → 74,39 ms. Esses tempos medem o caminho x86-64.
- `NIER_SHADER_FAST_PARSE=0` restaura a análise por expressões regulares da matriz de posição. O analisador percorreu as instruções geradas, encontrou as mesmas 18 matrizes entre 85 fontes VS distintas e devolveu os mesmos campos em cada caso. A medição A–B–B–A deu 52,15 → 10,56 ms por lote. A análise antiga fica como fallback para o padrão raro de descarte por ossos.
- O banco Vulkan de `frame-g3.bin`, em llvmpipe e sem tela, gerou capturas com o mesmo SHA-256 com a decodificação em blocos desligada e ligada, `8248ca4246820e228ce42baaff9965f84813497af2805af22c1a6b8071f8acc3`. As capturas antecederam a troca do analisador de matrizes. O banco completou a captura e a medição, mas ficou preso no encerramento. O segundo processo tinha um limite de 45 s.

## Diagnóstico de bancada

`NIER_STALL_MS=60` registra o intervalo do quadro na thread de replay e o tempo de produção, espera para enfileirar, residência na fila, programas, pipelines, texturas e apresentação. Usa o relógio monotônico para cruzar com `frames.csv`. A contagem de submissões inclui a cerca da apresentação DRM. Nos logs anteriores da vila, o desenho fazia 1,0 submissão por quadro em média. A apresentação pede uma submissão adicional para o seu sinal de conclusão.

Código e logs dos testes isolados e capturas no acervo em `Xbox-360/NieR-Xbox360/provas/giro-pixel-1h-20261129/`. Desempenho e equivalência NEON no aparelho aguardam a rodada do candidato.
