import test from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { catalogText } from "../src/catalogI18n.ts";
import { MESSAGES } from "../src/i18n.ts";
const read = (file) => JSON.parse(readFileSync(new URL("../../" + file, import.meta.url), "utf8"));
const official = read("modules/modules.json").modules;
const community = read("community.json");
const filters = read("filters/catalog.json").filters;

test("German catalog covers all baseline module, community, port and filter descriptions", () => {
  for (const [entries, count] of [[official, 17], [community.modules, 4], [community.ports, 1], [filters, 17]]) {
    assert.equal(entries.length, count);
    for (const e of entries) {
      assert.notEqual(catalogText(e.description, "de"), e.description, e.id);
      if (e.notes) assert.notEqual(catalogText(e.notes, "de"), e.notes, e.id);
      if (e.status) assert.notEqual(catalogText(e.status, "de"), e.status, e.id);
      for (const tag of e.tags ?? []) assert.notEqual(catalogText(tag, "de"), tag, e.id);
      for (const rule of Object.values(e.compat ?? {})) {
        assert.notEqual(catalogText(rule.reason, "de"), rule.reason, e.id);
      }
    }
  }
});
test("new or changed remote text is preserved; other languages and upstream localization work", () => {
  for (const e of community.modules) {
    if (!e.notes) continue;
    const updated = e.notes + " NEW WARNING";
    assert.equal(catalogText(updated, "de"), updated);
    assert.equal(catalogText(e.notes, "en"), e.notes);
    assert.equal(catalogText(e.notes, "zh-CN"), e.notes);
    assert.equal(catalogText(e.notes, "de", "Neue offizielle Übersetzung"), "Neue offizielle Übersetzung");
  }
  assert.equal(catalogText("constructor", "de"), "constructor");
  assert.equal(catalogText("Unknown status", "de"), "Unknown status");
});
test("critical camera and compatibility claims are retained, with clear read/write labels", () => {
  const pre = community.modules.find((m) => m.id === "a6700-precapture");
  assert.match(catalogText(pre.description, "de"), /Firmware 2\.00.*AF-ON.*vollständigen Durchdrücken/);
  assert.match(catalogText(pre.notes, "de"), /pilot_menu_ui\.so.*Kompatibilität prüfen/);
  const comp = official.find((m) => m.id === "comp_photo");
  assert.match(catalogText(comp.description, "de"), /26-MP.*Fn-Menüs.*JPEG oder RAW\+JPEG/);
  const cine = community.modules.find((m) => m.id === "a6700-pilot-cine-ei");
  assert.match(catalogText(cine.notes, "de"), /NICHT sicher bei Akkuentnahme.*0x08D36D5C.*81 Bytes.*360 Bildern bei 50p/);
  assert.match(MESSAGES.de.stepVerify, /nur lesen/);
  assert.match(MESSAGES.de.stepWrite, /Firmware-Patch schreiben/);
});
