#!/bin/bash
set -euo pipefail
: "${FRAMEWORK:?}" "${UEFI:?}" "${VENDOR_DTB:?}" "${KERNEL:?}" "${ICON_SEED:?}" "${BUNDLES:?}" "${OUTPUT:?}" "${UNIXNU_UNIQUE_CHIP_ID:?}" "${FEEDS:?}"
D=$(realpath "$(dirname "$0")/..")
F=$(realpath "$FRAMEWORK")
K=$(realpath "$KERNEL")
U=$(realpath "$UEFI")
DTB=$(realpath "$VENDOR_DTB")
DATA=$(realpath "$ICON_SEED")
R=$(realpath "$BUNDLES")
T=$R/native-mali-trust.bundle
B=tb365fc/ipados-17.7.11-21H461/tb365fc
python3 -I - "$DATA" "$R" <<'PY'
from hashlib import sha256
from pathlib import Path
import sys
seed, bundles = map(Path, sys.argv[1:])
for path, digest in [(seed, '429a3fb63786073cdbbecaf43a9fd04a4465429b5bfecff8fc465f26bd5a80df'),
                     (bundles / 'NativeMali.gpuaddon', 'e69cbc9d796908b21fd80d298397a2ef9520e8314148382d25157ffb493f009c'),
                     (bundles / 'native-mali-trust.bundle', 'd5ff8c0fe0704c12872bb1b0033fa013d0a27484c0a53ca297d233c3790c7069')]:
    if sha256(path.read_bytes()).hexdigest() != digest:
        raise SystemExit(f'Unexpected input: {path.name}')
PY
mkdir "$OUTPUT"
O=$(realpath "$OUTPUT")
cp -a "$FEEDS" "$O/feeds"
cd "$F"
export GIT_ALLOW_PROTOCOL=file UNIXNU_UNIQUE_CHIP_ID
./unixnu defconfig tb365fc_defconfig -D "$D" --out "$O"
args=()
while IFS= read -r arg || [ -n "$arg" ]; do
    args+=("--kernel-arg=$arg")
done < "$D/patches/diag1178/kernel-args.txt"
./unixnu build payload -D "$D" --out "$O" --kernel "$K" --owner-trust-cache "$T" --data-ramdisk "$DATA" "${args[@]}"
I=$O/$B/payload/payload.img
mtype -i "$I" ::/EFI/UniXNU/Payloads/scratch-data.img | cmp - "$DATA"
python3 -I "$D/scripts/build-vendor-boot.py" --uefi "$U" --payload "$I" --kernel "$K" --trust "$T" --dtb "$DTB" --output "$O/diag1209-vendor_boot.img"
