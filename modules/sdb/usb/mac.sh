#!/bin/bash
# Temporary IPv4 alias only. Never select an interface by its en number alone.
set -eu
pilot=$(cd "$(dirname "$0")/../../.." && pwd)
host=192.168.77.1
camera=192.168.77.2
# ifconfig can mask link addresses. Match the hardware port by the host
# MAC shared by ECM and NCM, then require one live interface below.
nic=$(/usr/sbin/networksetup -listallhardwareports | awk -v mac="02:67:00:55:55:01" '
    /^Hardware Port:/ {dev=""}
    /^Device:/ {dev=$2}
    /^Ethernet Address:/ && tolower($3) == mac {print dev}')
if ! [[ $nic =~ ^en[0-9]+$ ]]; then
    echo "Expected one Pilot USB network interface. Check the cable and SDB status." >&2
    exit 1
fi
configured() {
    /sbin/ifconfig "$nic" | awk -v ip="$host" '$1=="inet" && $2==ip && $4=="0xfffffffc" {ok=1} END {exit !ok}'
}
case ${1:-status} in
    up)
        if ! /sbin/ifconfig "$nic" | grep -Eq 'status: active$'; then
            echo "Pilot USB link is down. Check the cable and SDB status." >&2
            exit 1
        fi
        if ! configured; then
            if /sbin/ifconfig -a | grep -Eq 'inet 192\.168\.77\.[0-3] '; then
                echo "USB subnet already in use" >&2
                exit 1
            fi
            sudo /sbin/ifconfig "$nic" inet "$host" netmask 255.255.255.252 alias up
            configured
        fi
        echo "Pilot USB on $nic ($host)"
        ;;
    down)
        if configured; then sudo /sbin/ifconfig "$nic" inet "$host" -alias; fi
        ;;
    ping)
        configured || { echo "Run $0 up first" >&2; exit 1; }
        /sbin/route -n get "$camera" | grep -Eq "interface: $nic$" || {
            echo "The route to the camera does not use Pilot USB" >&2; exit 1;
        }
        exec python3 "$pilot/tools/sdb.py" "$camera" ping
        ;;
    status) /sbin/ifconfig "$nic" ;;
    *) echo "Usage: $0 [status|up|ping|down]" >&2; exit 2 ;;
esac
