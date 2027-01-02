#!/usr/bin/env bash
# Run inside the network-isolated USB builder with its generated usb_images.h.
set -euo pipefail
gcc -Wall -Wextra -Werror -std=c11 -O2 -DPILOT_MODEL_A6700 -DPILOT_SDB_USB \
    -I. -I/pilot/sdk -I/pilot/patch -I/pilot/modules/menu_ui -I/pilot/tools/runtime \
    /pilot/modules/sdb/tests/test_sdb_usb.c /pilot/tools/runtime/pilot_sha256.c \
    -Wl,--wrap=uname,--wrap=opendir,--wrap=dl_iterate_phdr,--wrap=access,--wrap=open,--wrap=fopen,--wrap=syscall \
    -Wl,--export-dynamic-symbol=pilot_ui_set_rid_override_v1 \
    -Wl,--wrap=ioctl,--wrap=setsockopt,--wrap=bind -pthread -ldl -o test_usb
mkdir -p udc/mock
printf 'USB_UDC_NAME=dwc3\n' > free
printf 'USB_UDC_NAME=dwc3\nUSB_UDC_DRIVER=mtp\n' > occupied
printf '02:67:00:55:55:02\n' > address
printf 'USB_HOST=0\nUSB=1\n' > connected
printf 'USB_HOST=1\nUSB=0\n' > disconnected
printf '1\n' > carrier
./test_usb
