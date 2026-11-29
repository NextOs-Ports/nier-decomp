# Som e tempo de quadro na vila do Aquário

Em 28/11/2026, o plano de vídeo efetivamente exibido pelo Aquário mostrou uma faixa azul-acinzentada na frente dos arcos. Na mesma partida, o monitor estéreo da saída HDMI registrou 331 intervalos internos de silêncio com pelo menos 1 ms. Somaram 2,555 s em 11,829 s de música. O maior durou 37,33 ms. O executável instalado nessa coleta tinha SHA-256 `ac23814b58b1e3dcf83806189a48143989a66fe07d2bf470585f9759eaa8c83c`.

O teste controlado carregou uma cópia do slot da vila. Foram 21,18% de amostras estéreo zeradas na primeira coleta, com fila de 20 pacotes de 256 amostras a 48 kHz. Ampliar a capacidade para 64 pacotes produziu 24,80% na segunda coleta. Os contadores dos dois lados do driver mostraram que o jogo envia pacotes inteiramente zerados. O mixer recebe uma indicação explícita de silêncio através de `824B5F20`. O sinal dos dois lados de cada corte tem continuidade compatível com uma amostra musical adjacente.

## Reconstruções

- O decodificador de blocos de 32 amostras `8250B078` preserva a ordem dos arredondamentos das duas amostras de histórico. O reamostrador `824FF5C0` preserva a fase, as chamadas virtuais ao fornecedor de amostras, os canais inativos e os valores excepcionais.
- A consulta espacial `825C3C20` percorre as células de colisão no plano X/Z e testa o segmento contra as caixas. `825BDD28` testa o triângulo. `825BF150` localiza a face mais próxima, com suporte a malhas transformadas e raios coplanares.
- As operações `8250C918`, `8250CA88` e `8250CBE0` reservam, devolvem e desfazem trechos contíguos do buffer circular de áudio.

O filtro de duas ordens por canal em `824FFB30`, a busca de chave de animação em `8218D120` e a interpolação de rotação em `8218D330` também foram reconstruídos. As nove linhas de reverberação de `824F5EF0` chamam diretamente o passo nativo de `824F5E40`.

Cada uma das onze funções novas passou em 2.000 comparações contra o executável original. As amostras incluem reservas que passam pelo fim do anel, canais múltiplos e consultas de colisão com limites e transformações. Os recibos versionados incluem os tempos do comparador no PC.

O acervo privado está em `Xbox-360/NieR-Xbox360/provas/som-agua-fps-20261128/` no HD de projetos. O quadro HDMI e a amostra de áudio da partida original ficam na pasta `antes/`.


## Prova na saída HDMI

O controle de comparação usa o código de `0ed60f98`, com duas sondas de laboratório para marcar as trocas de tela e manter o analógico pressionado por tempo de relógio. Cada versão carregou uma cópia do mesmo slot. A câmera da caixa de correio ficou parada entre 65 e 75 segundos. A janela de caminhada, giro e ação vai de 76 a 150 segundos. A trajetória termina em posições ligeiramente diferentes conforme a versão. A captura de áudio usa o monitor estéreo da saída física a 48 kHz.

| Medida | Base | Versão instalada com cache de produção |
| --- | ---: | ---: |
| FPS na caixa de correio | 15,01 | 17,28 |
| FPS na caminhada de 74 s | 18,34 | 20,20 |
| Intervalo mediano entre quadros | 50,06 ms | 50,04 ms |
| Percentil 99 do intervalo | 100,16 ms | 100,11 ms |
| Intervalos acima de 100,5 ms | 12 | 7 |
| Maior intervalo | 283,62 ms | 200,41 ms |
| Intervalos internos de silêncio de pelo menos 1 ms | 283 em 11,23 s | 6 em 11,15 s |
| Silêncio interno acumulado | 2.202,67 ms | 32,48 ms |

O relógio do jogo acompanhou o monotônico nas amostras de controle. O FPS da tabela conta apresentações no plano DRM ativo. Para repetir o cálculo, use `tools/nextos/medir_fluidez.py frames.csv som.wav --start 76 --end 150`. A medição do banco de replay aparece separada nos recibos privados.

O jogo pode solicitar três vblanks quando a cena pesa. No lançador Vulkan do Aquário, o teto de dois vblanks permite apresentar mais cedo um quadro já pronto. As solicitações de áudio recebem um intervalo mínimo sob controle do relógio monotônico, com margem para o pacote original de 256 amostras. A prioridade Linux é ajustada apenas na thread do mixer do jogo.

## Cenário, CPU e armazenamento

O corte fixo a 80 unidades fazia desaparecer a muralha e parte do morro atrás do rio. O renderizador agora considera o tamanho projetado das caixas distantes. No quadro preservado da vila, o cenário corrigido reproduziu pixel a pixel a referência com a geometria completa. A comparação com o corte anterior mudou 11.100 dos 230.400 pixels em mais de três níveis em pelo menos um canal. O teste adicional comparou 100.000 projeções com os oito cantos da caixa.

A captura de vértices reutiliza índices cuja origem foi conferida byte a byte. Conversões de vértices, caixas e dados dos ossos acompanham a vida do buffer. Os atributos intercalados usam cópias de largura conhecida. A compilação entre módulos inclui a parte reconstruída e o renderizador. O backend Vulkan reaproveita o estágio já convertido durante o link e agrupa a escrita de uniformes contíguos. O quadro do rio e o de combate produziram imagens idênticas no A/B do banco de constantes.

