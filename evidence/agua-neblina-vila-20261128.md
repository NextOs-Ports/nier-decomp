# Margem do rio e neblina da vila no Aquário

O atalho do Aquário desliga a curva de neblina de 22 materiais identificados na captura da vila. A névoa que se desloca sobre a grama usa um lote de partículas separado. No quadro da encosta, o comando 244 desenhava 256 quadriláteros. Retirar apenas esse comando produziu exatamente a mesma imagem que o filtro de partículas da versão final, com a mesma configuração de neblina de distância. O filtro confere os shaders, o atlas, a tinta e as coordenadas de todos os vértices do lote para preservar os demais efeitos.

## Comparação na Mali-G31

O banco do Aquário reproduziu dois quadros gravados do save, a 640×360. A ordem foi efeito original, desligado, desligado, original. Cada execução aqueceu as texturas e os shaders antes das janelas de medição. Os números abaixo são da última janela de três segundos de cada execução, com CPU e GPU em paralelo. Medem o custo do quadro gravado. A partida em movimento também executa lógica, streaming e áudio. [Identidade e referência de timing do jogo](identity-20261107.md)

| Quadro | Original | Sem neblina |
| --- | --- | --- |
| Caixa de correio e rio | 47,8 e 47,8 ms, 20,9 FPS | 38,5 e 38,4 ms, 26,0 FPS |
| Encosta | 38,2 e 38,3 ms, 26,2 e 26,1 FPS | 32,2 e 31,9 ms, 31,1 e 31,3 FPS |

## Faixa de água

O quadro original da caixa de correio contém uma cópia da cor, uma cópia da profundidade e uma limpeza apenas de cor antes dos desenhos da água. Para reproduzir a falha, incorporamos a limpeza de cor à primeira cópia. A versão anterior trocava o framebuffer inteiro e perdia a profundidade do terreno. Aparecia uma faixa de rio por cima da margem. A correção conserva a profundidade na superfície de origem e impede que essa operação seja redirecionada para um alvo com profundidade própria.

O teste de regressão cobre a cópia com limpeza de cor, o caso em que o jogo também pede limpeza da profundidade e o destino reduzido. Na Mali-G31, o quadro com limpeza combinada da versão anterior teve SHA-256 `b6f4f9f7716cabb1cb77f5d65f5c807b79d025094ed0d4b6a400586f963009f7`. No executável de replay corrigido, os quadros com limpeza combinada e separada foram idênticos por comparação binária, ambos com SHA-256 `964d4fc967b5dfd13be11cf25118d8e8621dcb93f0821ec88733da58a298dc3c`. A ocorrência espontânea relatada pelo jogador tem um print, sem a sequência original de comandos. Felipe confirmou a aparência correta da água e a retirada da neblina na vila.

O acervo privado fica em `Xbox-360/NieR-Xbox360/provas/agua-neblina-20261128/`. As capturas e os comandos gravados do jogo ficam nesse acervo. O executável final ARM64 tem SHA-256 `845d870003593c50f611e1daf2c239039e8b5f6a9871cf87732c0b56deae9163`. O lançador tem SHA-256 `5c71e1dbfbc0772afc34001a3626ddcdc48c07f723386888b84d99406904dff8`.
