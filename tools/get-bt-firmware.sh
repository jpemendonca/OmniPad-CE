#!/bin/sh
# Downloads the Realtek Bluetooth firmware OmniPad embeds (from linux-firmware) into firmware/rtl_bt.
# Redistributable binary under linux-firmware's LICENCE.rtlwifi_firmware.txt; not kept in this repo.
set -e
cd "$(dirname "$0")/.."
mkdir -p firmware/rtl_bt
base=https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/plain
get() {
    curl -sSfL -o "firmware/rtl_bt/$2" "$base/$1"
    echo "$2: $(wc -c < "firmware/rtl_bt/$2") bytes"
}
get rtl_bt/rtl8761bu_fw.bin rtl8761bu_fw.bin
get rtl_bt/rtl8761bu_config.bin rtl8761bu_config.bin
# linux-firmware spells it with a hyphen; releases publish it with an underscore
get LICENSES/LICENCE.rtlwifi-firmware.txt LICENCE.rtlwifi_firmware.txt
