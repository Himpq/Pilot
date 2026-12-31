// 公告（announcement.json 数组）的纯逻辑：本地化取词、弹窗候选判定、"不再提示"持久化。
// 不依赖 React / Tauri，便于 tests/announcements.test.mjs 直接 import。
import type { Lang } from "./i18n";
import type { GlobalAnnouncement } from "./types";

export type LocalizedText = Record<string, string>;

export const DISMISSED_ANNOUNCEMENT_IDS_KEY = "pilot_dismissed_announcement_ids";

// 只保留最近 N 条"不再提示"记录，避免 localStorage 无限增长。
export const DISMISSED_ANNOUNCEMENT_IDS_LIMIT = 200;

export function pickLocalized(
  map: LocalizedText | undefined,
  lang: Lang,
  fallback: string
): string {
  if (map) {
    // 纯空白的值视为缺失，继续往后找。
    const nonBlank = (key: string): string | undefined => {
      const value = map[key];
      return value && value.trim() ? value.trim() : undefined;
    };
    // 历史模板用过 `zh` 作为键名，这里把它当作 zh-CN 的别名。
    const keys = lang === "zh-CN" ? [lang, "zh", "en"] : [lang, "en"];
    for (const key of keys) {
      const value = nonBlank(key);
      if (value) return value;
    }
    const any = Object.values(map).find((v) => v.trim());
    if (any) return any.trim();
  }
  return fallback;
}

export function announcementHasBody(a: GlobalAnnouncement): boolean {
  return Object.values(a.body || {}).some((v) => v.trim().length > 0);
}

// 正文全空的条目视为草稿：既不弹窗也不出现在公告页。
export function isAnnouncementVisible(a: GlobalAnnouncement): boolean {
  return a.id.trim().length > 0 && announcementHasBody(a);
}

// 会在启动时弹窗的条目：启用、可见，且（不可忽略 或 尚未点过"不再提示"）。
export function isPopupAnnouncement(
  a: GlobalAnnouncement,
  dismissedIds: ReadonlySet<string>
): boolean {
  if (!isAnnouncementVisible(a) || !a.enabled) return false;
  return !a.dismissible || !dismissedIds.has(a.id);
}

export function loadDismissedAnnouncementIds(): Set<string> {
  try {
    const raw = localStorage.getItem(DISMISSED_ANNOUNCEMENT_IDS_KEY);
    if (!raw) return new Set();
    const parsed: unknown = JSON.parse(raw);
    if (!Array.isArray(parsed)) return new Set();
    return new Set(parsed.filter((v): v is string => typeof v === "string" && v.length > 0));
  } catch {
    return new Set();
  }
}

export function withDismissedAnnouncementId(
  ids: ReadonlySet<string>,
  id: string
): Set<string> {
  const next = new Set(ids);
  next.delete(id);
  next.add(id);
  // Set 保持插入顺序；超出上限时丢弃最早的记录。
  while (next.size > DISMISSED_ANNOUNCEMENT_IDS_LIMIT) {
    const oldest = next.values().next().value;
    if (oldest === undefined) break;
    next.delete(oldest);
  }
  return next;
}

export function saveDismissedAnnouncementIds(ids: ReadonlySet<string>): void {
  try {
    localStorage.setItem(DISMISSED_ANNOUNCEMENT_IDS_KEY, JSON.stringify([...ids]));
  } catch {
    // ignore
  }
}

export function announcementBorderColor(severity: string | undefined): string {
  if (severity === "critical") return "var(--danger)";
  if (severity === "warning") return "var(--warn)";
  return "var(--accent)";
}

export function announcementSeverityClass(severity: string | undefined): string {
  if (severity === "critical") return "critical";
  if (severity === "warning") return "warning";
  return "info";
}

export function announcementTagClass(severity: string | undefined): "danger" | "warn" {
  return severity === "critical" ? "danger" : "warn";
}
