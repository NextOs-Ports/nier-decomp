# NieR de Xbox 360 na vila, Aquário Vulkan

O executável anterior veio de `fb8a905` e tinha SHA-256 `f800c41d93a2923e7cfd285dd22934070b603362646e67b0491d971c612ef2d4`. No relato do jogador, o console do jogo terminou dentro de `A_CENTER_VILLAGE_01`, no evento `EID_0100_A0010`. O maior intervalo entre envios foi de 12,9 s. O renderizador mantinha 287 texturas antes de carregar a vila e chegou a 398. O diário do kernel do boot anterior estava indisponível. A causa do congelamento de todo o sistema permanece indeterminada.

## Reprodução física

A bancada executou o renderizador Vulkan a 640×360 na Mali-G31. A captura veio do buffer de apresentação, com a saída para a TV suspensa e áudio silenciado. Uma cópia privada do arquivo de dados redirecionou um callback do prólogo para a transição original. Uma rodada fez isso no fim da primeira cinemática e outra na entrada dela. O mapa, o evento da vila e o diálogo permaneceram os originais. As rodadas usaram um perfil de laboratório e corte no processo em até 272 s.

Com o descarte dos recursos sem uso, a tela de carga chegou a quatro texturas. O evento abriu dentro da casa de Yonah. O diálogo avançou e apareceram o comando de conversar e o menu com a missão de procurar Popola. O teste cobre essa transição e a resposta aos controles. O percurso integral de combate da partida do jogador levou cerca de 15 minutos e foi encurtado para a bancada.

## Cor, profundidade e FPS

O quadro capturado no prólogo contém uma limpeza de profundidade imediatamente seguida da leitura do mapa de sombra, sem nenhum desenho intermediário. O renderizador agora aplica essa limpeza também nesse caminho, respeita o Z que o jogo envia e preserva as cores e os retângulos de limpezas consecutivas. O teste de regressão confere pixels e profundidade com dois retângulos diferentes e um alvo alocado na primeira leitura. A comparação de um mesmo quadro nevado com as sombras ligadas e desligadas produziu pixels idênticos na área de 640×360 na build anterior a esse ajuste. O mesmo quadro de diagnóstico, no formato antigo que assume Z inicial 1, também ficou idêntico com o renderizador final. O aviso de mapa substituído por branco desapareceu. A causa visual do branco excessivo relatado permanece aberta.

O código original em `0x8257A7EC` e na sequência anterior converte o estado de apresentação 4 em três vblanks. A ponte de tela aguardava quatro. Para medir, usamos as amostras de apresentação na mesma fala de Yonah entre 145 e 168 segundos, antes dos comandos de avanço. O tempo de cada amostra foi interpolado entre os marcadores monotônicos do log. Na build intermediária com o cache corrigido e a cadência antiga, as quatro amostras foram 15,0 FPS. Na versão final, foram 16,7, 17,3, 16,7 e 17,0 FPS. As medianas foram 15,0 e 16,85 FPS. As mudanças de sombras, cadência e custo de diagnóstico foram medidas em conjunto.

## Identidade e acervo

- Executável validado SHA-256 `5a3493ab66e228667b42107be0295184d25308de7cc6df376e898cf560382ea7`.
- Lançador SHA-256 `e4b0d6ec39094e1ce839ee54c64bd8dcea166b3cf21dd35bff4b7d01e0024619`.
- O link ARM64 conferiu 3.214 substituições e quatro backends. O teste GLES de resolve também verificou a ordem das limpezas de cor e Z.
- Acervo privado em `Xbox-360/NieR-Xbox360/provas/vila-20261128/` no HD de projetos. Contém os logs originais, as capturas do diálogo e do menu, as séries de memória, o script da comparação e o quadro de diagnóstico.
