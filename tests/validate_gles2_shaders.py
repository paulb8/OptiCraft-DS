#!/usr/bin/env python3
"""Extract and validate the GLES 2.0 vertex/fragment shaders embedded in C++."""

import ast
import pathlib
import re
import subprocess
import tempfile

source = pathlib.Path("src/platform/GLES2Shader.cpp").read_text(encoding="utf-8")


def extract_shader(name: str) -> str:
    match = re.search(
        rf"const char\* const {name}\s*=\s*(.*?);",
        source,
        flags=re.DOTALL,
    )
    if match is None:
        raise SystemExit(f"Could not find embedded {name} shader")

    literals = re.findall(r'"(?:\\.|[^"\\])*"', match.group(1))
    if not literals:
        raise SystemExit(f"No string literals found for {name} shader")
    return "".join(ast.literal_eval(literal) for literal in literals)


vertex = extract_shader("Vertex")
fragment = extract_shader("Fragment")

with tempfile.TemporaryDirectory(prefix="opticraft-gles2-") as temp_dir:
    temp = pathlib.Path(temp_dir)
    vertex_path = temp / "terrain.vert"
    fragment_path = temp / "terrain.frag"
    vertex_path.write_text("#version 100\n" + vertex, encoding="utf-8")
    fragment_path.write_text("#version 100\n" + fragment, encoding="utf-8")

    subprocess.run(["glslangValidator", "-S", "vert", str(vertex_path)], check=True)
    subprocess.run(["glslangValidator", "-S", "frag", str(fragment_path)], check=True)
    subprocess.run(["glslangValidator", "-l", str(vertex_path), str(fragment_path)], check=True)

print("GLES 2.0 vertex and fragment shaders compile and link.")
