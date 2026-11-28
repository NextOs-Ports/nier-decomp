// Filtro de cor final (passe do HUD): cena + 3 camadas ponderadas pelo alfa, tabela de cor pela luminância e tinta do
// vértice. Reescrito à mão com o mesmo resultado do tradutor (as permutações xzy do tradutor desfeitas).
void main()
{
    vec2 uv = v0.xy;
    vec4 a = nx_sample0(uv);
    vec4 b = nx_sample1(uv);
    vec4 c = nx_sample2(uv);
    vec4 t = nx_sample3(uv);
    vec3 O = PC[0].yzw;
    float k = PC[0].x;
    vec3 F = a.xyz + (k * b.w) * (b.xyz + O) + (k * c.w) * (c.xyz + O);
    vec3 G = clamp(F + (k * t.w) * (t.xyz + O), 0.0, 1.0);
    float L = dot(G, vec3(0.298999995, 0.587000012, 0.114));
    float s = clamp((L - PC[1].x) * (1.0 / (PC[1].y - PC[1].x)), 0.0, 1.0);
    vec3 lut = nx_sample6(vec2(s, s)).xyz;
    vec3 H = (lut - G) * PC[1].z + G;
    vec3 M = H + (PC[2].x - PC[2].y) * v1.xyz;
    color0 = vec4(0.0);
    color0.w = clamp(a.w, 0.0, 1.0);
    color0.xyz = clamp((M * v1.xyz - M) * PC[2].z + M, 0.0, 1.0);
}
