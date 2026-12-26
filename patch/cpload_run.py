"""Sony USB transport used by Pilot camera tools."""
import errno, json, os, subprocess, sys, time, weakref
from pathlib import Path
try:
    # Resolve the bundled libusb-1.0.dll directory from the installed package: venv and conda
    # layouts do not put site-packages next to the interpreter executable.
    import libusb_package
    _dlls = Path(libusb_package.__file__).resolve().parent
except ImportError:
    _dlls = Path(sys.prefix) / "Lib" / "site-packages" / "libusb_package"
if _dlls.is_dir():
    os.environ["PATH"] = str(_dlls) + os.pathsep + os.environ.get("PATH", "")
    if hasattr(os, "add_dll_directory"):  # Python 3.8+ ignores PATH for ctypes-loaded DLLs
        os.add_dll_directory(str(_dlls))
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools" / "vendor" / "pmca-re"))
import usb.util
from pmca.usb.sony import SONY_ID_VENDOR, SonySenserAuthDevice, SonySenserCamera, SonySenserDevice
from pmca.usb.driver.generic import GenericUsbDriver, MscBbbDriver
from pmca.usb.driver.generic import libusb as pmca_libusb
from pmca.usb import MscDevice
SVC_PID = 0x0336

def log(msg):
    try:
        print(msg, flush=True)
    except UnicodeEncodeError:
        print(msg.encode("gbk", "replace").decode("gbk"), flush=True)


def dev_key(dev):
    # Bus plus address is stable across reconnects; a bare address can repeat on another bus.
    inner = getattr(dev, "handle", None) or getattr(dev, "dev", None) or dev
    bus = getattr(inner, "bus", None)
    address = getattr(inner, "address", None)
    if bus is not None or address is not None:
        return (bus, address)
    return hex(id(dev))


def open_libusb():
    contexts = [pmca_libusb.MscContext(), pmca_libusb.VendorSpecificContext()]
    if sys.platform == "darwin":
        for ctx in contexts:
            # Do not keep disconnected devices alive across USB re-enumeration.
            ctx.open_drivers = weakref.WeakSet()
    return contexts


# Windows disk detection is not proof of raw USB transport availability.
# Upstream PMCA-RE native Windows-MSC only exposes SCSI pass-through; the
# Senser switch needs a vendor control request and direct bulk transfers.
def windows_sony_bindings():
    """Return present Sony USB PID/service pairs, not staged INF packages."""
    if sys.platform != "win32":
        return None
    script = r"""
$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [System.Text.UTF8Encoding]::new($false)
$filter = "Present = TRUE AND PNPDeviceID LIKE 'USB\\VID[_]054C&PID[_]%'"
$items = @(Get-CimInstance Win32_PnPEntity -Filter $filter -Property PNPDeviceID,Service -ErrorAction Stop | ForEach-Object {
    $pidText = [regex]::Match($_.PNPDeviceID, 'PID_([0-9A-Fa-f]{4})').Groups[1].Value
    if ($pidText) { [pscustomobject]@{ pid = $pidText; service = [string]$_.Service } }
})
ConvertTo-Json -InputObject $items -Compress
"""
    try:
        result = subprocess.run(
            ["powershell.exe", "-NoProfile", "-NonInteractive", "-Command", script],
            capture_output=True, encoding="utf-8", errors="replace", timeout=8,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
        )
        if result.returncode:
            return None
        rows = json.loads(result.stdout)
        return [(int(row["pid"], 16), row["service"].strip()) for row in rows]
    except (OSError, ValueError, TypeError, KeyError, AttributeError, subprocess.TimeoutExpired):
        return None


