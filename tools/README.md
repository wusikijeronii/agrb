# AGRB Shader Command Generator

`shader_builder.py` parses shader YAML files and generates build artifacts for CMake.

## Requirements
- Python 3.10+
- `PyYAML` (`pip install pyyaml`)

## CLI

```bash
python modules/agrb/tools/shader_builder.py \
  --env src/shaders/env.yaml \
  -i src/shaders/shaders.yaml \
  -b build/src/shaders \
  --profile debug
```

Arguments:
- `--env`: global environment YAML
- `-i/--manifest`: one or multiple manifest files/directories
- `-b/--build-dir`: output build root
- `--namespace`: optional namespace filter (`scene`, `postprocess`, `common`, `compute`); supports comma-separated list
- `--profile`: compiler profile from `env.compiler.profiles`
- `--compiler`: compiler path override (higher priority than `env.compiler.path`)
- `--compiler-flags`: extra global compiler flags
- `--aggregate-target`: optional target used to emit global depfile `agrb_shaders_all.d`

If `--namespace` is omitted, all namespaces from manifest are generated.

## Generated files

For each namespace:
- `<build>/<namespace>/*.spv.cmd`: compiler command files
- `<build>/<namespace>/shaders.h`: C/C++ shader IDs
- `<build>/<namespace>/agrb_shaders.d`: depfile for namespace outputs

Optional global depfile:
- `<build>/agrb_shaders_all.d` when `--aggregate-target` is set

## Output ID format

SPIR-V names and header constants use packed u64:
- `(shader_id << 32) | (stage << 24) | variant_mask`
- stage codes: `vs=1`, `fs=2`, `cs=3`, `gs=4`, `tcs=5`, `tes=6`

Example:
- `E95440BD01000001.spv`

## YAML format

Manifest layout:
- top-level keys are namespaces
- namespace contains shaders
- each shader has `id` and `stages`

Supported stage forms:

```yaml
stages:
  - vs: "scene/grid.vert"
  - fs: "scene/grid.frag"
```

or full form:

```yaml
stages:
  - vs:
      src: "scene/solidcolor.vert"
      variants:
        - idx: [indexed]
        - dir: [direct]
      compiler_flags: ["-DLOCAL_OPTION"]
```

Use `variant_groups` to compile one choice from each independent group.
For example, the following fragment stage generates six binaries. The
adaptive choice always includes MSAA.

```yaml
stages:
  - fs:
      src: "scene/deferred.frag"
      variant_groups:
        lighting:
          - general: []
          - shadow: [sun_shadow]
        samples:
          - single: []
          - ms: [multisampled]
          - adaptive: [multisampled, adaptive_msaa]
```

For a shader named `deferred` in `scene`, combine
`AS_SCENE_DEFERRED_FS_BASE_ID`, `AS_SCENE_DEFERRED_FS_MASK_LIGHTING_SHADOW`
and `AS_SCENE_DEFERRED_FS_MASK_SAMPLES_ADAPTIVE` with bitwise OR. This
gives the same ID as `AS_SCENE_DEFERRED_FS_SHADOW_ADAPTIVE`.
Empty choices contribute no suffix. The all-empty combination is named
`single`. Each feature belongs to one group. Put mutually dependent
features together. Keep explicit `variants` for sparse combinations.

The environment assigns the low 24 bits in declaration order. Append
new flags to keep existing IDs stable. The next eight bits identify the
stage and the upper 32 bits identify the shader.

Environment layout:
- `includes`
- `source_dir`
- `variants`: label -> compiler flags
- `compiler.path`
- `compiler.flags`
- `compiler.profiles.<name>.flags`
