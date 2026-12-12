#!/bin/bash
# Build native host executables only. No APKs, game content or saves are packaged.
set -euo pipefail
: "${PREFIX:?Set an isolated release prefix}"
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
work=${THRESHOLD_NATIVE_BUILD:-"$root/.threshold-build/native-hosts"}
mkdir -p "$work" "$PREFIX/bin" "$PREFIX/licenses"
fetch_input() {
  local name=$1 destination=$2 url revision
  url=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))[sys.argv[2]]["repository"])' "$root/release/native-inputs.json" "$name")
  revision=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))[sys.argv[2]]["revision"])' "$root/release/native-inputs.json" "$name")
  if [[ ! -d "$destination/.git" ]]; then
    git init "$destination"
    git -C "$destination" remote add origin "$url"
    git -C "$destination" fetch --depth 1 origin "$revision"
    git -C "$destination" checkout --detach FETCH_HEAD
  fi
  [[ "$(git -C "$destination" rev-parse HEAD)" == "$revision" ]] || { echo "Wrong $name source revision" >&2; exit 1; }
  printf '%s %s\n' "$url" "$revision" >> "$PREFIX/build-inputs.txt"
}
# Local development can use explicit dependency checkouts; CI fetches pinned commits.
kl_source=explicit
xr_source=explicit
if [[ -z ${KL:-} ]]; then KL="$work/Klepton"; fetch_input klepton "$KL"; kl_source=fetched; fi
if [[ -z ${XR_SDK:-} ]]; then XR_SDK="$work/OpenXR-SDK"; fetch_input openxr "$XR_SDK"; xr_source=fetched; fi
if [[ $kl_source == fetched ]]; then
  python3 -B - "$root" <<'PYVERIFY'
import json, sys
from pathlib import Path
root = Path(sys.argv[1])
sys.path.insert(0, str(root / 'release'))
from native_provenance import sha256_file, sha256_tree
expected = json.loads((root / 'release/native-inputs.json').read_text())['klepton']
if sha256_file(root / 'release/klepton-local.patch') != expected['patch_sha256']:
    raise SystemExit('Klepton patch changed')
if sha256_tree(root / 'linux/klepton-patches') != expected['patch_tree_sha256']:
    raise SystemExit('Klepton Linux patch tree changed')
PYVERIFY
  git -C "$KL" apply "$root/release/klepton-local.patch"
  python3 "$root/linux/klepton-patches/apply.py" "$KL"
  printf '%s\n' "klepton-patch $(shasum -a 256 "$root/release/klepton-local.patch" | cut -d ' ' -f 1)" >> "$PREFIX/build-inputs.txt"
fi
python3 "$root/release/native_provenance.py" \
  --klepton "$KL" --klepton-source "$kl_source" \
  --openxr "$XR_SDK" --openxr-source "$xr_source" \
  --patch "$root/release/klepton-local.patch" --patch-tree "$root/linux/klepton-patches" \
  --output "$PREFIX/build-provenance.json"
make -C "$root/android" all APK_ASSETS=1 KL="$KL" XR_SDK="$XR_SDK" OUT="$work/android" -j"${BUILD_JOBS:-4}"
make -C "$root/linux/host" all HOST_MODE=query-compat VR_RUNTIME=xrizer KL="$KL" OUT="$work/linux" -j"${BUILD_JOBS:-4}"
python3 "$root/release/stage_native.py" --prefix "$PREFIX" \
  --android-host "$work/android/quest_host" --linux-host "$work/linux/alyx_host"
cp "$root/LICENSE" "$root/NOTICE.md" "$PREFIX/licenses/"
for name in LICENSE LICENSE.md COPYING; do
  if [[ -f "$KL/$name" ]]; then cp "$KL/$name" "$PREFIX/licenses/Klepton-$name"; fi
done
python3 - "$KL" "$XR_SDK" "$PREFIX/build-inputs.txt" <<'PY'
import subprocess,sys
with open(sys.argv[3],'a') as out:
 for name,path in zip(('klepton','openxr'),sys.argv[1:3]):
  commit=subprocess.check_output(['git','-C',path,'rev-parse','HEAD'],text=True).strip()
  out.write(f'{name} {commit}\n')
PY
