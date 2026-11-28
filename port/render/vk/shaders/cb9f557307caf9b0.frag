#version 310 es
precision mediump float;
precision mediump int;
precision mediump sampler2D;
layout(std140, set = 0, binding = 1) uniform NxPsU {
    vec4 PC[3];
    vec2 nx_size0;
    vec2 nx_size1;
    bool nx_depth0;
    bool nx_depth1;
    int alphaFunc;
    float alphaRef;
};
layout(location = 0) out vec4 nx_FragColor;
vec4 nx_select(vec4 a,vec4 b,bvec4 c) { return vec4(c.x?b.x:a.x,c.y?b.y:a.y,c.z?b.z:a.z,c.w?b.w:a.w); }
int nx_clamp_int(int x,int lo,int hi) { return int(clamp(float(x),float(lo),float(hi))); }
vec4 nx_trunc(vec4 x) { return sign(x)*floor(abs(x)); }
float nx_trunc(float x) { return sign(x)*floor(abs(x)); }

float nx_decode_depth(vec4 v) {
    float hi=floor(v.r*255.0+0.5),lo=floor(v.g*255.0+0.5);
    float e=floor(hi/4.0),m=(hi-e*4.0)*256.0+lo;
    if(e>=15.0)return 1.0;
    float d=e>0.0?1.0+m/1024.0:m/1024.0;
    return d*exp2(e>0.0?e-15.0:-14.0);
}
layout(set = 1, binding = 0) uniform sampler2D T0;
vec4 nx_sample0(vec2 uv) { vec4 v=texture(T0,uv); if(nx_depth0){float d=nx_decode_depth(v);return vec4(d,d,d,1.0);}return v;}
layout(set = 1, binding = 1) uniform sampler2D T1;
vec4 nx_sample1(vec2 uv) { vec4 v=texture(T1,uv); if(nx_depth1){float d=nx_decode_depth(v);return vec4(d,d,d,1.0);}return v;}
layout(location = 0) in vec4 v0;
layout(location = 1) in vec4 v1;
layout(location = 2) in vec4 v2;
layout(location = 3) in vec4 v3;
layout(location = 4) in vec4 v4;
layout(location = 5) in vec4 v5;
layout(location = 6) in vec4 v6;
layout(location = 7) in vec4 v7;
#define color0 nx_FragColor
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