def windows_transport_error(stage, bindings=None):
    """Explain the two driver bindings; never change a Windows driver."""
    if bindings is None:
        bindings = windows_sony_bindings()
    if bindings is None:
        return None
    service = [driver for pid, driver in bindings if pid == SVC_PID]
    msc = [(pid, driver) for pid, driver in bindings if pid != SVC_PID and driver.lower() == "usbstor"]
    raw = {"winusb", "libusb0", "libusbk"}
    if service:
        if not any(driver.lower() in raw for driver in service):
            return ("Sony service device 054C:0336 is present, but no active raw USB driver "
                    "binding was found. Install/bind the service-mode WinUSB driver, then retry. "
                    "A staged INF package alone is not an active binding.")
        return ("Sony service device 054C:0336 is present with a raw USB driver, but cannot "
                "be opened/authenticated. Close other camera tools, reconnect, and check its "
                "active driver; do not replace the SD-card driver automatically.")
    if stage == "service":
        return ("service identity 054C:0336 did not enumerate within 25 s. Confirm the "
                "camera has switched modes; the service-mode driver package may be staged "
                "but cannot bind until the device appears.")
    if msc:
        ids = ", ".join("054C:%04X" % pid for pid, _ in msc)
        return ("Sony MSC device %s is present with USBSTOR. Windows can read the SD card, "
                "but the service-mode switch requires raw USB access to this normal-mode "
                "device as well as to 054C:0336. A native SCSI/MSC backend cannot perform "
                "the vendor-control and bulk handshake. Prepare a compatible raw USB "
                "driver for the exact camera device, or use Linux/macOS if you wish to "
                "retain USBSTOR. Restore USBSTOR afterwards for normal mass-storage access." % ids)
    if bindings:
        return ("Sony USB device is present but unavailable to the raw USB transport. "
                "Check the camera USB mode and active driver binding (normal MSC and "
                "service 054C:0336 are separate devices).")
    return None


def list_sony(ctxs, quiet=False):
    found = []
    for ctx in ctxs:
        try:
            for dev in ctx.listDevices(SONY_ID_VENDOR):
                try:
                    drv = ctx.openDevice(dev)
                    if sys.platform == "darwin":
                        ctx.open_drivers.add(drv)
                    found.append((dev, ctx, drv))
                except Exception as e:
                    if not quiet:
                        log("     (open failed) %r" % (e,))
        except Exception as e:
            if not quiet:
                log("     (context failed) %r" % (e,))
    seen = set()
    uniq = []
    for dev, ctx, drv in found:
        k = dev_key(dev)
        if k not in seen:
            seen.add(k)
            uniq.append((dev, ctx, drv))
    return uniq


def try_auth(drv):
    a = SonySenserAuthDevice(drv)
    try:
        a.start()
    except Exception:
        pass
    a.authenticate()
    return a


def usb_reset_dev(drv):
    d = getattr(getattr(drv, "backend", None), "dev", None)
    if d is None:
        d = getattr(drv, "dev", None)
    if d is None:
        d = getattr(getattr(drv, "dev", None), "dev", None)
    if d is None or not hasattr(d, "reset"):
        raise RuntimeError("cannot find the pyusb device object")
    try:
        usb.util.dispose_resources(d)
    except Exception:
        pass
    d.reset()
    time.sleep(2.5)


def auth_with_recover(ctxs, drv):
    try:
        return try_auth(drv), drv
    except Exception as e:
        if sys.platform == "darwin" and getattr(e.__context__ or e, "errno", None) == errno.ENODEV:
            raise RuntimeError("USB device disconnected. Select Mass Storage mode on the camera and try again") from e
        log("authentication failed (%r); USB reset and one retry ..." % (e,))
        try:
            usb_reset_dev(drv)
        except Exception as e2:
            log("reset failed: %r" % (e2,))
        time.sleep(1.0)
        for dev, ctx, drv2 in list_sony(ctxs, quiet=True):
            if drv2.getId()[1] == drv.getId()[1]:
                return try_auth(drv2), drv2
        raise RuntimeError("device did not come back after reset")


def set_timeout_20s(drv):
    for chain in (("backend", "dev"), ("dev",)):
        obj = drv
        for attr in chain:
            obj = getattr(obj, attr, None)
            if obj is None:
                break
        if obj is not None and hasattr(obj, "default_timeout"):
            obj.default_timeout = 20000


