import test from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import {
  DISMISSED_ANNOUNCEMENT_IDS_KEY,
  DISMISSED_ANNOUNCEMENT_IDS_LIMIT,
  announcementBorderColor,
  announcementSeverityClass,
  announcementTagClass,
  isAnnouncementVisible,
  isPopupAnnouncement,
  loadDismissedAnnouncementIds,
  pickLocalized,
  saveDismissedAnnouncementIds,
  withDismissedAnnouncementId,
} from "../src/announcements.ts";

function makeAnnouncement(overrides = {}) {
  return {
    id: "2027-01-01",
    date: "2027-01-01",
    enabled: true,
    severity: "info",
    dismissible: true,
    title: { "zh-CN": "标题", en: "Title" },
    body: { "zh-CN": "正文", en: "Body" },
    url: "",
    linkLabel: {},
    ...overrides,
  };
}

test("localized text prefers the UI language, then English, then any non-empty entry", () => {
  const map = { "zh-CN": "中文", en: "English", de: "Deutsch" };
  assert.equal(pickLocalized(map, "zh-CN", "fb"), "中文");
  assert.equal(pickLocalized(map, "en", "fb"), "English");
  assert.equal(pickLocalized(map, "de", "fb"), "Deutsch");
  assert.equal(pickLocalized({ en: "English" }, "de", "fb"), "English");
  assert.equal(pickLocalized({ fr: "Français" }, "de", "fb"), "Français");
  assert.equal(pickLocalized({}, "de", "fb"), "fb");
  assert.equal(pickLocalized(undefined, "de", "fb"), "fb");
});

test("legacy `zh` key is an alias of zh-CN instead of falling through to English", () => {
  assert.equal(pickLocalized({ zh: "中文", en: "English" }, "zh-CN", "fb"), "中文");
  // 其它语言仍然优先取自己的键，不会被 zh 别名截胡
  assert.equal(pickLocalized({ zh: "中文", en: "English" }, "en", "fb"), "English");
  assert.equal(pickLocalized({ zh: "中文", de: "Deutsch" }, "de", "fb"), "Deutsch");
  // 只有 zh 一种文案时，其它语言回退显示中文而不是 fallback
  assert.equal(pickLocalized({ zh: "中文" }, "en", "fb"), "中文");
});

test("blank localized values are skipped and chosen values are trimmed", () => {
  assert.equal(pickLocalized({ "zh-CN": "   ", en: "English" }, "zh-CN", "fb"), "English");
  assert.equal(pickLocalized({ "zh-CN": "  中文  " }, "zh-CN", "fb"), "中文");
  assert.equal(pickLocalized({ "zh-CN": "", zh: "  ", en: "English" }, "zh-CN", "fb"), "English");
});

test("entries without id or body are drafts and never shown", () => {
  assert.equal(isAnnouncementVisible(makeAnnouncement()), true);
  assert.equal(isAnnouncementVisible(makeAnnouncement({ id: "  " })), false);
  assert.equal(isAnnouncementVisible(makeAnnouncement({ id: "" })), false);
  assert.equal(isAnnouncementVisible(makeAnnouncement({ body: { "zh-CN": "", en: " \n" } })), false);
});

test("popup candidates are enabled, visible and not dismissed", () => {
  const none = new Set();
  assert.equal(isPopupAnnouncement(makeAnnouncement(), none), true);
  assert.equal(isPopupAnnouncement(makeAnnouncement({ enabled: false }), none), false);
  assert.equal(isPopupAnnouncement(makeAnnouncement({ body: {} }), none), false);
  // 可忽略 + 点过"不再提示" → 不再弹
  assert.equal(isPopupAnnouncement(makeAnnouncement(), new Set(["2027-01-01"])), false);
  // 不可忽略的公告每次启动都弹，不受记录影响
  assert.equal(
    isPopupAnnouncement(makeAnnouncement({ dismissible: false }), new Set(["2027-01-01"])),
    true
  );
});

