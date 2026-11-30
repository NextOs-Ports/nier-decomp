# Materiais do Templo de Pedra

O log do dono carrega `A_STONE_TEMPLE_01` às 23:20:36. Dos 66 módulos SPIR-V recuperados, 21 foram gerados nas duas janelas do templo e 28 depois da entrada em `A_STONE_FIELD_02`, às 23:33:39. Todos os módulos passaram no `spirv-val` para Vulkan 1.1. Nenhum aviso de desenho pulado ou falha de compilação/link aparece no console original.

Às 23:22:37, os VS `14ed8d9daaad75b3` e `3f70ded5b2276bfc` exportam em `v2.z` a fórmula saturada de neblina. Os PS `d315c56c859409e8` e `e384012e4725d559`, gerados no mesmo segundo, usam `v2.z` para interpolar do RGB do material até `PC[1].rgb`, antes de aplicar a exposição e empacotar a cor. Em um ponto onde o fator satura em 1, essa interpolação elimina o RGB de origem. Isso explica como o material pode ficar branco quando a cor ambiente e a exposição o levam à saturação. A relação desses módulos com as duas estátuas e o efeito da correção ainda exigem o replay do combate.

`NIER_MATERIAL_AUDIT=1` escreve o quadro, as chaves VS/PS de cada programa, as recusas do tradutor e a primeira ocorrência de cada textura substituída por branco, no renderizador ou no Vulkan. O identificador do programa permite cruzar as linhas. Nos replays da encosta (39 programas) e do G3 do prólogo (28), nenhuma textura foi substituída por branco e nenhuma ligação falhou. A imagem coincidiu byte a byte com a referência sem diagnóstico em ambos os quadros. O modo de controle que força texturas de um texel acusou substituição por branco nos programas afetados.

Os recortes de execução estão em `Xbox-360/NieR-Xbox360/provas/templo-materiais-20261130/`. As fontes e binários recuperados permanecem no acervo privado.

## Causa confirmada no replay da luta

O A/B no Aquário confirmou que retirar a neblina não mudava o branco. O roteiro headless no PC carregou uma cópia do save e pressionou B no comando Open às 74 s. O defeito reapareceu em llvmpipe. O `frame-1.bin` da captura em sequência contém as duas estátuas e tem SHA-256 `aa6def078cb980792927537eaedba57a3d27dcf985171adf1abcebd065ac1d85`. O save de origem manteve todos os hashes.

A marcação de materiais isolou o corpo das duas estátuas no VS `b08f0bf003aad789` e PS `b5914c65c1030468`. A difusa T7 contém pedra e frisos dourados. O shader usa um fetch cúbico cujo RGB o tradutor substitui por `(0,5, 0,5, 0,5)`. Ele usa esse valor como radiância e o mistura com a superfície pelo canal verde de T9. A luz resultante satura a cor exibida, embora a difusa e sua geometria continuem corretas. PC0 era igual em 81 desenhos do mesmo alvo. Desligar o LUT de composição, os mips autorais e a conversão de gama em CPU não recuperou as cores. Neutralizar os dois fetches cúbicos de alpha também não mudou a saturação. Alterar apenas o RGB do terceiro fetch recuperou os detalhes.

O fallback de produção mantém a luz difusa quando encontra o RGB fictício e a mistura correspondente no PS das estátuas. `NIER_TEMPLE_REFLECTION_FALLBACK=0` restaura o comportamento anterior para A/B. A leitura cúbica ainda não está implementada. O corpus ESSL tem o substituto não-2D em 65 versões, 28 chaves PS e 175 instruções. Essa contagem mede substituições do tradutor. A aparência de cada material depende de como ele usa o valor substituto.

O replay A–B–B–A ficou idêntico dentro de cada condição. Dos 60.657 pixels selecionados pela marcação do material em duas regiões das estátuas, os quase brancos (R, G e B acima de 247) passaram de 56.558 para 1. As medianas RGB passaram de `(255, 255, 255)` para `(56, 49, 34)`. A captura de gameplay anterior ao remaster mostra os materiais escuros e os detalhes metálicos. [Captura de Hansel e Gretel, 2012](https://www.youtube.com/watch?v=bE0TsnOUpjU&t=303s)

`NIER_FRAME_DUMP_COUNT` e `NIER_FRAME_DUMP_EVERY` permitiram capturar quatro quadros no mesmo roteiro entre a porta e o diálogo de Yonah. A captura em sequência foi usada na branch de diagnóstico, commit `357b2dd`. A entrega sobre `3bc5f3f` conserva a captura única.

[Lista por chave dos fetches não-2D substituídos](shaders-fetch-nao-2d-20261130.md).
