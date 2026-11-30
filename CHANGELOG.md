# Atualizações

## 2026-11-30

- Publicado o NieR original de Xbox 360 para Retro Elite 2. A versão 1.0.0 usa o executável aprovado no Aquário e inclui os dados completos e a abertura Retro Elite. [Recibo da publicação](evidence/publicacao-r2-20261130.md)

- Na arena do Templo de Pedra, o Nier recupera as cores e os olhos das estátuas conservam seus detalhes. [Medições](evidence/templo-materiais-20261130.md)

- As duas estátuas do Templo de Pedra mantêm a cor e os frisos dourados quando a reflexão cúbica está indisponível. [Prova de materiais](evidence/templo-materiais-20261130.md)

- O atalho sem neblina identifica a fórmula de distância nos shaders gerados. No PC, os replays da encosta e do prólogo confirmaram o efeito. [Provas](evidence/neblina-20261130.md)

- O diagnóstico de materiais registra texturas substituídas por branco e shaders recusados. [Medições](evidence/templo-materiais-20261130.md)

## 2026-11-29

- O renderizador grava texturas comprimidas em blocos e lê as matrizes de posição diretamente dos shaders gerados. O replay da textura no PC manteve a mesma imagem. [Medições](evidence/giro-pixel-1h-20261129.md)

- Texturas grandes são decodificadas em três faixas no mesmo quadro. O Vulkan prepara os estágios dos programas em auxiliares e o cache de vértices reutiliza dados idênticos quando os endereços mudam. [Medições](evidence/giro-pixel-1h-20261129.md)

- O personagem deixou de andar aos trancos no Aquário: o passo de tempo do jogo agora é suavizado, sem sair do tempo real, e a sombra dinâmica voltou a todo quadro. O volume dobrou, com limitador no lugar do corte, e as prioridades das threads pararam de trocar de lugar. O FPS da vila ficou igual. [Medições](evidence/movimento-som-20261129.md)

- A vila no Aquário subiu de 17,6 para cerca de 25 FPS na caminhada pelo menu, na mesma resolução. Os registradores do Xbox passaram a variáveis locais, a build usa PGO e o renderizador solda vértices repetidos, alterna a sombra dinâmica e lê os shaders na abertura. O giro de câmera ainda fica perto de 20 FPS. [Medições](evidence/fps-registradores-20261129.md)

- O Aquário prepara na abertura os pipelines já vistos na vila. No giro de câmera medido no HDMI, o FPS passou de 9,25 para 13,30 e a maior pausa caiu de 1.151 para 384 ms. A preparação levou 5,58 s. [Medição do giro](evidence/giro-camera-20261129.md)

- Lote 15: mais 100 funções nativas, com teste da vila no Aquário e medição no PC. O lote reconstrói atualização de poses, chaves de escala, hierarquias de ossos e testes de esfera e caixa contra os seis planos da câmera. No renderizador, o caminho normal evita cópias redundantes de descritores de vértices, varreduras de unidades de textura ociosas e leituras de relógio por desenho usadas só pelo perfil detalhado.

- Lote 14: mais 100 funções nativas, com teste da vila no Aquário e medição no PC. O decodificador de streaming passou para C++ com reservas e devoluções dos canais, leitura dos cabeçalhos ADX, fim de pacote e esgotamento de espaço. A seleção dos filtros CTX1 agora alcança o caminho de mipmaps originais. O log da Mali confirmou RG8 e nove níveis de detalhe do jogo em uma textura de 512×512.

- Lote 13: mais 100 funções nativas, com teste da vila no Aquário e medição no PC. O lote acelera buscas hierárquicas em mapas de ocupação e a transformação dos vértices de colisão. O Vulkan também passa a ler os níveis originais dos mapas de relevo CTX1 compatíveis. A variante compacta usa dois bytes por texel em dispositivos com suporte ao formato; no PC, um replay de controle foi idêntico por pixel com RG8 e RGBA8.

- Lote 12: mais 100 funções nativas, com teste da vila no Aquário e medição no PC. O lote inclui o processamento de ganho fixo e variável por canal, montagem de pacotes, mistura de múltiplas vozes, consulta de intervalo de animação e empacotamento de campos do estado gráfico.