class Session:
    def __init__(self, skip_hasp=False):
        # readHasp() crosses into a private API.  Callers that must stay on the
        # documented Jiritsu channel pass skip_hasp=True and get an identical
        # session without that call.
        self.skip_hasp = skip_hasp

    def __enter__(self):
        self.healthy = True
        self.ctxs = open_libusb()
        try:
            return self._connect()
        except BaseException:
            # Python does not call __exit__ if __enter__ raises.
            if sys.platform == "darwin":
                self.__exit__(*sys.exc_info())
            raise

    def _connect(self):
        devs = list_sony(self.ctxs)
        log("visible Sony devices: %d" % len(devs))
        for dev, ctx, drv in devs:
            log("  id = %s" % (drv.getId(),))

        svc = [(d, c, r) for (d, c, r) in devs if r.getId()[1] == SVC_PID]
        if svc:
            log("service identity already present -- authenticating directly")
            self.auth, self.drv = auth_with_recover(self.ctxs, svc[0][2])
        else:
            msc = None
            for d, c, drv in devs:
                if isinstance(drv, (MscBbbDriver, GenericUsbDriver)):
                    try:
                        info = MscDevice(drv).getDeviceInfo()
                        man = getattr(info, "manufacturer", "")
                        if isinstance(man, (bytes, bytearray)):
                            man = man.decode("utf-8", "ignore")
                        if "Sony" in str(man):
                            msc = drv
                            log("MSC device: pid=0x%04X model=%s"
                                % (drv.getId()[1], getattr(info, "model", "?")))
                            break
                    except Exception as exc:
                        if sys.platform == "darwin":
                            log("MSC probe failed: %r" % (exc.__cause__ or exc.__context__ or exc,))
                        continue
            if msc is None:
                if sys.platform == "win32":
                    message = windows_transport_error("initial")
                    if message:
                        raise RuntimeError(message)
                raise RuntimeError("no Sony MSC camera and no service identity; set the camera "
                                   "to the mass-storage style USB mode and replug the cable")
            log("asking the camera to raise the service identity ...")
            auth = SonySenserAuthDevice(msc)
            try:
                auth.start()
            except Exception as e:
                log("start warning: %r" % (e,))
            auth.authenticate()
            log("round 1 authentication passed")
            if os.environ.get("PILOT_SKIP_AUTH_STOP") == "1":
                log("skip senser stop after round 1 (diagnostic)")
            else:
                try:
                    auth.stop()
                except Exception:
                    pass
            senser = None
            t0 = time.time()
            while time.time() - t0 < 25:
                time.sleep(1.0)
                for d, c, drv in list_sony(self.ctxs, quiet=True):
                    if drv.getId()[1] == SVC_PID:
                        try:
                            self.auth = try_auth(drv)
                            self.drv = drv
                            senser = True
                            break
                        except Exception as e:
                            log("  0x0336 authentication failed %r, retrying" % (e,))
                if senser:
                    break
            if not senser:
                if sys.platform == "win32":
                    message = windows_transport_error("service")
                    if message:
                        raise RuntimeError(message)
                raise RuntimeError("service identity 0x0336 did not appear within 25 s "
                                   "(check the Zadig driver for 054C:0336)")
            log("round 2 authentication passed")

        set_timeout_20s(self.drv)
        self.channel = SonySenserDevice(self.auth.driver)
        self.camera = SonySenserCamera(self.channel)
        # dscan_run does this warm-up after auth; without it the first
        # Jiritsu command can stall on the service channel.
        if not self.skip_hasp:
            try:
                self.camera.readHasp()
            except Exception as e:
                log("readHasp warning: %r" % (e,))
        return self

    def __exit__(self, *args):
        if getattr(self, "healthy", False):
            try:
                self.auth.stop()
            except Exception:
                pass
        if sys.platform == "darwin":
            self.healthy = False
            for ctx in self.ctxs:
                for drv in list(ctx.open_drivers):
                    try:
                        usb.util.dispose_resources(drv.backend.dev)
                    except Exception as exc:
                        log("USB close warning: %r" % (exc,))

    def call(self, fn, *args):
        if not self.healthy:
            raise RuntimeError("session state is unknown; stopping further commands")
        try:
            return fn(*args)
        except Exception:
            self.healthy = False
            raise

    def jiritsu(self, cmd, data=b"", missing=False):
        if cmd not in (15, 16, 17, 18):
            raise ValueError("jiritsu command not allowed")
        response, out = self.call(self.channel.sendSenserPacket, 0x40,
                                  bytes.fromhex("0110") + bytes([cmd, 0]) + data)
        if response or len(out) < 4:
            raise RuntimeError("malformed Jiritsu response %r" % (response,))
        status = int.from_bytes(out[0:4], "little")
        if missing and status == 0x10000006:
            return None
        if status:
            raise RuntimeError("Jiritsu status 0x%x" % status)
        return out[4:]

    def select(self, path):
        if not path.startswith("/tmp/jiritsu/") or "\0" in path or len(path) > 510:
            raise ValueError("path not allowed")
        self.jiritsu(15, b"\0" + path.encode("ascii") + b"\0")

    def read(self, name, missing=False):
        self.select("/tmp/jiritsu/" + name)
        return self.jiritsu(17, b"\0\xff\0", missing)

    def read_path(self, path, missing=False):
        self.select(path)
        return self.jiritsu(17, b"\0\xff\0", missing)
