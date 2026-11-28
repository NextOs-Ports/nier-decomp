# Cor, texturas e desempenho na vila de NieR

A investigação começou com a build `9b12696` e o primeiro save jogável da vila. A referência usa o NieR de 2010 para Xbox 360, Title ID `535107E8`. Os testes no Aquário Vulkan usaram cópias privadas do slot, o renderizador a 640×360, áudio silenciado e captura do buffer entregue à apresentação. No teste de movimento o controle virtual girou a câmera, caminhou, saltou e atacou. O jogo foi encerrado por processo em até 155 s nas rodadas finais.

## Defeitos localizados no mesmo quadro

- O filtro HSV perdia a cor ao converter a instrução de predicado do Xenos. Para os opcodes 21–23, o contador da pilha está no primeiro operando e a comparação atua no segundo. A correção no tradutor devolveu cor ao personagem e à caixa de correio, mesmo com a geometria ainda defeituosa. O caminho curto do filtro foi comparado com o shader traduzido já corrigido em 16.777.216 valores RGBA. O erro máximo foi de uma unidade em 255. [Descrição das operações Xenos](https://github.com/xenia-project/xenia/blob/master/src/xenia/gpu/ucode.h)
- O chão recebia zero em `c237`. O jogo carrega as constantes de material diretamente da memória por um pacote da GPU em `0x8260C7D0`; o fim do passe em `0x825FA538` devolve o controle ao banco do dispositivo. O renderizador agora aplica essas cargas à cópia do estado usada por cada desenho, incluindo os vértices de interface capturados antecipadamente. Na grama, `c237` passou de quatro zeros para quatro uns. As texturas difusas e o mapa de iluminação já continham dados válidos.
- A declaração de vértices do XDK 9328 tem um prefixo de tamanho variável e modelos de instrução próprios. O binder passou a seguir o layout da rotina original `0x82578568`, inclusive a seleção de componentes de 16 bits e o valor padrão de um atributo ausente. Na build anterior o cenário usava um passo de 32 bytes para um buffer com 24 bytes por vértice. O registro da vila mostrava desenhos descartados. O terreno, as pedras e a ponte voltaram a preencher o lado direito da tela.
- O passe translúcido podia aparecer através da encosta após uma resolução de cor, uma leitura de profundidade e uma limpeza só da cor. A profundidade original agora permanece disponível ao desenho seguinte. Um teste verifica essa sequência e distingue a limpeza parcial.
- O port lê os níveis de detalhe originais das texturas BC quadradas compatíveis e respeita os filtros de magnificação, minificação e mip solicitados pelo jogo. O terreno da vila usou, por exemplo, a cadeia de nove níveis de texturas de 512×512. O mapa de luz que pede apenas a base permanece nessa base.
- Nas texturas RGB com gama do Xenos, o Vulkan pode enviar diretamente uma imagem já decodificada. A cor opaca cabe em dez bits por canal e os canais alfa que exigem mais precisão mantêm o caminho compatível. No replay do mesmo quadro na Mali, o pico caiu de 180.899 para 154.094 páginas de 4 KiB, cerca de 105 MiB. A diferença média no recorte de 640×360 foi 0,027 nível por canal. O tempo de GPU nessa comparação ficou essencialmente igual.

## Reconstrução nativa e verificação

O perfil de carregamento identificou a busca em tabela de nomes em `0x823D2B28`. No perfil em gameplay também apareceram a busca em registros de 108 bytes, o misturador de amostras e o produto de matrizes. Foram integradas quatro funções, cada uma com 2.000 entradas iguais ao oráculo. As entradas incluem buscas ausentes, duplicatas, buffers sobrepostos e contagens que terminam dentro de um grupo de oito. A compilação ARM64 conferiu 3.218 substituições e quatro backends. O misturador teve mais 10.000 comparações em ARM64 e o produto de matrizes 12.000 contra a tradução VMX na mesma arquitetura. [Resultados por função](verify/2026-11-28.json)

## Medição e acervo

O FPS de gameplay é a mediana das amostras de apresentação entre 82 e 104 segundos desde o primeiro quadro, no mesmo ponto salvo e antes da entrada de movimento. O tempo das janelas foi interpolado entre os marcadores monotônicos do próprio runtime. A calibração de GPU repete um quadro isolado. Na comparação do filtro HSV, o tempo estabilizado do replay passou de 45,2 para 41,2 ms no mesmo quadro. O lançador do Aquário usa 75% da resolução de cada eixo da máscara que recebe as sombras. A resolução da cena e do mapa de profundidade das sombras continua a do port.

O acervo privado está em `Xbox-360/NieR-Xbox360/provas/cor-fps-20261128/` no HD de projetos. Inclui o backup da partida, as capturas do aparelho, os logs das janelas, os hashes da instalação e os recibos numéricos. O material da gravação original foi usado para conferir a aparência geral da casa e da paisagem. A câmera e a iluminação não estão sincronizadas para comparação por pixel. [Gravação de referência, Quick Look: Nier](https://archive.org/details/vf_nier_ql_3500)

## Resultado da versão instalada

Na caixa de correio, a versão anterior apresentou 13,8, 13,2, 13,7, 13,8 e 13,5 FPS nas janelas comparáveis. A versão instalada apresentou 15,5, 14,6, 14,7 e 14,4 FPS. A mediana passou de **13,7 para 14,65 FPS**, ganho de aproximadamente 7%. O relógio da lógica somou 133,545 s em 133,541 s de tempo real. A taxa se refere à vila nessa posição. A gravação inclui movimento e ataque em outro ângulo, sem certificado de FPS para o restante do jogo.

O executável instalado tem SHA-256 `ac23814b58b1e3dcf83806189a48143989a66fe07d2bf470585f9759eaa8c83c`. O plugin de protocolo da GPU tem SHA-256 `63232b4df262411d53bd617cad44849096da6891af247d1953882007db61c003`. O recibo privado também contém as identidades do lançador e do shader. O slot do jogador permaneceu idêntico por SHA-256. A versão anterior foi guardada em `nier-vk/rollback-cor-9b12696` no aparelho.


O executável instalado também abriu a cinemática nevada do prólogo em um perfil novo. Na rodada final da vila o log confirmou a leitura de dez níveis para uma textura BC3 de 1024×1024 e de nove níveis para materiais de 512×512. Nenhum desenho foi registrado como descartado por formato ou faixa de vértices nessa rodada. Há provas de caminhada em dois ângulos, salto e ataque. A validação não cobre todas as áreas do jogo.