- Lote 11: mais 100 funções nativas, com teste da vila no Aquário e medição no PC. O misturador de vozes distribui os canais ativos, aplica a matriz de ganhos e interpola o volume por amostra. O lote também reconstrói a criação e a substituição de 98 tipos de pedidos de estado, respeitando a prioridade, a liberação do objeto antigo e a restauração do contexto de alocação.

- Mais 100 funções do Xbox 360 foram reconstruídas em C++, chegando a 200 nos dez lotes. No PC, o novo grupo reduziu em 34,7% a soma dos tempos por chamada com o mesmo peso por função.

- O personagem e sua espada ganharam mais detalhe na vila do Aquário. A iluminação agora lê na ordem correta os dois canais dos mapas CTX1. Os materiais do corpo e do equipamento recebem um ajuste de cor e de nitidez na resolução interna reduzida.

## 2026-11-28

- Cinco lotes fecharam 100 reconstruções em C++ de consultas de cena, áudio, animação e comandos de desenho. Cada função passou em 2.000 comparações. No PC, a soma dos tempos por chamada caiu 47,3% com peso igual por rotina.

- O atalho do Aquário desliga a neblina de distância e a névoa junto ao chão da vila. O passe da água conserva a profundidade do terreno quando a cópia da cor inclui uma limpeza de cor.

- O volume HDMI do NieR tem um perfil próprio no Aquário. No 132, o perfil guarda +9 dB nos seis canais do jogo.

- O Aquário preserva a muralha distante da vila. O mixer entrega a música com menos cortes e o renderizador reduz as esperas entre quadros. O novo banco de comparação registra FPS e tempos de apresentação na saída HDMI.

- Onze reconstruções aceleram a decodificação, a reamostragem e a filtragem do áudio, o buffer circular, as consultas de colisão e a animação por chaves de rotação. Cada rotina foi comparada 2.000 vezes com a tradução do original.

- Vila em cores com terreno, pedras, ponte e caixa de correio visíveis. Corrigidos os predicados do filtro HSV, as constantes de material da GPU, a declaração de vértices e a profundidade no passe de água.
- No Aquário Vulkan, as texturas compatíveis usam os mipmaps do jogo e uma representação mais compacta para a cor. A busca de nomes, a busca de material, a mistura de áudio e o produto de matrizes têm reconstruções nativas verificadas.

- Aquário Vulkan libera texturas, cópias de gama e índices do cenário anterior. A entrada na vila passou da cutscene ao diálogo e ao menu do personagem.
- O port aplica as limpezas de cor e profundidade na ordem do jogo, incluindo a leitura de um mapa de sombra antes do primeiro desenho. O lançador do Aquário usa as sombras do jogo.
- A apresentação interpreta o estado 94 do XDK. O diálogo de Yonah passou de 15,0 a 16,9 quadros/s na comparação da bancada. A medição detalhada de CPU por desenho continua disponível no laboratório.

## 2026-11-07

