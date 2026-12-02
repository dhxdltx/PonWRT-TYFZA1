#!/bin/sh
# Multi-ONU (Slots 0..15) FTTR OLT bring-up & ME 130 OMCI auto-provisioning daemon
DIR=/usr/lib/fttr
FPGA=$DIR/fpga_tool
OMCI=$DIR/fttr_transaction_probe
DISC=$DIR/fttr_discovery_probe
REPAIR=$DIR/fttr_link_repair
LOG_TAG=fttr-olt

log() {
    logger -t "$LOG_TAG" "$1"
    echo "[$(date '+%H:%M:%S')] $1" >> /tmp/fttr-olt.log
}

rd_fpga() {
    $FPGA r "$1" 2>/dev/null | awk '{print $NF}'
}

ensure_optics_file() {
    if [ -s "$DIR/rtkoltbosa_k.bin" ]; then
        ln -sf "$DIR/rtkoltbosa_k.bin" /tmp/rtkoltbosa_k.bin
        return 0
    fi
    if [ -x /usr/libexec/tyfza1-factory-source ]; then
        /usr/libexec/tyfza1-factory-source /tmp/fttr-factory-source >/dev/null 2>&1 || true
        if [ -s /tmp/fttr-factory-source/rtkoltbosa_k.bin ]; then
            cp /tmp/fttr-factory-source/rtkoltbosa_k.bin "$DIR/rtkoltbosa_k.bin"
            ln -sf "$DIR/rtkoltbosa_k.bin" /tmp/rtkoltbosa_k.bin
            log "Recovered per-device factory optics calibration (rtkoltbosa_k.bin)."
            return 0
        fi
    fi
    return 1
}

ensure_slot_bridge() {
    gem=$((256 + $1))
    ip link set fttr0 up 2>/dev/null || return 1
    ip link set molt_omci up 2>/dev/null || true
    ip link show "fttr0.$gem" >/dev/null 2>&1 || ip link add link fttr0 name "fttr0.$gem" type vlan id "$gem"
    ip link set "fttr0.$gem" up 2>/dev/null || true
    ip link show "fttr0.$gem.43" >/dev/null 2>&1 || ip link add link "fttr0.$gem" name "fttr0.$gem.43" type vlan id 43
    ip link set "fttr0.$gem.43" up 2>/dev/null || true
    if [ -d /sys/class/net/br-lan ]; then
        brctl delif br-lan fttr0 2>/dev/null || true
        brctl delif br-lan "fttr0.$gem" 2>/dev/null || true
        brctl show br-lan 2>/dev/null | grep -q "fttr0\.${gem}\.43" || brctl addif br-lan "fttr0.$gem.43" 2>/dev/null || true
    fi
}

ensure_xge_mac_fix() {
    cur=$(devmem 0x4f430b200 32 2>/dev/null)
    if [ "$cur" != "0x0000000C" ]; then
        devmem 0x4f430b200 32 0x0000000c >/dev/null 2>&1
    fi
}

apply_slot_dba() {
    s=$1
    base=$((0x41000 + s * 32))
    $FPGA w 0x40024 0 >/dev/null 2>&1
    $FPGA w $(printf "0x%x" $base) 0x003c003c >/dev/null 2>&1
    $FPGA w $(printf "0x%x" $((base + 1))) 0 >/dev/null 2>&1
    $FPGA w $(printf "0x%x" $((base + 2))) 0 >/dev/null 2>&1
    $FPGA w $(printf "0x%x" $((base + 4))) 0x00004bf0 >/dev/null 2>&1
    $FPGA w $(printf "0x%x" $((base + 5))) 0 >/dev/null 2>&1
    $FPGA w $(printf "0x%x" $((base + 6))) 0 >/dev/null 2>&1
    $FPGA w 0x40006 5 >/dev/null 2>&1
}

is_slot_o5() {
    reg=$(printf "0x%x" $((0x40803 + $1 * 4)))
    v=$(rd_fpga "$reg")
    [ -z "$v" ] && return 1
    [ $(( v & 3 )) -eq 3 ]
}

is_slot_provisioned() {
    s=$1
    alloc=$((257 + s * 8))
    alloc_hex=$(printf "%04x" $alloc)
    gem=$((256 + s))
    gem_hex=$(printf "0x%04x" $gem)
    p1=$($OMCI "$s" 1 0x4001 0 0x49 0 262 0x8000 c000 2>/dev/null | grep "PDU " | awk '{print $2}')
    case "$p1" in
        ????????????????00c000${alloc_hex}*) ;;
        *) return 1 ;;
    esac
    p2=$($OMCI "$s" 1 0x4002 0 0x49 0 130 "$gem_hex" 8000 2>/dev/null | grep "PDU " | awk '{print $2}')
    case "$p2" in
        ????????????????00*) return 0 ;;
        *) return 1 ;;
    esac
}

