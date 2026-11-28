// Composição final (bloom + exposição + gama de duas faixas), reescrita à mão com o MESMO resultado do tradutor:
// - as 3 leituras do bloom (T1) eram na mesma coordenada e no mesmo nível: uma leitura (soma/3 = a própria leitura);
// - a gama calculava as duas faixas inteiras por canal (12 log2/exp2) e escolhia depois: escolhe base e expoente
//   antes e faz uma potência por canal (6). Mesmos valores de PC; abs() como no original.
void main()
{
    vec2 uv = v0.xy;
    vec4 t1 = nx_sample1(uv);
    vec4 sc = nx_sample0(uv);
    color0 = vec4(0.0);
    color0.w = sc.w;
    vec3 S = sc.xyz * (sc.w * -31.0 + 32.0);
    vec3 B = t1.xyz * (t1.w * -31.0 + 32.0);
    float L = dot(B, vec3(0.298911989, 0.586610973, 0.114478));
    float k = clamp(exp2(log2(abs(L)) * PC[0].z), 0.0, 1.0);
    vec3 C = (B * PC[0].y - S) * (k * PC[0].x) + S;
    vec3 m = vec3(greaterThan(vec3(PC[2].x), C));
    vec3 base = mix(abs(C + PC[1].z), abs(C), m);
    vec3 e = mix(vec3(PC[1].y), vec3(PC[1].x), m);
    color0.xyz = exp2(log2(base) * e) + mix(vec3(PC[1].w), vec3(0.0), m);
}
