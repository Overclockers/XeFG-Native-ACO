#!/usr/bin/env bash
set -euo pipefail
export PYTHONDONTWRITEBYTECODE=1
R=experiments/native-aco/rdna4
O=obj/gfx12
FIX="$O/fixtures"
python3 "$R/v2_assets.py" verify
if ! python3 -c 'import msgpack' 2>/dev/null; then
  export PYTHONPATH="/mnt/c/Users/wen/.cache/codex-runtimes/codex-primary-runtime/dependencies/python/Lib/site-packages/pip/_vendor${PYTHONPATH:+:$PYTHONPATH}"
fi
python3 -c 'import msgpack; print(msgpack.__file__)'
glslangValidator --version
spirv-val --version
clang --version
recheck=0
if [[ ${1:-} == --recheck ]]; then recheck=1; shift; fi
if [ "$#" = 0 ]; then
  set -- 783-control 783-stagedgather 783-quadd 783-quadflag 758-omit1 736-omit1
  if [ "$recheck" = 0 ]; then
    test ! -e "$O/images/compiler/image-control"
    python3 "$R/image_compiler.py" --fixtures "$FIX" --versions image-control image-words
  fi
fi
for out in "$O/images" "$O/recheck-v2"; do
  if [[ "$out" != "$O/images" || "$recheck" = 0 ]]; then
    for name in "$@"; do test ! -e "$out/$name"; done
    python3 "$R/compile_images.py" --fixtures "$FIX" --out "$out" "$@"
  fi
  for name in "$@"; do
    spv=mapped.spv
    if [[ $name == 758-* ]]; then spv=shader.spv; fi
    spirv-val --target-env vulkan1.3 "$out/$name/$spv"
  done
done
for name in "$@"; do
  spv=mapped.spv
  if [[ $name == 758-* ]]; then spv=shader.spv; fi
  for f in "$spv" body.bin public.elf manifest.json; do
    cmp "$O/images/$name/$f" "$O/recheck-v2/$name/$f"
  done
done
python3 "$R/isa.py"