test("dismissed ids round-trip through localStorage and tolerate corrupt data", () => {
  const original = Object.getOwnPropertyDescriptor(globalThis, "localStorage");
  const store = new Map();
  try {
    Object.defineProperty(globalThis, "localStorage", {
      configurable: true,
      value: {
        getItem: (key) => (store.has(key) ? store.get(key) : null),
        setItem: (key, value) => store.set(key, String(value)),
      },
    });
    assert.equal(loadDismissedAnnouncementIds().size, 0);

    saveDismissedAnnouncementIds(new Set(["a", "b"]));
    assert.deepEqual([...loadDismissedAnnouncementIds()], ["a", "b"]);
    assert.equal(store.get(DISMISSED_ANNOUNCEMENT_IDS_KEY), '["a","b"]');

    store.set(DISMISSED_ANNOUNCEMENT_IDS_KEY, "{not json");
    assert.equal(loadDismissedAnnouncementIds().size, 0);
    store.set(DISMISSED_ANNOUNCEMENT_IDS_KEY, '{"id":"a"}');
    assert.equal(loadDismissedAnnouncementIds().size, 0);
    store.set(DISMISSED_ANNOUNCEMENT_IDS_KEY, '["a", 1, "", null, "b"]');
    assert.deepEqual([...loadDismissedAnnouncementIds()], ["a", "b"]);

    // localStorage 不可用时也不抛错
    Object.defineProperty(globalThis, "localStorage", {
      configurable: true,
      value: {
        getItem: () => {
          throw new Error("unavailable");
        },
        setItem: () => {
          throw new Error("unavailable");
        },
      },
    });
    assert.equal(loadDismissedAnnouncementIds().size, 0);
    assert.doesNotThrow(() => saveDismissedAnnouncementIds(new Set(["a"])));
  } finally {
    if (original) Object.defineProperty(globalThis, "localStorage", original);
    else delete globalThis.localStorage;
  }
});

test("dismissed ids keep insertion order and drop the oldest beyond the limit", () => {
  let ids = new Set();
  for (let i = 0; i < DISMISSED_ANNOUNCEMENT_IDS_LIMIT + 5; i++) {
    ids = withDismissedAnnouncementId(ids, `id-${i}`);
  }
  assert.equal(ids.size, DISMISSED_ANNOUNCEMENT_IDS_LIMIT);
  assert.equal(ids.has("id-0"), false);
  assert.equal(ids.has(`id-${DISMISSED_ANNOUNCEMENT_IDS_LIMIT + 4}`), true);

  // 重复确认同一条只保留一份并移到最新位置
  assert.deepEqual([...withDismissedAnnouncementId(new Set(["a", "b"]), "a")], ["b", "a"]);

  // 不修改传入的集合
  const base = new Set(["a"]);
  withDismissedAnnouncementId(base, "b");
  assert.deepEqual([...base], ["a"]);
});

test("severity maps to border colors and tag classes", () => {
  assert.equal(announcementBorderColor("critical"), "var(--danger)");
  assert.equal(announcementBorderColor("warning"), "var(--warn)");
  assert.equal(announcementBorderColor("info"), "var(--accent)");
  assert.equal(announcementBorderColor(undefined), "var(--accent)");
  assert.equal(announcementTagClass("critical"), "danger");
  assert.equal(announcementTagClass("warning"), "warn");
  assert.equal(announcementSeverityClass("critical"), "critical");
  assert.equal(announcementSeverityClass("warning"), "warning");
  assert.equal(announcementSeverityClass("anything-else"), "info");
});

test("shipped announcement.json stays an array of hidden drafts with zh-CN keys", () => {
  const list = JSON.parse(readFileSync(new URL("../announcement.json", import.meta.url), "utf8"));
  assert.ok(Array.isArray(list), "announcement.json must be a top-level array");
  assert.ok(list.length > 0, "announcement.json keeps at least the template entry");
  for (const ann of list) {
    assert.ok(ann.id && ann.date, "template entries carry id and date");
    for (const field of ["title", "body", "linkLabel"]) {
      assert.ok(ann[field] && "zh-CN" in ann[field], `${field} uses zh-CN`);
      assert.ok(!("zh" in ann[field]), `${field} must not use the legacy zh key`);
    }
    assert.equal(isAnnouncementVisible(ann), false, "template body stays empty so it is hidden");
  }
});
