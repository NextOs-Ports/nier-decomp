// Village color grading. The guest adds three alpha-weighted layers, adjusts HSV,
// and applies the vertex tint. Keep achromatic input defined before dividing.
void main() {
    vec2 uv = v0.xy;
    vec4 a = nx_sample0(uv), b = nx_sample1(uv), c = nx_sample2(uv), d = nx_sample3(uv);
    vec3 offset = PC[0].yzw;
    vec3 rgb = clamp(a.rgb + (b.rgb + offset) * (b.a * PC[0].x)
                           + (c.rgb + offset) * (c.a * PC[0].x)
                           + (d.rgb + offset) * (d.a * PC[0].x), 0.0, 1.0);
    rgb = clamp(rgb + PC[1].xyz, 0.0, 1.0);
    rgb += (1.0 - 2.0 * rgb) * PC[1].w;
    float hi = max(max(rgb.r, rgb.g), rgb.b);
    float lo = min(min(rgb.r, rgb.g), rgb.b);
    float delta = hi - lo;
    float value = clamp(hi + PC[2].z, 0.0, 1.0);
    float sat = clamp((hi > 0.0 ? delta / hi : 0.0) + PC[2].y, 0.0, 1.0);
    if (PC[2].x == 0.0 && delta > 0.0) {
        rgb = value * (1.0 - (hi - rgb) * (sat / delta));
    } else {
        float h = 0.0;
        if (delta > 0.0) {
            if (hi == rgb.r) h = (rgb.g - rgb.b) / delta;
            else if (hi == rgb.g) h = 2.0 + (rgb.b - rgb.r) / delta;
            else h = 4.0 + (rgb.r - rgb.g) / delta;
        }
        // With nonzero gray the guest divides 0 by 0 while finding hue. Its
        // saturate selects zero at that point, even with a hue adjustment.
        float H=delta==0.0 && hi>0.0 ? 0.0 : h/6.0+PC[2].x;
        H=clamp(H<0.0?H+1.0:(H>1.0?H-1.0:H),0.0,1.0);
        vec3 phase=fract(H+vec3(0.0,2.0/3.0,1.0/3.0));
        vec3 hue = clamp(abs(6.0 * phase - 3.0) - 1.0, 0.0, 1.0);
        rgb = value * mix(vec3(1.0), hue, sat);
    }
    rgb += v1.xyz * (PC[3].x - PC[3].y);
    color0 = vec4(clamp(rgb + (rgb * v1.xyz - rgb) * PC[3].z, 0.0, 1.0), clamp(a.a, 0.0, 1.0));
}
