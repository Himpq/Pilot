import test from "node:test";
import assert from "node:assert/strict";
import { MESSAGES, loadInitialLang } from "../src/i18n.ts";
import { getEntryDisplayName } from "../src/moduleCompat.ts";

test("all German message keys match the English and Chinese catalogs", () => {
  const keys = Object.keys(MESSAGES.en).sort();
  for (const lang of ["zh-CN", "de"]) {
    assert.deepEqual(Object.keys(MESSAGES[lang]).sort(), keys);
    for (const key of keys) {
      const expected = MESSAGES.en[key];
      const actual = MESSAGES[lang][key];
      assert.equal(typeof actual, typeof expected, `${lang}:${key}`);
      if (typeof expected === "function") {
        assert.equal(actual.length, expected.length, `${lang}:${key} arity`);
      } else {
        assert.ok(actual.trim().length, `${lang}:${key} is empty`);
      }
    }
  }
});

test("German warnings preserve critical identifiers, paths and instructions", () => {
  const de = MESSAGES.de;
  assert.match(de.driverMscHint, /0E76.*USBSTOR.*Service-Modus.*PMCA-RE.*Linux\/macOS/);
  assert.match(de.driverConfirmMsg, /054C:0336/);
  assert.match(de.usbMismatchBlocked("ILCE-6700", "FX30"), /ILCE-6700.*FX30/);
  assert.match(de.confirmApInstallDso("/usr/lib/pilot.so"), /\/usr\/lib\/pilot\.so.*USB-Verbindung.*Akku/s);
  assert.match(de.confirmCpInstall, /\/cp\/cpapp-b\.bin.*mindestens 10 Sekunden/s);
  assert.match(de.confirmApRestore, /4 gepatchten Bereiche/);
  assert.match(de.confirmCpRestore, /2 gepatchten UIPC-v4-Bereiche/);
  assert.match(de.confirmCleanForeign("session", ["backup.bin"]), /backup\.bin.*data\/gui-device-state\/session\//s);
  assert.match(de.replaceWarnDowngrade("D:", "test.so"), /D:\\pilot\\test\.so.*SHA-256/s);
  assert.equal(de.compatMissingDep("Consumer", "Module", "1.2.3").includes("v1.2.3"), true);
  assert.match(de.compatUnknown("Consumer", "Module", "1.0", "Reason"), /Reason/);
  assert.match(de.filterInstalledToast("My Filter", "D:"), /D:\\pilot\\modules\\pilot_utils/);
  assert.equal(de.unitCount(1), "1 Gerät");
  assert.equal(de.unitCount(2), "2 Geräte");
});

test("persisted language is restored and invalid settings retain the existing default", () => {
  const original = Object.getOwnPropertyDescriptor(globalThis, "localStorage");
  try {
    for (const saved of ["de", "en", "zh-CN", "fr", null]) {
      Object.defineProperty(globalThis, "localStorage", {
        configurable: true, value: { getItem: () => saved },
      });
      assert.equal(loadInitialLang(), ["de", "en", "zh-CN"].includes(saved) ? saved : "zh-CN");
    }
    Object.defineProperty(globalThis, "localStorage", {
      configurable: true, value: { getItem: () => { throw new Error("unavailable"); } },
    });
    assert.equal(loadInitialLang(), "zh-CN");
  } finally {
    if (original) Object.defineProperty(globalThis, "localStorage", original);
    else delete globalThis.localStorage;
  }
});

test("localized catalog name falls back to original when German is unavailable", () => {
  const entry = { name: "Original", i18n: { de: { name: "Übersetzt" }, "zh-CN": { name: "中文" } } };
  assert.equal(getEntryDisplayName(entry, "de"), "Übersetzt");
  assert.equal(getEntryDisplayName(entry, "en"), "Original");
  assert.equal(getEntryDisplayName(entry, "zh-CN"), "中文");
  assert.equal(getEntryDisplayName({ name: "Original" }, "de"), "Original");
});
