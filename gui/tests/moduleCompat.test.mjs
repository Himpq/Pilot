import test from "node:test";
import assert from "node:assert/strict";
import { planModuleUpdates, collectUpdatableModules } from "../src/moduleCompat.ts";

const entry = (id, requires = [], compat = {}) => ({
  id, name: id, modules: [id + ".so"], version: "2.0.0", requires, compat,
  devices: ["a6700"], downloadUrl: "https://example.org/" + id + ".so",
});
const local = (name, version = "1.0.0", enabled = true) =>
  ({ name: name + ".so", version, enabled, onDisk: true, sha256: "local" });
const ui = entry("menu_ui");
const video = entry("video", ["menu_ui.so"]);
const utils = entry("utils", ["menu_ui.so"]);
function plan(catalog, installed) {
  const targets = collectUpdatableModules(installed, catalog, "a6700");
  return planModuleUpdates(targets, installed, catalog, "a6700", "en");
}
test("install shared transitive dependencies once before consumers", () => {
  const result = plan([video, utils, entry("menu_ui", ["core.so"]), entry("core")],
    [local("video"), local("utils")]);
  assert.deepEqual(result.actionQueue.map(m => m.id), ["core", "menu_ui", "video", "utils"]);
  assert.equal(result.issues.length, 3);
});
test("enable current dependency without reinstalling it", () => {
  const result = plan([video, ui], [local("video"), local("menu_ui", "2.0.0", false)]);
  assert.deepEqual(result.enableFiles, ["menu_ui.so"]);
  assert.deepEqual(result.actionQueue, [video]);
});
test("missing artifact, wrong model and cyclic dependency block the entire batch", () => {
  for (const dep of [{...ui, downloadUrl: ""}, {...ui, devices: ["fx30"]}, entry("menu_ui", ["video.so"])]) {
    const result = plan([video, dep], [local("video")]);
    assert.ok(result.blocked.length);
    assert.deepEqual(result.actionQueue, []);
  }
});
test("unknown builds are never overwritten to satisfy a version constraint", () => {
  const consumer = entry("video", [], {"utils.so": {minVersion: "2.0.0"}});
  const result = plan([consumer, utils], [local("video"), local("utils", "")]);
  assert.deepEqual(result.blocked, ["utils.so"]);
  assert.deepEqual(result.actionQueue, []);
});
test("scheduled modules must also satisfy each other's minimum versions", () => {
  const consumer = entry("video", ["menu_ui.so"], {"menu_ui.so": {minVersion: "3.0.0"}});
  assert.deepEqual(plan([consumer, ui], [local("video")]).blocked, ["menu_ui.so"]);
});
test("newer, same-version custom and unknown builds stay off the update list", () => {
  for (const version of ["3.0.0", "2.0.0", ""]) {
    assert.deepEqual(plan([ui], [local("menu_ui", version)]).actionQueue, []);
  }
});
