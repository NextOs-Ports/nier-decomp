# Giro da câmera na vila do Aquário

O giro expôs materiais que a câmera ainda não havia mostrado naquela sessão. Na versão do lote 15, a criação de dez pipelines Vulkan acima de 10 ms consumiu ao todo 1.605 ms na thread de renderização entre o movimento do analógico e o ataque. O quadro mais lento ficou 1.151 ms na tela.

O renderizador agora guarda as combinações observadas de estágios SPIR-V, descritores, atributos, anexos e estado fixo. Na abertura seguinte ele cria pipelines a partir dos binários conferidos para aquele driver. Dá preferência às combinações descobertas por último e verifica o orçamento de seis segundos antes de iniciar cada criação. Materiais inéditos entram pelo caminho normal de desenho. O link também pode pular a análise de LOD quando o shader não contém a instrução correspondente.

## Medição no HDMI

Uma abertura por condição, com o mesmo save copiado, resolução, atalho de teste, cache inicial do driver e roteiro. O analógico direito ficou acionado por 2,9 s a partir do segundo 85. A coluna do giro usa os intervalos entre trocas do plano DRM depois do quadro do comando até o quadro do ataque, no segundo 90. A caminhada vai do primeiro movimento, no segundo 75, até o comando de giro. O percentual de velocidade da lógica do jogo não foi medido. [Referência do Xbox 360 original](identity-20261107.md)

| Versão | Quadros no giro | FPS no giro | P95 (ms) | Pior intervalo (ms) | Intervalos > 100,5 ms | FPS na caminhada |
|---|---:|---:|---:|---:|---:|---:|
| Lote 15 | 46 | 9,25 | 425,41 | 1151,14 | 7 | 17,42 |
| Nova versão, primeiro giro | 49 | 9,79 | 434,14 | 533,89 | 7 | 17,21 |
| Nova versão, giro preparado | 67 | 13,30 | 231,98 | 383,72 | 7 | 17,61 |

Na execução com preparação, o driver da Mali-G31 criou 146 pipelines conhecidos em 5,575 s na abertura. Durante o giro, 0 criações restantes excederam 10 ms, com soma de 0,00 ms. O teste em PC repetiu um quadro capturado na vila. A imagem dos 106 pipelines preparados coincidiu byte a byte com a referência anterior e com a imagem gerada após descartar um arquivo de preparação truncado.

O executável anterior tem SHA-256 `4e9d13a38712b7ff4f52ab65f2488ef2b905dd6e4cd9113b10567f5b5cbc5b75`. O novo tem SHA-256 `30347049e6d45ed53f5fac11fe4954f1a9650f9cbfb844266338090575c6b000`. Os registros de entrada, tempos de apresentação e capturas ficam no acervo privado em `Xbox-360/NieR-Xbox360/provas/giro-camera-20261129/`.
