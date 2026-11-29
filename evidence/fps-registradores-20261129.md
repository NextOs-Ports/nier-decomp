# FPS da vila no Aquário em 29/11/2026

## Onde estava o tempo

O rastreio do escalonador mostrou a thread de lógica como caminho crítico, com cerca de 80% de um núcleo e 12% de espera por vaga. Os lotes anteriores reduziam funções isoladas. O código traduzido guardava todos os registradores do Xbox em memória.

## O que mudou

- Registradores do guest em variáveis locais, nas 22.261 funções geradas. Os blocos `finally` do jogo recebem o quadro do dono em r12 também na saída normal; `tools/recomp/funclet_r12.py` preserva essa passagem depois da geração.
- PGO com perfil colhido na vila no próprio Aquário.
- Estado por desenho copiado só no que a reprodução lê, conferência rotativa de buffers parados e limpezas a cada 32 quadros.
- Vértices idênticos soldados nos índices. Os personagens tinham 57.731 vértices, dos quais 21.623 únicos. O nível de detalhe do personagem é escolhido pelo erro projetado, com limite de 0,7 pixel.
- Sombra dinâmica em quadros alternados.
- SPIR-V lido para a memória na abertura e criação de programas limitada a cerca de 12 ms por quadro.
- Pacotes de GPU originais não são montados nos desenhos (`NIER_BYPASS_PM4=1`).
- Prioridade comum por papel de thread e governador `performance` só durante o jogo.

## Medições no Aquário 132

Uma abertura por linha, mesmo save e roteiro, GPU em 400 MHz, resolução interna 640×360. A bancada roda sem tela, com o menu pausado e o som mudo.

| Versão (bancada) | 66–75 s | 75–85 s | Giro 85–90 s | 90–99 s |
|---|---:|---:|---:|---:|
| Anterior (`30347049`) | 19,22 | 20,13 | 17,26 | 20,64 |
| Registradores locais | 23,36 | 22,98 | 19,27 | 24,27 |
| + PGO | 24,51 | 23,80 | 19,80 | 24,50 |
| + solda, LOD, sombra alternada, captura | 26,43 | 25,47 | 19,67 | 26,85 |
| Prioridades finais | 27,33 | 26,70 | 22,13 | 27,88 |
| + desvio dos pacotes originais | 28,06 | 27,35 | 23,52 | 28,00 |

Pelo menu, com a TV e o som reais, duas aberturas da versão instalada: 25,69 / 25,30 / 19,45 / 29,96 e 25,48 / 23,96 / 20,58 / 22,77. O vigia de SELECT+START da ROM ficou pausado na janela, como acontece quando há controle ligado. Sem controle, ele varre `/proc` a cada 80 ms e ocupou de 30% a 43% de um núcleo. A última medida anterior pelo HDMI foi 17,61 FPS na caminhada e 13,30 no giro. O giro segue abaixo de 25 FPS. A variação entre aberturas chega a cerca de 1,5 FPS na caminhada e mais no trecho final.

## Som

Cortes de pelo menos 1 ms em cerca de 22 s do fluxo do jogo: 2 sem política de threads, 224 com a lógica em tempo real (reprovado e fora do lançador) e 3 a 5 com a política final. Uma das amostras da política final teve um corte de 133 ms.

## Conferência

`825C3C20`, a única função de jogo alterada, teve 2.000 comparações iguais. No quadro da vila, a soldagem de vértices deu PSNR 106 dB. Com o LOD do personagem, 42,8 dB, diferença concentrada no personagem. A sombra alternada não mudou o quadro de teste. As capturas pelo menu cobrem seleção de save, carregamento, caminhada e giro. O save ficou idêntico após cada prova. O restante do jogo não foi percorrido.

O descarte por oclusão existe (`NIER_OCCLUSION=1`) e fica desligado: rendeu 0,4 ms na vila. Executável instalado: SHA-256 `80f40f54c57f1c4acee980037addeb5103a9dbfcbe6fa45eb63770247b1d1ac6`. Registros no acervo privado em `Xbox-360/NieR-Xbox360/provas/fps-registradores-20261129/`.
