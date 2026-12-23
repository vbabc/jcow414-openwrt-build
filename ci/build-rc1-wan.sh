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
cp "$root/patches/930-416-jcow-wan-diagnostic.patch" target/linux/airoha/patches-6.18/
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
cat > .config <<'CFG'
CONFIG_TARGET_airoha=y
CONFIG_TARGET_airoha_en7528=y
CONFIG_TARGET_airoha_en7528_DEVICE_jiofiber_jcow414=y
CONFIG_TARGET_ROOTFS_INITRAMFS=y
# CONFIG_TARGET_ROOTFS_SQUASHFS is not set
CONFIG_PACKAGE_xpon-agent=y
CONFIG_PACKAGE_ppp=y
CONFIG_PACKAGE_ppp-mod-pppoe=y
CONFIG_PACKAGE_curl=y
CONFIG_PACKAGE_ca-bundle=y
CONFIG_PACKAGE_ethtool=y
CONFIG_PACKAGE_tc-tiny=y
CONFIG_PACKAGE_kmod-sched-cake=y
CONFIG_PACKAGE_tcpdump-mini=y
CONFIG_JSON_OVERVIEW_IMAGE_INFO=y
CFG
make defconfig
cp .config "$out/resolved.config"
for setting in TARGET_airoha_en7528_DEVICE_jiofiber_jcow414 TARGET_ROOTFS_INITRAMFS PACKAGE_xpon-agent PACKAGE_ppp-mod-pppoe; do
    grep -Fx "CONFIG_$setting=y" .config
done
jobs=$(nproc)
make -j8 download > "$out/download.log" 2>&1 || tail -40 "$out/download.log"
make -j"$jobs" || make -j1 V=s
target=bin/targets/airoha/en7528
find "$target" -maxdepth 1 -type f -printf '%f %s\n' > "$out/images.txt"
images=("$target"/*jcow414*initramfs*.bin)
test "${#images[@]}" -eq 1 && test -s "${images[0]}"
cp "${images[0]}" "$out/"
for module in airoha_eth airoha_xpon; do
    obj=$(find build_dir/target-*/linux-airoha_en7528/linux-*/drivers/net/ethernet/airoha -name "$module.o" -print -quit)
    test -s "$obj"
    strings "$obj" > "$RUNNER_TEMP/$module.strings"
done
grep -F jcow_wan_buffers "$RUNNER_TEMP/airoha_eth.strings"
grep -F jcow_wan_stats "$RUNNER_TEMP/airoha_xpon.strings"
(cd "$out" && sha256sum *.bin > SHA256SUMS)
