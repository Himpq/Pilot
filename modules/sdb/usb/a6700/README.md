# A6700 2.00 USB network drivers

These five AArch64 Linux gadget modules are built from the
[Sony ILCE-6700 Ver.2.00 kernel source](https://oss.sony.net/Products/Linux/DI/ILCE-6700_Ver200.html)
using [kbuild.sh](../kbuild.sh) from [Pilot](https://github.com/Himpq/Pilot) (Himpq and Pilot contributors).
The kernel and its drivers retain their own [license](COPYING) and upstream
credits, including David Brownell, Robert Schwebel, Benedikt Spranger, Nokia
Corporation and Yauheni Kaliuta.

Source archive SHA-256 `fb39a21e67d6728e716adce36505f2b38ef8b37a76e3560025059371f373ec90`.
The build uses the archive's `.config` and the unmodified sources under
`drivers/usb/gadget/`. Both protocols share `function/u_ether.c`.
ECM uses `function/f_ecm.c` and `legacy/ether.c`. NCM uses
`function/f_ncm.c` and `legacy/ncm.c`.

To regenerate these files, prepare the local inputs listed in
[usb/build.sh](../build.sh) and run the following from the repository root.

```sh
bash modules/sdb/usb/build.sh
diff modules/sdb/usb/a6700/SHA256SUMS build/sdb-usb/SHA256SUMS
```

The isolated build checks the module layout, kernel version and imported
symbols against the camera, then runs the USB regression tests. Update
the five `.ko` files and `SHA256SUMS` together after verifying a driver change.
The ordinary cross build checks these hashes and embeds the modules directly
into `pilot_sdb.so`.
