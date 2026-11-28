# Som e tempo de quadro na vila do Aquário

Em 28/11/2026, o plano de vídeo efetivamente exibido pelo Aquário mostrou uma faixa azul-acinzentada na frente dos arcos. Na mesma partida, o monitor estéreo da saída HDMI registrou 331 intervalos internos de silêncio com pelo menos 1 ms. Somaram 2,555 s em 11,829 s de música. O maior durou 37,33 ms. O executável instalado nessa coleta tinha SHA-256 `ac23814b58b1e3dcf83806189a48143989a66fe07d2bf470585f9759eaa8c83c`.

O teste controlado carregou uma cópia do slot da vila. Foram 21,18% de amostras estéreo zeradas na primeira coleta, com fila de 20 pacotes de 256 amostras a 48 kHz. Ampliar a capacidade para 64 pacotes produziu 24,80% na segunda coleta. Os contadores dos dois lados do driver mostraram que o jogo envia pacotes inteiramente zerados. O mixer recebe uma indicação explícita de silêncio através de `824B5F20`. O sinal dos dois lados de cada corte tem continuidade compatível com uma amostra musical adjacente.

## Reconstruções

- O decodificador de blocos de 32 amostras `8250B078` preserva a ordem dos arredondamentos das duas amostras de histórico. O reamostrador `824FF5C0` preserva a fase, as chamadas virtuais ao fornecedor de amostras, os canais inativos e os valores excepcionais.
- A consulta espacial `825C3C20` percorre as células de colisão no plano X/Z e testa o segmento contra as caixas. `825BDD28` testa o triângulo. `825BF150` localiza a face mais próxima, com suporte a malhas transformadas e raios coplanares.
- As operações `8250C918`, `8250CA88` e `8250CBE0` reservam, devolvem e desfazem trechos contíguos do buffer circular de áudio.

Cada uma das oito funções passou em 2.000 comparações contra o executável original. As amostras incluem reservas que passam pelo fim do anel, canais múltiplos e consultas de colisão com limites e transformações. Os recibos versionados incluem os tempos do comparador no PC.

O acervo privado está em `Xbox-360/NieR-Xbox360/provas/som-agua-fps-20261128/` no HD de projetos. O quadro HDMI e a amostra de áudio da partida original ficam na pasta `antes/`.
