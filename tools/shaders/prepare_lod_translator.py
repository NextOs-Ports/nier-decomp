#!/usr/bin/env python3
"""Prepare the private Xenos translator used by the port without editing its input."""
import argparse
import hashlib
from pathlib import Path
import shutil


def correct_predicate_push(source):
    """src0 is the stack counter. The selected comparison acts on src1."""
    lines = source.splitlines(keepends=True)
    for i, line in enumerate(lines):
        for opcode, comparison in ((21, "!="), (22, ">"), (23, ">=")):
            if not line.lstrip().startswith(f"case {opcode}:"):
                continue
            for lane in ("w", "x"):
                stack, value = "va." + lane, "vb." + lane
                line = line.replace(
                    f"{stack} {comparison} 0.0 && {value} == 0.0",
                    f"{stack} == 0.0 && {value} {comparison} 0.0",
                )
            lines[i] = line
    return "".join(lines)


def prepare(source):
    source = correct_predicate_push(source)
    sample = '                    Line("    vec4 tex = nx_sample" + std::to_string(slot) + "(" + coords + ");");'
    if "NIER_SET_LOD " not in source:
        lod = "                    // NIER: setTextureLod / setTextureGradientsHorz/Vert: sem efeito no GLES2 (LOD automático)."
        if source.count(sample) != 1 or source.count(lod) != 1:
            raise ValueError("unrecognized LOD or sampler emitter")
        source = source.replace(sample, '                    if (pixel && Bits(w1, 29, 1) && !Bits(w1, 28, 1)) Line("// NIER_LOD_SAMPLE " + std::to_string(slot));\n' + sample)
        source = source.replace(lod, '                    if (pixel && op == 24) Line("// NIER_SET_LOD " + Reg(src) + "." + XYZW[Bits(w0, 26, 2)]);\n' + lod)
    if "NIER_FILTER " not in source:
        source = source.replace(sample, '                    if (pixel) Line("// NIER_FILTER " + std::to_string(slot) + " " + std::to_string(Bits(w1, 12, 6)));\n' + sample)
    return source


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    for name in ("xenos_shader.h", "depth_codec.h"):
        shutil.copy2(args.source / name, args.output / name)
    output = args.output / "xenos_shader.cpp"
    result = prepare((args.source / output.name).read_text())
    if not output.exists() or output.read_text() != result:
        output.write_text(result)
    print(hashlib.sha256(result.encode()).hexdigest())


if __name__ == "__main__":
    main()
