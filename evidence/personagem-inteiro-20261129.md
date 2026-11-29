# Corpo inteiro e espada na vila

A captura da encosta mostra o protagonista de perfil com a espada desembainhada. Ao omitir grupos de desenho na reprodução, foi possível identificar as superfícies da pele e do tronco, o cabelo, a roupa, as botas e a arma. A gravação do jogo original serve de referência para a aparência geral. A comparação direta das mudanças usa o mesmo quadro do port antes e depois. [Gravação de referência](https://archive.org/details/vf_nier_ql_3500)

## Iluminação e textura

Em CTX1, depois da troca de endianness do fetch, os endpoints de 16 bits têm vermelho no byte alto e verde no baixo. O decodificador do port trocava os eixos do relevo. A correção vale para todos os materiais que usam o formato. O teste de regressão usa dois endpoints assimétricos e os quatro índices de interpolação. [Decodificador CTX1 do Xenia](https://github.com/xenia-project/xenia/blob/master/src/xenia/gpu/shaders/texture_load_ctx1.cs.xesl)

A personalização no Vulkan se limita a três pares de shaders observados nos desenhos do personagem e do equipamento. A difusa T7 mantém a textura original. A mistura de 60% com a raiz quadrada de seu RGB linear deixa os detalhes escuros mais visíveis sob a iluminação da cena. Abaixo da largura interna de 1280, a amostra usa um viés de −0,5 mip. O ajuste reaproveita a leitura de cor do material. O shader original segue calculando iluminação, recorte, brilho e composição HDR. A medição usa 640×360 de resolução interna. Os NPCs podem usar outros materiais.

## Prova no Aquário 132

O banco Vulkan repetiu o quadro gravado da encosta em ordem anterior, nova, nova, anterior. A última janela de cada execução mediu 31,8 e 32,4 ms por quadro na versão anterior e 31,8 e 31,9 ms na nova, com 31,4 FPS nas duas medições da nova. Os valores representam a reprodução deste quadro. A compilação para ARM64 inclui as 100 reconstruções anteriores e confirmou todas as 3.329 substituições e os quatro backends de hooks.

O acervo privado guarda os quadros completos, o recorte de corpo inteiro ampliado 2× com o mesmo filtro nos dois lados e os logs em `Xbox-360/NieR-Xbox360/provas/corpo-inteiro-20261129/`. O executável tem SHA-256 `c8cff56ef4654baeacc3f2f0900172bf5a9ccb9d26c56cd28dfbc078b6fd0f83`.

A versão com a alteração visual carregou a cópia do slot na vila, registrou imagem pela saída do jogo e voltou ao menu. A instalação preservou o SHA-256 do slot do jogador e guardou o executável anterior em `nier-vk/rollback-corpo-6a80cc6b2fa6/`.
