#!/usr/bin/env bash
set -euo pipefail
root=$PWD
out=$root/artifacts
mkdir -p "$out"
exec > >(tee "$out/build.log") 2>&1
rev=cada7dcc685b133ba195843805bdd850a8d033cc
git clone --depth=1 --branch v1.0.1-rc1 https://github.com/UdayKhare09/jcow414-openwrt.git "$RUNNER_TEMP/rc1"
cd "$RUNNER_TEMP/rc1"
test "$(git rev-parse HEAD)" = "$rev"
printf 'source=%s\nbuilder=%s\n' "$rev" "$GITHUB_SHA" > "$out/source.txt"
mkdir -p feeds
while read -r type name url; do
    case "$name" in packages|luci) ;; *) continue ;; esac
    commit=${url##*^}
    git init -q "feeds/$name"
    git -C "feeds/$name" fetch --depth=1 "https://github.com/openwrt/$name.git" "$commit" ||
        git -C "feeds/$name" fetch --depth=1 "${url%^*}" "$commit"
    git -C "feeds/$name" checkout -q --detach "$commit"
    echo "$name=$commit" >> "$out/source.txt"
done < "$root/ci/uday-airtel-feeds.conf"
# Only index the already fetched, pinned feed trees.
grep -E '^src-git (packages|luci) ' "$root/ci/uday-airtel-feeds.conf" > feeds.conf
./scripts/feeds update -i
./scripts/feeds install -a
cp jcow414.defconfig .config
make defconfig
cp .config "$out/resolved.config"
grep -Fx CONFIG_TARGET_airoha_en7528_DEVICE_jiofiber_jcow414=y .config
jobs=$(nproc)
for step in tools/install toolchain/install target/linux/compile; do
  make -j"$jobs" "$step" || make -j1 V=s "$step"
done
kdir=$(realpath build_dir/target-*/linux-airoha_en7528/linux-6.18.55)
test -s "$kdir/Module.symvers"
cp "$kdir/.config" "$out/kernel.config"
cp "$kdir/.vermagic" "$out/kernel.abi"
cat "$out/kernel.abi"
export STAGING_DIR="$PWD/staging_dir"
export PATH="$PWD/staging_dir/host/bin:$PATH"
cc=( "$PWD"/staging_dir/toolchain-*/bin/mipsel-openwrt-*-gcc )
test -x "${cc[0]}"
prefix=${cc[0]%gcc}
mod="$RUNNER_TEMP/jcow-module"
mkdir -p "$mod"
cp "$root/diag/jcow_observe.c" "$mod/"
echo 'obj-m := jcow_observe.o' > "$mod/Makefile"
export PATH="$(dirname "${cc[0]}"):$PATH"
make -C "$kdir" M="$mod" ARCH=mips CROSS_COMPILE="$prefix" modules
"${prefix}strip" --strip-debug "$mod/jcow_observe.ko"
cp "$mod/jcow_observe.ko" "$out/"
"${prefix}readelf" -hASs "$out/jcow_observe.ko" > "$out/module-elf.txt"
grep -E 'vermagic=|depends=' <(strings "$out/jcow_observe.ko")
(cd "$out" && sha256sum jcow_observe.ko kernel.config kernel.abi > SHA256SUMS)
