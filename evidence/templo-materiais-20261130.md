# Materiais do Templo de Pedra

O log do dono carrega `A_STONE_TEMPLE_01` às 23:20:36. Dos 66 módulos SPIR-V recuperados, 21 foram gerados nas duas janelas do templo e 28 depois da entrada em `A_STONE_FIELD_02`, às 23:33:39. Todos os módulos passaram no `spirv-val` para Vulkan 1.1. Nenhum aviso de desenho pulado ou falha de compilação/link aparece no console original.

Às 23:22:37, os VS `14ed8d9daaad75b3` e `3f70ded5b2276bfc` exportam em `v2.z` a fórmula saturada de neblina. Os PS `d315c56c859409e8` e `e384012e4725d559`, gerados no mesmo segundo, usam `v2.z` para interpolar do RGB do material até `PC[1].rgb`, antes de aplicar a exposição e empacotar a cor. Em um ponto onde o fator satura em 1, essa interpolação elimina o RGB de origem. Isso explica como o material pode ficar branco quando a cor ambiente e a exposição o levam à saturação. A relação desses módulos com as duas estátuas e o efeito da correção ainda exigem o replay do combate.

`NIER_MATERIAL_AUDIT=1` escreve o quadro, as chaves VS/PS de cada programa, as recusas do tradutor e a primeira ocorrência de cada textura substituída por branco, no renderizador ou no Vulkan. O identificador do programa permite cruzar as linhas. Nos replays da encosta (39 programas) e do G3 do prólogo (28), nenhuma textura foi substituída por branco e nenhuma ligação falhou. A imagem coincidiu byte a byte com a referência sem diagnóstico em ambos os quadros. O modo de controle que força texturas de um texel acusou substituição por branco nos programas afetados.

Os recortes de execução estão em `Xbox-360/NieR-Xbox360/provas/templo-materiais-20261130/`. As fontes e binários recuperados permanecem no acervo privado.