- Fechamento da rodada: lotes 19 e 20 de bibliotecas do X1, lançador com pasta de save gravável, estado final do renderizador e das 5 rodadas no Mali-450 (lógica a 100% do tempo real; 3D no aparelho pendente da criação do save). HANDOFF com próximos passos.
- Lote 18: templates de leitura de bit de campo, endereço de objeto global, valor limitado e item de lista, e a variante de 144 bytes do template de pool; 101 instâncias provadas.
- Lote 17: lotes 17 e 18 de bibliotecas do X1 (saídas PCM, seletores, provas também em ARM64/QEMU). O comparador agora intercepta exit/abort do runtime durante as execuções.
- Lote 16: mais templates de construtor, encaminhamento e busca (com deslocamentos do rlwinm extraídos por instância) e lote 16 de bibliotecas do X1. HANDOFF reescrito com o estado da rodada.
- GAMEPLAY NO PC com o renderizador GLES2 próprio: abertura do prólogo (cidade em ruínas sob neve) e controle do personagem com HUD e tutorial. Lote 15 de reconstrução (mais templates de ciclo de vida de objetos) e lotes 7–14 de bibliotecas do X1 (CRT numérico, trigonometria, áudio PCM/ADPCM/mixagem).
- Lote 14: templates de construtor e destrutor C++ (destrutor com delete, com alocador global e construtor com base). Das 152 instâncias localizadas, contam só as que executaram em ao menos 500 tentativas sem falha. Comparador com limite de tempo por execução e tratamento de divisão por zero. Lotes 5 e 6 de áudio do X1 (PCM, ADPCM, filtro, filas).
- Lote 13 e lote 4 de bibliotecas: template de inicialização do pool a partir do armazenamento (29 instâncias provadas) e funções numéricas do CRT. Inventário na 4ª rodada: 22.441 entradas, com os stubs cujo endereço é montado no código.
- Lote 12: o template de devolução ao pool (tira da lista em uso e empilha na lista livre) e suas 42 instâncias, cada uma provada pelo comparador. 239 funções verificadas.
- Lote 11: o template de pool (lista livre + lista em uso) foi isolado num cabeçalho; um localizador por estrutura de instruções achou 33 instâncias adicionais, cada uma provada pelo comparador. 196 funções verificadas.
- Lote 10 e lote 3 de bibliotecas: mais 5 pools de objetos (com as duas ordens de atualização do compilador), objeto estático local, e funções do XDK (último erro, timeout NT, troca atômica, filtro de exceção).
- Lote 9: listas duplamente ligadas, inicialização de pools, checagens de vetor e outro gerador aleatório. O comparador agora injeta NaN, infinitos e zero com sinal, e a função de chance foi corrigida para a semântica exata do PowerPC com NaN.
- Lote 8: acessores dos 3 slots (estado, flags, dados, double com fallback), fases da máquina de estados e pedido assíncrono. 129 funções verificadas.
- Lote 7 e lote 2 de bibliotecas: luaO_int2fb, luaO_log2, luaO_rawequalObj, luaC_link e lua_sethook do Lua 5.1; construtores; funções de string ASCII/UTF-16, comparação e busca do CRT.
- Lote 6: API do Lua 5.1 embutido no jogo (index2adr, settop, xmove, pushnil/number/boolean/lightuserdata, typename, luaL_findstring, leitor de string) e comparações de valores de script. O gerador de entradas agora trata faixas que atravessam o zero.
- Lote 5 e primeiro lote da frente de bibliotecas: pools de objetos, testes de campo de bits, acessores, e memcpy/memset/strings UTF-16 do CRT (as que passaram no comparador atual).
- Lote 4 da reconstrução: basename de caminhos, estados e flags de objeto, canais de interpolação (valor, alvo, duração). 53 funções verificadas.
- No PC, com o renderizador GLES2: logos, vídeo de abertura inteiro, tela de título, aviso de save, New Game, escolha de dificuldade e confirmação passam com imagem correta. O nome do herói, que travava no teclado do sistema, agora recebe "Nier" por padrão.
- No Mali-450 (.164): logos e vídeo com imagem correta; todos os shaders compilam e linkam na Mali, nenhum desenho pulado, sem erro de GL, 368–389 MB de RAM.
- Áudio provado no PC: música da abertura/título e efeitos de menu com sinal real. A thread de áudio caiu de 47 s para 0,4 s de CPU por minuto.
- Controles (14 botões, 4 eixos, 2 gatilhos), SELECT+START e saves persistentes provados no PC e no ARM64.
- Lotes 2 e 3 da reconstrução: construtores, cálculo de tiles da EDRAM, listas paginadas de menu, ordenação por nome, tabelas por máscara. 37 funções verificadas; o comparador roda tudo em fatias paralelas em cerca de 30 s.
- Executável ARM64 rodou no Mali-450 (.164): abriu e leu os dois CPK, 56 trocas de quadro por segundo com GPU nula, ~357 MiB de memória, 61→63 °C.
- Esqueleto do renderizador GLES2 próprio (MIT): thread dona do contexto, render interno 854x480, mipmaps em texturas estáticas, decodificação Xenos e ganchos nos 6 pontos do D3D.
- Primeira imagem do jogo no PC com o renderizador GLES2 próprio: logo da CRIWARE, abertura da SQUARE ENIX e partículas da tela de título.
- Lote de reconstrução: `rand()` do CRT e as funções de chance e faixa aleatória do jogo, interruptores com notificação virtual, inicialização de limites e histórico de 8 posições. 14 funções verificadas.
- Reconstruída e verificada a espera ativa da CPU pela GPU do D3D (`0x82579D50`), a função mais quente do boot. No port, a pausa dela cede o núcleo em vez de girar.
- Comparador agora cobre chamadas virtuais: destinos falsos registram alvo e argumentos, e a sequência de chamadas também é comparada. 4 funções verificadas.
- Primeiras 3 funções com decompilação verificada (204 bytes), provadas pelo novo comparador `tools/verify`: a reconstrução roda contra a tradução do original em 2.000 estados aleatórios. Teste de mutação confirmou que o comparador reprova erro de comparação, de limite e de deslocamento.
- Boot no PC provado: o jogo abre e lê `LAYER1.CPK`/`LAYER2.CPK`, roda o laço principal com mais de 900 trocas de quadro em 20 s e não deixa import pendente. O passo de tempo da lógica vem do relógio real (`mftb`), e a soma bate com o tempo de parede em 0,007%.
- Executável ARM64 do NieR compilado com a toolchain NextOS, sem avisos.
- Shaders: 573 programas distintos, 482 já traduzidos e compilados em ESSL 100 (84%); limite medido da Mali-450 de 256 vec4, e nenhum shader usa mais de 17 constantes.
- Extraído o ISO (XGD2) e identificado o `default.xex`: SHA-256 `f375d506…`, Title ID `535107E8`, Media ID `507D2720`, entrada `0x8255CEA0`, XDK D3D 2.0.9328. Imagem PE decifrada fixada por hash.
- Referência externa de timing: Xbox 360 original apresenta 30 quadros distintos/s; RGH destravado e FPS Boost rodam a 60. A trava de 30 é de apresentação (`0x8256BB90`).
- Inventário declarado completo: 22.411 funções, 5.372.176 bytes, conferido byte a byte contra o `.text` e o `PSFD00`. A porcentagem de decompilação verificada passa a ser medida (0% no início).
- Mapa D3D do NieR (XDK 9328): desenho, resolve, troca e texturas localizados. O jogo tem vsync adaptativo em `0x825A6F48`: escolhe 60, 30 ou 15 a cada quadro pelo tempo medido de desenho e lógica; a trava de 30 vem dessa escolha.
- Inventário inicial importado: 22.165 entradas (180 imports), 5.365.100 bytes exclusivos, todas `recompiled`. Ainda parcial: 257 limites compartilhados ou inferidos aguardam revisão, então a porcentagem global segue sem denominador.
- Codegen ReXGlue do NieR: 21.985 funções e 180 imports traduzidos sem avisos; 248 tabelas de salto (243 pelo analisador padrão, 5 pelo detector simulado adaptado do Rayman). Código gerado fica privado.
- Equipe de três terminais iniciada: CPU/recompilação ARM64, renderização GLES2 Mali-450 e coordenação.
- Recebido `NieR (USA, Europe) (En).7z`, SHA-256 `f6a8c194708482d2fd8fa70520b6a5e8dd38b87d016a1c1099cf40d7ac80bc67`; integridade do arquivo aprovada pelo 7-Zip.
- Escrito o plano detalhado de decompilação, runtime, renderização GLES2, gameplay, desempenho e ampliação de cobertura.
- Fixadas as referências aprovadas de DMC3 HD 1.0.1, Rayman, Black e Genma Onimusha, com limites de reaproveitamento.
- Atualizados README, handoff e painel com o marco de recebimento. ISO/XEX ainda não extraídos; inventário e porcentagem de decompilação continuam sem medição.

## 2026-11-06

- Criado o projeto público do NieR original de Xbox 360.
- Preparados o plano de reaproveitamento dos nossos ports e os marcos de execução, renderização e desempenho.
- Implementado acompanhamento por funções e bytes, gráficos SVG e histórico diário, com validação no CI.
- Executável aguardando conclusão do download; inventário, decompilação, build e gameplay ainda não iniciados.
