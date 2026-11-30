# Fetches não-2D substituídos nos shaders de pixel

O tradutor emite um RGB cinza com alpha 1 quando a instrução pede textura não-2D. A lista usa a chave PS do tradutor, independente da chave do arquivo SPIR-V. Fontes idênticas do mesmo shader contam uma vez. A coluna de instruções mostra o número por versão da fonte.

Foram comparados o acervo de fontes ESSL usado no teste de neblina e o dump de shaders da sessão do templo no PC. O acervo tem 28 chaves com o substituto. A união contém **53 chaves PS**, em **91 versões de fonte**, com o substituto em **247 instruções nas versões**.

O material das duas estátuas, `b5914c65c1030468`, tem três instruções substituídas na versão da luta. O fallback corrige sua mistura de radiância. A tabela lista as **52 outras chaves**. A presença do substituto indica uma operação de fetch ausente. O efeito visual de cada material ainda precisa de sua própria captura.

| Chave PS | Versões | Instruções por versão | Onde foi observado |
| --- | ---: | ---: | --- |
| `00d7a581602fce45` | 1 | 3 | Acervo |
| `010b668f0d350914` | 4 | 3 | Acervo |
| `06fc909efbd0ad86` | 1 | 3 | Sessão do templo |
| `100d0ba649ce0b3a` | 1 | 3 | Sessão do templo |
| `10e8ceeb1d0c8b36` | 4 | 3 | Acervo |
| `169fee1edeb7757d` | 1 | 3 | Sessão do templo |
| `16c16a63a714a9fb` | 1 | 1 | Sessão do templo |
| `18a7b2e08e1e0230` | 1 | 3 | Sessão do templo |
| `1bd080020515d64d` | 2 | 1 | Acervo |
| `2456eaf48798a62c` | 1 | 3 | Sessão do templo |
| `255d1720e9cd7b70` | 1 | 3 | Sessão do templo |
| `2d7931d4b380ca9c` | 1 | 1 | Acervo |
| `38c9d452a8c385e1` | 1 | 3 | Acervo |
| `3dea8bd6b8066630` | 1 | 3 | Sessão do templo |
| `3fa80166deb0e64a` | 4 | 3 | Acervo |
| `46c3d3b53aec8429` | 5 | 3 | Acervo e sessão |
| `54452e1c0ff94e05` | 1 | 3 | Sessão do templo |
| `5b45383b8c6f677b` | 1 | 3 | Sessão do templo |
| `5ca34bf5fc9fac0c` | 1 | 3 | Sessão do templo |
| `609a57f185308930` | 1 | 1 | Acervo |
| `65bec52752808129` | 1 | 3 | Acervo e sessão |
| `68fc8cac85ccc321` | 1 | 1 | Sessão do templo |
| `6bb9ab2758749182` | 1 | 3 | Sessão do templo |
| `6d3a91c24a8457b2` | 4 | 3 | Acervo |
| `6e569b07320f5258` | 1 | 3 | Sessão do templo |
| `73a09bd5900d560a` | 1 | 3 | Acervo |
| `778e198400926db4` | 1 | 3 | Acervo |
| `795eb1ee73c5c87b` | 1 | 3 | Sessão do templo |
| `7c9b4215fd6e07fc` | 5 | 3 | Acervo e sessão |
| `7fd1099b28b01946` | 1 | 3 | Sessão do templo |
| `826fcf25c6c18bfe` | 1 | 1 | Sessão do templo |
| `84ea5b9821d71d0f` | 1 | 3 | Sessão do templo |
| `85ac07976a5952d9` | 4 | 3 | Acervo |
| `9e9fd59a24237212` | 1 | 3 | Sessão do templo |
| `a0d5ef0da9dfd395` | 4 | 3 | Acervo |
| `a15626c26853caa3` | 1 | 3 | Sessão do templo |
| `b3e50031ff46cbac` | 1 | 3 | Acervo e sessão |
| `b4cf46dec1139973` | 1 | 3 | Acervo |
| `ba223a42ef511acf` | 1 | 3 | Sessão do templo |
| `bce6719e19255d55` | 4 | 3 | Acervo |
| `be4bfdbcafb96893` | 1 | 3 | Acervo |
| `c1e907d7eb3e36d0` | 1 | 3 | Sessão do templo |
| `cdbbc9326c2415d8` | 1 | 3 | Acervo |
| `d68022a353534e60` | 2 | 1 | Acervo |
| `db5c41879e8bba44` | 1 | 3 | Sessão do templo |
| `dcc80d6cab1067bb` | 1 | 1 | Acervo |
| `ee47d2cc6f7bd5eb` | 4 | 3 | Acervo e sessão |
| `f10e5183f1dead6f` | 2 | 1 | Acervo |
| `f5a26493b3460f5d` | 1 | 3 | Sessão do templo |
| `f7883c5b3475fde2` | 4 | 3 | Acervo |
| `f8ad891e1d07a657` | 1 | 1 | Acervo |
| `fde774520d702361` | 1 | 3 | Acervo |

[Diagnóstico do material das estátuas](templo-materiais-20261130.md).
