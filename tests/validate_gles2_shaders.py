#!/usr/bin/env python3
"""Extract and validate the GLES 2.0 vertex/fragment shaders embedded in C++."""

import ast
import pathlib
import re
import subprocess
import tempfile

source = pathlib.Path("src/platform/GLES2Shader.cpp").read_text(encoding="utf-8")
renderer = pathlib.Path("src/platform/RenderAPI_GLES2.cpp").read_text(encoding="utf-8")
mesh_backend = pathlib.Path("src/platform/GLES2Mesh.cpp").read_text(encoding="utf-8")
static_mesh_backend = pathlib.Path("src/platform/RenderStaticMesh.cpp").read_text(encoding="utf-8")


def extract_shader(name: str) -> str:
    lines = source.splitlines()
    declaration = f"const char* const {name} ="
    start = next((i for i, line in enumerate(lines) if line.strip() == declaration), None)
    if start is None:
        raise SystemExit(f"Could not find embedded {name} shader")

    literals = []
    for line in lines[start + 1:]:
        stripped = line.strip()
        if not stripped.startswith('"'):
            break
        match = re.match(r'"(?:\\.|[^"\\])*"', stripped)
        if match is None:
            raise SystemExit(f"Malformed string literal in {name} shader")
        literals.append(ast.literal_eval(match.group(0)))

    if not literals:
        raise SystemExit(f"No string literals found for {name} shader")
    return "".join(literals)

vertex = extract_shader("Vertex")
fragment = extract_shader("Fragment")


def require_shader_contract(description: str, shader: str, fragments: tuple[str, ...]) -> None:
    missing = [fragment for fragment in fragments if fragment not in shader]
    if missing:
        raise SystemExit(
            f"{description} shader contract failed; missing: " + ", ".join(repr(x) for x in missing)
        )


# Catch regressions that a successful GLSL compile cannot detect: the renderer
# and shader must agree on the legacy color-material mode values and uniforms.
require_shader_contract(
    "Vertex",
    vertex,
    (
        "uniform bool uColorMaterial;",
        "uniform mat3 uNormalMatrix;",
        "normalize(uNormalMatrix * (aNormal + vec3(0.00001)))",
        "uniform int uColorMaterialMode;",
        "vec4 materialAmbient = uColorMaterial ? base : vec4(1.0);",
        "uColorMaterialMode == 0",
        "uColorMaterial ? base : vec4(1.0)",
        "materialAmbient * uLightAmbient + materialDiffuse * uLightDiffuse * diffuse",
    ),
)
require_shader_contract(
    "Fragment",
    fragment,
    (
        "uniform bool uAlphaTest;",
        "uniform bool uFogEnabled;",
        "uniform sampler2D uLightmap;",
        "if (reject) discard;",
        "color = mix(uFogColor, color, clamp(fog, 0.0, 1.0));",
    ),
)
if "flat " in vertex or "layout(" in vertex or "gl_FragData" in fragment:
    raise SystemExit("Shader uses syntax unavailable in GLSL ES 1.00")

require_shader_contract(
    "GLES2 renderer",
    renderer,
    (
        'setUniform1i("uColorMaterialMode", static_cast<int>(g_state.colorMaterialMode));',
        "case RenderCapability::ColorMaterial: g_state.colorMaterial = true;",
        "case RenderCapability::ColorMaterial: g_state.colorMaterial = false;",
        "g_state.colorMaterialMode = mode;",
        "g_state.alphaReference = std::max(0.0f, std::min(1.0f, reference));",
        "first > maxSize / stride || count > maxSize / stride - first",
        "ambient[i] = g_state.modelAmbient[i] + g_state.lightAmbient[i];",
    ),
)
require_shader_contract(
    "GLES2 mesh converter",
    mesh_backend,
    (
        "first > maxSize / stride || count > maxSize / stride - first",
        "count > kMaxVertices || count > maxBytes / sizeof(Vertex)",
    ),
)
compile_function = static_mesh_backend.split("bool renderStaticMeshCompile", 1)[1].split(
    "bool renderStaticMeshDraw", 1
)[0]
if compile_function.index("if (!allowCpuFallback)") > compile_function.index("mesh.persistentReady = false;"):
    raise SystemExit("Failed persistent-mesh replacement must preserve the last ready mesh")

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