Em uma coleta a thread dos comandos da GPU fez mais de um milhão de chamadas para ceder a CPU. A fila vazia agora dorme no evento já sinalizado por submissão, trabalho do host e encerramento. O anel do guest mantém a leitura do contador e seu watchdog de cinco segundos. Uma gravação de 3,39 MB do cache de pipelines chegou a ocupar a thread gráfica por 126 ms. A substituição do arquivo agora ocorre numa thread separada com renomeação atômica. Leituras da mídia também variam. Uma leitura de 32 KiB em `layer1.cpk` levou 1,74 s na bancada.

O comparador AArch64 executou os mesmos cálculos contra as traduções ARM na camada QEMU do PC. Das 9.750 tentativas de 13 rotinas, 9.749 executaram dos dois lados com resultados iguais. Uma entrada inválida falhou nos dois lados. A compactação de constantes preservou a fonte, o mapa e o resultado em 172 variantes de shader. O conjunto de testes GLES2 conferiu os níveis resolvidos, os vínculos de vértice e alfa de 256 valores. Os arquivos do jogo e os executáveis comerciais ficam fora do Git.

## Build reproduzível do Aquário

Na configuração ARM64 Vulkan existente, use `-mcpu=cortex-a35`, `NIER_THINLTO=ON`, o tradutor Xenos privado compatível e a SDL do sysroot NextOS. O link usa lld com até quatro tarefas. Quando disponível, `llvm-ifs` gera na pasta de build a interface de link do próprio carregador Vulkan do sysroot. No aparelho o ELF continua carregando `libvulkan.so.1`. O SDK compartilhado de referência permanece no seu estado original. O CMake prepara a alteração da espera no diretório privado do plugin.


## Entrega conferida no 132

O atalho do frontend abriu `/storage/roms/ports/nier-vk/nier` com os quatro parâmetros do lançador. A imagem foi capturada diretamente do plano de exibição. O slot de gameplay da vila manteve o SHA-256 `b674e8c247703089486654575046c0c3e0f5aff0a1003ea8ad045f1b801486c1`. O prólogo com um perfil de testes avançou pela abertura nevada até o letreiro “2049”. A prova desta rodada cobre a abertura e a vila salva.

| Componente | SHA-256 instalado |
| --- | --- |
| Jogo | `8bb0998b220b81d0e499f654374fa47f7bc60a32d95316e1057f2756d5b92542` |
| Plugin de GPU | `e7a5cb507d2a598e0889402afa62c6a3a55066f302d30f1e297b2c0c2206767e` |
| Lançador | `0eb9bf74c80ff2bf159ec98fbf22c02c8a40dced541f5bba973731ae38475621` |

O ELF tem Build ID `ee97e63ed2e273dc1965e17e0a0e942708c3248d`. O link confirmou 3.229 substituições e quatro implementações internas de funções interceptadas. A recompilação incremental reproduziu os binários instalados byte a byte. A cópia anterior está em `nier-vk/rollback-fps-som-8bb0998b220b`. O arquivo de pipelines foi combinado no próprio driver do Aquário. Um módulo SPIR-V ausente foi acrescentado ao cache local.

Antes de combinar os caches, outra passagem com o mesmo executável instalado atingiu 20,15 FPS e teve uma pausa de 400,68 ms. Na passagem final o maior intervalo foi 200,41 ms. O percentil 95 ficou em 67,11 ms na base e 67,68 ms na passagem final. A variação de carregamento e a taxa em outras áreas continuam relevantes para as próximas medições.

No acervo, `antes/print-132.png` é o quadro original da partida. `depois/arcos-no-132.png` mostra as mesmas ruínas por um ângulo diferente. `depois/comparacao-muralha.png` compara o mesmo quadro gravado. `entrega/` contém o pacote e seus hashes. `simbolos/` contém os ELF correspondentes para simbolização. Os tempos de quadro e as gravações ficam em `medicoes/`.

## Ajuste de volume e nova captura na partida do jogador

Na partida aberta no 132, o fluxo de seis canais do processo `nier` passou de 0,00 para +3,00 dB em cada canal. O identificador de restauração passou a ser `sink-input-by-application-id:nier-x360`. Uma conexão de reprodução silenciosa aberta com o mesmo identificador recuperou +3,00 dB durante a partida. Felipe continuou percebendo o som baixo. Com o aparelho de volta ao menu, o ganho do perfil passou a +9,00 dB. Uma segunda conexão de PCM silencioso, com o mesmo mapa de seis canais do jogo, recuperou +9,00 dB nos seis canais. O HDMI e o controle Master estavam em 100%. O lançador instalado fornece esse identificador ao PulseAudio nas próximas aberturas e tem SHA-256 `c25c98c9591ed77b1d782866ebffec8fc5a82e5176b75fdef25a074be74c3ac2`.

A captura física `provas/agua-132-20261128-223523.png` mostra uma faixa azul-acinzentada passando à frente do personagem e sobre o gramado, na altura da caixa de correio. O defeito de sobreposição continua reproduzível com a muralha já visível.
