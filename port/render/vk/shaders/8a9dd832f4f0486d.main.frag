// Desfoque por profundidade: profundidade -> distância linear -> nível de desfoque; mistura nítido/desfocado e codifica
// HDR (cor/máximo, máximo no alfa). Reescrito à mão com as mesmas contas do tradutor (inclusive 0*log2 e NaN).
void main()
{
    vec2 uv = v0.xy;
    float d = nx_sample2(uv).x;
    float z1 = (d - PC[0].w) * (1.0 / PC[0].z) + PC[0].x;
    float al = abs((1.0 / z1) * -PC[0].y);
    float f = (al * PC[1].x + PC[1].y) * (1.0 / (al * PC[1].z));
    float lod = float(abs(f) > 1.0) * log2(abs(f));
    vec3 blur = nx_sample1(uv).xyz;
    vec3 sharp = nx_sample0(uv).xyz;
    vec3 C = (1.0 > lod) ? (lod * (blur - sharp) + sharp) : blur;
    float m = max(max(max(C.x, C.y), C.z), 1.0);
    color0 = vec4(0.0);
    color0.w = m * -0.0322580636 + 1.03225803;
    color0.xyz = C * (1.0 / m);
}
