# Movimento do personagem e som no Aquário (29/11/2026)

Aparelho .132, aberto pelo menu, TV em 640×360 interno, GPU a 400 MHz. Roteiro da vila: parado, caminhada (75–85 s) e giro de câmera (85–90 s). O vigia de SELECT+START da ROM ficou pausado na janela medida e a saída de som ficou muda; o som foi medido no fluxo do jogo.

## Personagem tremendo ao andar

O jogo avança a animação pelo tempo real entre dois quadros. Esse intervalo cru alternava muito: na partida do dono (área a cerca de 19 quadros/s) o passo ia de 30 a 104 ms, com diferença média de 15,5 ms entre quadros seguidos. O personagem andava mais num quadro e menos no seguinte.

`NIER_DT_SMOOTH=1` entrega ao relógio do jogo (`0x82596750`) a média recente do intervalo e devolve a diferença aos poucos. A soma continua sendo o tempo real: o relógio suavizado nunca passa à frente e fica cerca de 10 ms atrás. Intervalos acima de 150 ms (carregamento, troca de cena) passam sem filtro.

| Vila pelo menu | Diferença média do passo entre quadros seguidos | Desvio do passo |
|---|---:|---:|
| Antes | 6,27 ms | 5,88 ms |
| Depois (3 aberturas) | 1,05 / 1,70 / 0,98 ms | 2,48 / 8,01 / 2,33 ms |

A segunda abertura teve uma pausa de 211 ms, que passa sem filtro.

A sombra dinâmica voltou a ser desenhada em todo quadro (`NIER_SHADOW_RATE=1`). Alternada, a máscara de sombra era a do quadro anterior e ficava deslocada em volta de quem se move.

## Som

O volume dobrou (+6 dB sobre o que já era usado). O PulseAudio limitava cada um dos seis canais em 16 bits antes de misturar: com o volume dobrado por ele, 6% das amostras da partida do dono ficaram no teto. `tools/nextos/audio_gain.c` faz a mesma mistura em estéreo dentro do processo do jogo, aplica o ganho e um limitador com 1,3 ms de antecipação.

| Vila pelo menu, 32 s | Nível médio | Amostras no teto | Buracos ≥ 2 ms |
|---|---:|---:|---:|
| Volume dobrado pelo PulseAudio | −17,9 dB | corte por canal em 0,62 | 2 (maior 75 ms) |
| Ganho com limitador (3 aberturas) | −17,9 / −17,8 / −17,9 dB | 0,000% | 3 / 2 / 3 (maior 16 ms) |

A política de prioridades trocava a thread de lógica de lugar o tempo todo (o registro da partida do dono mostra 15 trocas entre três threads), e a mixagem e o desenho entravam na disputa. Agora a mixagem e o desenho se declaram, a lógica é a thread de jogo mais pesada por três janelas seguidas e quem perde o posto volta à prioridade normal. Na partida do dono, com a política antiga, houve 51 e 34 buracos de 5 a 21 ms em 25 s. Essa área não foi medida de novo.

## FPS

Caminhada / caminhada com câmera / giro: antes 26,4 / 25,0 / 19,9. Depois, seis aberturas: 26,2 / 25,2 / 20,7, 26,0 / 24,9 / 20,9, 26,4 / 26,2 / 21,8, 26,4 / 24,6 / 19,1, 25,5 / 25,6 / 19,6 e 26,4 / 26,3 / 20,2. Sem perda.

## Conferência

Save idêntico depois de cada prova. O jogo fechou em 1 s e o governador voltou a `schedutil`. A captura da vila mostra personagem e sombra corretos. SELECT+START com controle real fechou o jogo na partida do dono (`NIER_INPUT SELECT_START joystick=3 immediate quit`). Executável instalado: SHA-256 `9475fb434322aecc32bcec2024cd0ec4723aeb53745044ba24bc18ee7dd92b0b`. Registros no acervo privado em `Xbox-360/NieR-Xbox360/provas/movimento-som-20261129/`.
