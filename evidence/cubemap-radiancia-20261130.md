# Limite de radiância dos fetches não-2D

Base `d097f90`. A regra segue o RGB fictício do fetch até o ganho final de cor e restringe a troca aos caminhos provados. A verificação reconhece a multiplicação por `PC[0].rgb` antes da saída direta ou do empacotamento RGBM. Esse ganho foi confirmado nas **53 chaves PS e 91 versões ESSL** do corpus.

Há RGB de radiância reconhecido em **46 chaves e 82 versões**. O limitador multiplica o valor fictício 0,5 por `1/max(1, max(PC[0].rgb))`. Quando o ganho máximo é até 1, o valor fica em 0,5. O alpha de cada fetch continua em 1. O reconhecimento rejeita RGB que chega a coordenadas de textura, predicados ou operações sem prova. As sete chaves abaixo ficaram sem transformação porque o substituto não tem o fluxo RGB reconhecido. A lista de alvos não é usada pelo código.

`1bd080020515d64d`, `5ca34bf5fc9fac0c`, `65bec52752808129`, `68fc8cac85ccc321`, `a15626c26853caa3`, `d68022a353534e60`, `f5a26493b3460f5d`.

`NIER_CUBE_RADIANCE_LIMIT=0` volta ao comportamento de `d097f90`. A versão que removia os ajustes provados das estátuas, olhos e corpo do Nier devolvia cinza claro às estátuas. Os ajustes anteriores são aplicados antes do limitador. O filtro comum também reduz o brilho do portal e do selo no quadro do templo. Os metais das estátuas e as cores do Nier permaneceram visíveis.

## Validação no PC

As **91 versões ESSL** passaram pela conversão e pelo glslang para Vulkan 1.1. O teste sintético em ASan/UBSan conferiu o ganho final, o alpha preservado, a rejeição de uso como coordenada e a rejeição de escrita RGB posterior.

Os quatro replays de controle, em llvmpipe sem janela, ficaram idênticos byte a byte com o limitador ligado e desligado.

| Replay | SHA-256 das duas condições |
| --- | --- |
| Vila | `da6f64fb3e986d437de64b56fbd5f13a9d323609ce3612926561a6d4bbac4825` |
| Porta | `47f69b76e05470242d2864c368a73c6665d284c9c5b569f80eb450535bd04603` |
| Encosta | `f06077002a0b7a9371289efcbbe2504a43b9f1efac97cf4c61425717d0b6621f` |
| Prólogo G3 | `4a9ca3e1406ae1157cf77d19279332192e504f272b71e7d5a715fb3539d15b8c` |

Os replays disponíveis da entrada do templo e do Nier na arena mantiveram nenhum branco chapado nos chefes. A queda após a derrota foi relatada em jogo. O acervo local só contém os nomes dos módulos novos na janela desse relato, sem o quadro ou os binários correspondentes. O efeito sobre o chefe caído está sem confirmação.

Tabelas e capturas ficam no acervo privado `Xbox-360/NieR-Xbox360/provas/cubemap-radiancia-20261130/`.
