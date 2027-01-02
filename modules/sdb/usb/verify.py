"""Check the gadget dependency closure against stock exports, then embed the verified modules."""
from pathlib import Path
import re
import subprocess


def output(*args):
    return subprocess.check_output(args, text=True)


def exports(path):
    return set(re.findall(r"\]\s+(\w+)", output("readelf", "-p", "__ksymtab_strings", path)))


def magic(path):
    return output("readelf", "-p", ".modinfo", path).split("vermagic=")[1].splitlines()[0].strip()


def module_layout(path):
    sections = output("readelf", "-SW", path)
    entry = next(line for line in sections.splitlines() if " .gnu.linkonce.this_module " in line)
    fields = entry.split("PROGBITS")[1].split()
    if path == "u_ether.ko":
        # This library has no module_init/module_exit callbacks.
        if ".rela.gnu.linkonce.this_module" in sections:
            raise SystemExit("Unexpected u_ether callbacks")
        return fields[2], fields[-1], []
    relocs = output("readelf", "-rW", path).split("'.rela.gnu.linkonce.this_module'")[1].split("\n\n")[0]
    offsets = re.findall(r"^([0-9a-f]+) .*R_AARCH64_ABS64\s+\w+\s+(\w+)", relocs, re.M)
    if len(offsets) != 2:
        raise SystemExit(f"{path} unexpected module init/exit layout")
    return fields[2], fields[-1], sorted(offsets)


stock = "/stock-kmod/libcomposite.ko"
kernel = set(re.findall(r" __ksymtab_(\w+)", Path("/System.map").read_text()))
drivers = ("u_ether", "usb_f_ecm", "g_ether", "usb_f_ncm", "g_ncm")
available = kernel | exports(stock)
reference = module_layout(stock)
for name in drivers:
    path = name + ".ko"
    layout = module_layout(path)
    if (magic(path) != magic(stock) or layout[:2] != reference[:2] or
            (name != "u_ether" and layout[2] != reference[2])):
        raise SystemExit(f"{name} kernel version or module layout mismatch")
    imports = set(re.findall(r"\bU (\w+)", output("nm", "-u", path)))
    if not imports or imports - available:
        raise SystemExit(f"{name} invalid or unresolved imports {imports - available}")
    print(f"{name} verified {len(imports)} imports")
    if name == "u_ether":
        available.update(exports(path))

with open("usb_images.h", "w") as header:
    for name in drivers:
        data = Path(name + ".ko").read_bytes()
        print(f"static const unsigned char image_{name}[] = {{", file=header)
        for i in range(0, len(data), 32):
            print(",".join(map(str, data[i:i+32])) + ",", file=header)
        print("};", file=header)