provision_slot() {
    s=$1
    alloc=$((257 + s * 8))
    gem=$((256 + s))
    alloc_hex=$(printf "%04x" $alloc)
    gem_hex=$(printf "%04x" $gem)
    # ITU-T G.984.3 Assign_Alloc-ID: [ONU-ID:8][0x0A:8][Alloc[11:4]:8][Alloc[3:0]<<4:8]
    w0=$(printf "0x%02x0a%02x%02x" $s $((alloc >> 4)) $(((alloc & 15) << 4)))
    log "Provisioning Slot $s (ONU=$s, Alloc-ID=$alloc, GEM=$gem, fttr0.$gem.43)..."
    apply_slot_dba "$s"
    ensure_slot_bridge "$s"
    for i in 1 2 3; do
        $DISC --send "$w0" 0x01000000 0x00000000 >/dev/null 2>&1
    done
    sleep 1

    $OMCI "$s" 1 0x4101 0 0x48 0 262 0x8000 "8000${alloc_hex}" >/dev/null 2>&1
    $OMCI "$s" 1 0x4102 0 0x44 0 45  0x0001 0001008000140002000f0000 >/dev/null 2>&1
    $OMCI "$s" 1 0x4103 0 0x44 0 130 "0x$gem_hex" ffffffffffffffffffffffffffffffffffff010000 >/dev/null 2>&1
    $OMCI "$s" 1 0x4104 0 0x44 0 268 "0x$gem_hex" "${gem_hex}800003800000000000000000" >/dev/null 2>&1
    $OMCI "$s" 1 0x4105 0 0x44 0 266 "0x$gem_hex" "${gem_hex}05${gem_hex}00000001" >/dev/null 2>&1
    $OMCI "$s" 1 0x4106 0 0x48 0 130 "0x$gem_hex" "7f80${gem_hex}${gem_hex}${gem_hex}${gem_hex}${gem_hex}${gem_hex}${gem_hex}${gem_hex}" >/dev/null 2>&1
    $OMCI "$s" 1 0x4107 0 0x44 0 47  "0x$gem_hex" "00010103${gem_hex}0000000100000000" >/dev/null 2>&1

    $OMCI "$s" 1 0x4108 0 0x44 0 47  0x0201 0001020b06010000000100000000 >/dev/null 2>&1
    $OMCI "$s" 1 0x4109 0 0x44 0 171 0x0201 0a0601 >/dev/null 2>&1
    $OMCI "$s" 1 0x410a 0 0x48 0 171 0x0201 38008100810000 >/dev/null 2>&1
    $OMCI "$s" 1 0x410b 0 0x48 0 171 0x0201 0400f8000000f8000000000f0000000f0000 >/dev/null 2>&1
    $OMCI "$s" 1 0x410c 0 0x48 0 171 0x0201 0400f8000000e8000000000f0000000f0000 >/dev/null 2>&1

    tx=16656
    for spec in "0205:05:0105" "0202:06:0101" "0203:07:0103" "0204:08:0104"; do
        br=$(echo "$spec" | cut -d: -f1)
        pn=$(echo "$spec" | cut -d: -f2)
        un=$(echo "$spec" | cut -d: -f3)
        tx=$((tx+1)); $OMCI "$s" 1 $tx 0 0x44 0 47  "0x$br" "0001${pn}01${un}0000000100000000" >/dev/null 2>&1
        tx=$((tx+1)); $OMCI "$s" 1 $tx 0 0x44 0 171 "0x$br" "02${un}" >/dev/null 2>&1
        tx=$((tx+1)); $OMCI "$s" 1 $tx 0 0x48 0 171 "0x$br" "38008100810000" >/dev/null 2>&1
        tx=$((tx+1)); $OMCI "$s" 1 $tx 0 0x48 0 171 "0x$br" "0400f8000000f8000000000f0000000f0000" >/dev/null 2>&1
        tx=$((tx+1)); $OMCI "$s" 1 $tx 0 0x48 0 171 "0x$br" "0400f8000000e8000000000f0000000f0000" >/dev/null 2>&1
    done
    log "Slot $s OMCI provisioning completed."
}

update_los_led() {
    if [ "$(cat /sys/class/net/pon0/carrier 2>/dev/null)" != "1" ]; then
        if ! grep -q '\[timer\]' /sys/class/leds/LED_LOS/trigger 2>/dev/null; then
            echo timer > /sys/class/leds/LED_LOS/trigger 2>/dev/null || true
            echo 120 > /sys/class/leds/LED_LOS/delay_on 2>/dev/null || true
            echo 120 > /sys/class/leds/LED_LOS/delay_off 2>/dev/null || true
        fi
    else
        echo none > /sys/class/leds/LED_LOS/trigger 2>/dev/null || true
        echo 0 > /sys/class/leds/LED_LOS/brightness 2>/dev/null || true
    fi
}

log "Starting Multi-ONU FTTR OLT persistent service (Slots 0..15)..."
ensure_optics_file
update_los_led

if ! grep -q '^tyfza1_fttr_ni ' /proc/modules; then
    insmod "$DIR/tyfza1-fttr-ni.ko"
    sleep 1
fi

w=0
while [ ! -d /sys/class/net/br-lan ] && [ $w -lt 15 ]; do
    sleep 1
    w=$((w+1))
done
ensure_slot_bridge 0

if ! is_slot_o5 0; then
    log "Cold boot detected; initializing transport & factory optics..."
    $REPAIR --initialize-transport >/tmp/fttr-init.log 2>&1
    ensure_xge_mac_fix
    [ -s /tmp/rtkoltbosa_k.bin ] && $REPAIR --factory-optics >>/tmp/fttr-init.log 2>&1
    apply_slot_dba 0
else
    log "Active O5 link preserved; enforcing register & DBA fixes."
    ensure_xge_mac_fix
    apply_slot_dba 0
fi

while true; do
    ensure_xge_mac_fix
    update_los_led
    any_o5=0
    for s in 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15; do
        if is_slot_o5 "$s"; then
            any_o5=1
            ensure_slot_bridge "$s"
            if ! is_slot_provisioned "$s"; then
                provision_slot "$s"
            fi
        fi
    done
    if [ "$any_o5" -eq 1 ]; then
        $FPGA w 0x80 0x00209249 >/dev/null 2>&1
    else
        $FPGA w 0x80 0x00249249 >/dev/null 2>&1
    fi
    sleep 10
done
