import { catalogText } from "./catalogI18n.ts";
import type {
  ModuleCompatRule,
  OfficialModuleEntry,
  PilotModuleItem,
} from "./types";

export type ModuleVersionStatus =
  | "not_installed"
  | "up_to_date"
  | "update_available"
  | "local_newer"
  | "local_same_custom"
  | "local_unknown";

export interface ModuleVersionState {
  status: ModuleVersionStatus;
  localVersion: string;
}

export type CompatIssueKind =
  | "missing_dep"
  | "disabled_dep"
  | "compat_outdated"
  | "compat_unknown"
  | "reverse_compat";

export interface CompatIssue {
  kind: CompatIssueKind;
  sourceName: string;
  targetSo: string;
  targetLabel: string;
  currentVersion?: string;
  requiredVersion?: string;
  reason?: string;
  entry?: OfficialModuleEntry;
}

export interface CompatCheckResult {
  issues: CompatIssue[];
  actionQueue: OfficialModuleEntry[];
  enableFiles: string[];
}

interface ParsedSemVer {
  nums: number[];
  pre: (number | string)[];
}

function parseSemVer(raw: string): ParsedSemVer {
  const cleaned = raw.trim().replace(/^[vV]/, "").split("+")[0] ?? "";
  const dashIdx = cleaned.indexOf("-");
  const core = dashIdx >= 0 ? cleaned.slice(0, dashIdx) : cleaned;
  const preRaw = dashIdx >= 0 ? cleaned.slice(dashIdx + 1) : "";
  const nums = core
    .split(".")
    .filter((s) => s.length > 0)
    .map((s) => {
      const n = Number.parseInt(s, 10);
      return Number.isFinite(n) && n >= 0 ? n : 0;
    });
  while (nums.length < 3) nums.push(0);
  const pre = preRaw
    ? preRaw.split(".").map((part) => {
        if (/^\d+$/.test(part)) return Number.parseInt(part, 10);
        return part.toLowerCase();
      })
    : [];
  return { nums, pre };
}

export function compareVersions(a: string, b: string): number {
  const pa = parseSemVer(a);
  const pb = parseSemVer(b);
  const maxLen = Math.max(pa.nums.length, pb.nums.length);
  for (let i = 0; i < maxLen; i++) {
    const na = pa.nums[i] ?? 0;
    const nb = pb.nums[i] ?? 0;
    if (na !== nb) return na < nb ? -1 : 1;
  }
  if (pa.pre.length === 0 && pb.pre.length === 0) return 0;
  if (pa.pre.length === 0) return 1; // Release > pre-release
  if (pb.pre.length === 0) return -1;
  const preLen = Math.max(pa.pre.length, pb.pre.length);
  for (let i = 0; i < preLen; i++) {
    const xa = pa.pre[i];
    const xb = pb.pre[i];
    if (xa === undefined) return -1;
    if (xb === undefined) return 1;
    if (typeof xa === "number" && typeof xb === "number") {
      if (xa !== xb) return xa < xb ? -1 : 1;
    } else if (typeof xa === "number") {
      return -1; // Numeric pre-release < non-numeric per SemVer
    } else if (typeof xb === "number") {
      return 1;
    } else if (xa !== xb) {
      return xa < xb ? -1 : 1;
    }
  }
  return 0;
}

export function getTargetSoName(
  entry: OfficialModuleEntry,
  selectedModelId: string
): string | undefined {
  return entry.artifacts?.[selectedModelId] || entry.modules[0];
}

export function isOfficialModelSupported(
  entry: OfficialModuleEntry,
  selectedModelId: string
): boolean {
  return entry.devices.length === 0 || entry.devices.includes(selectedModelId);
}

export function canDirectDownloadOfficial(
  entry: OfficialModuleEntry | undefined,
  selectedModelId: string
): entry is OfficialModuleEntry {
  return (
    !!entry &&
    !!entry.downloadUrl &&
    entry.downloadUrl.toLowerCase().endsWith(".so") &&
    isOfficialModelSupported(entry, selectedModelId)
  );
}

export function getEntryDisplayName(
  entry: OfficialModuleEntry,
  lang: string
): string {
  const loc = entry.i18n?.[lang];
  return loc?.name || entry.name;
}

export function findOfficialBySo(
  officialModules: OfficialModuleEntry[],
  soName: string,
  selectedModelId: string
): OfficialModuleEntry | undefined {
  return officialModules.find(
    (m) =>
      getTargetSoName(m, selectedModelId) === soName || m.modules.includes(soName)
  );
}

export function findLocalForOfficial(
  entry: OfficialModuleEntry,
  installedByFile: Map<string, PilotModuleItem>,
  selectedModelId: string
): PilotModuleItem | undefined {
  const targetSo = getTargetSoName(entry, selectedModelId);
  const candidates = [...(targetSo ? [targetSo] : []), ...entry.modules];
  for (const so of candidates) {
    const item = installedByFile.get(so);
    if (item && item.onDisk) return item;
  }
  return undefined;
}

export function resolveModuleVersionState(
  entry: OfficialModuleEntry,
  localItem: PilotModuleItem | undefined
): ModuleVersionState {
  if (!localItem || !localItem.onDisk) {
    return { status: "not_installed", localVersion: "" };
  }
  const remoteSha = (entry.sha256 || "").trim().toLowerCase();
  const localSha = (localItem.sha256 || "").trim().toLowerCase();
  const shaMatches = !!remoteSha && !!localSha && remoteSha === localSha;
  const knownVer = (localItem.version || "").trim();

  if (shaMatches) {
    return {
      status: "up_to_date",
      localVersion: knownVer || entry.version,
    };
  }
  if (!knownVer) {
    return { status: "local_unknown", localVersion: "" };
  }
  const cmp = compareVersions(knownVer, entry.version);
  if (cmp < 0) {
    return { status: "update_available", localVersion: knownVer };
  }
  if (cmp > 0) {
    return { status: "local_newer", localVersion: knownVer };
  }
  return { status: "local_same_custom", localVersion: knownVer };
}

function resolveCompatReason(rule: ModuleCompatRule, lang: string): string {
  return catalogText(rule.reason || "", lang, rule.i18n?.[lang]).trim();
}

function resolveEffectiveVersion(
  localItem: PilotModuleItem | undefined,
  officialEntry: OfficialModuleEntry | undefined
): string {
  if (!localItem || !localItem.onDisk) return "";
  if (localItem.version.trim()) return localItem.version.trim();
  const remoteSha = (officialEntry?.sha256 || "").trim().toLowerCase();
  const localSha = (localItem.sha256 || "").trim().toLowerCase();
  if (remoteSha && localSha && remoteSha === localSha && officialEntry?.version) {
    return officialEntry.version.trim();
  }
  return "";
}

function orderModuleQueue(
  entries: OfficialModuleEntry[],
  finalTarget?: OfficialModuleEntry
): OfficialModuleEntry[] {
  const seen = new Set<string>();
  const deps: OfficialModuleEntry[] = [];
  for (const e of entries) {
    if (finalTarget && e.id === finalTarget.id) continue;
    if (seen.has(e.id)) continue;
    seen.add(e.id);
    deps.push(e);
  }
  deps.sort((a, b) => {
    if (a.id === "menu_ui") return -1;
    if (b.id === "menu_ui") return 1;
    return 0;
  });
  if (finalTarget && !seen.has(finalTarget.id)) {
    deps.push(finalTarget);
  }
  return deps;
}

export function checkInstallCompat(
  target: OfficialModuleEntry,
  installedModules: PilotModuleItem[],
  officialModules: OfficialModuleEntry[],
  selectedModelId: string,
  lang: string
): CompatCheckResult {
  const byFile = new Map<string, PilotModuleItem>();
  for (const item of installedModules) {
    byFile.set(item.name, item);
  }

  const issues: CompatIssue[] = [];
  const depsToInstall: OfficialModuleEntry[] = [];
  const enableFiles: string[] = [];
  const targetName = getEntryDisplayName(target, lang);
  const targetSo = getTargetSoName(target, selectedModelId) || target.modules[0] || "";

  // 1. Hard dependencies (`requires`)
  for (const reqSo of target.requires) {
    const reqLocal = byFile.get(reqSo);
    const depEntry = findOfficialBySo(officialModules, reqSo, selectedModelId);
    const label = depEntry ? getEntryDisplayName(depEntry, lang) : reqSo;
    if (!reqLocal || !reqLocal.onDisk) {
      issues.push({
        kind: "missing_dep",
        sourceName: targetName,
        targetSo: reqSo,
        targetLabel: label,
        requiredVersion: depEntry?.version,
        entry: depEntry,
      });
      if (canDirectDownloadOfficial(depEntry, selectedModelId)) {
        depsToInstall.push(depEntry);
      }
    } else if (!reqLocal.enabled) {
      issues.push({
        kind: "disabled_dep",
        sourceName: targetName,
        targetSo: reqSo,
        targetLabel: label,
        entry: depEntry,
      });
      if (!enableFiles.includes(reqSo)) enableFiles.push(reqSo);
    }
  }

  // 2. Forward coexistence constraints (`target.compat`)
  for (const [peerSo, rule] of Object.entries(target.compat ?? {})) {
    const peerLocal = byFile.get(peerSo);
    if (!peerLocal || !peerLocal.onDisk) continue;
    const peerEntry = findOfficialBySo(officialModules, peerSo, selectedModelId);
    const peerLabel = peerEntry ? getEntryDisplayName(peerEntry, lang) : peerSo;
    const peerVer = resolveEffectiveVersion(peerLocal, peerEntry);
    const reason = resolveCompatReason(rule, lang);

    if (peerVer) {
      if (compareVersions(peerVer, rule.minVersion) < 0) {
        issues.push({
          kind: "compat_outdated",
          sourceName: targetName,
          targetSo: peerSo,
          targetLabel: peerLabel,
          currentVersion: peerVer,
          requiredVersion: rule.minVersion,
          reason,
          entry: peerEntry,
        });
        if (
          canDirectDownloadOfficial(peerEntry, selectedModelId) &&
          compareVersions(peerEntry.version, rule.minVersion) >= 0
        ) {
          depsToInstall.push(peerEntry);
        }
      }
    } else {
      issues.push({
        kind: "compat_unknown",
        sourceName: targetName,
        targetSo: peerSo,
        targetLabel: peerLabel,
        requiredVersion: rule.minVersion,
        reason,
        entry: peerEntry,
      });
      if (
        canDirectDownloadOfficial(peerEntry, selectedModelId) &&
        compareVersions(peerEntry.version, rule.minVersion) >= 0
      ) {
        depsToInstall.push(peerEntry);
      }
    }
  }

  // 3. Reverse coexistence constraints from on-disk modules onto `target`
  for (const other of officialModules) {
    if (other.id === target.id) continue;
    const rule = other.compat?.[targetSo];
    if (!rule) continue;
    const otherLocal = findLocalForOfficial(other, byFile, selectedModelId);
    if (!otherLocal || !otherLocal.onDisk) continue;
    const otherVer = resolveEffectiveVersion(otherLocal, other);
    if (!otherVer || compareVersions(otherVer, other.version) < 0) continue;
    if (compareVersions(target.version, rule.minVersion) < 0) {
      issues.push({
        kind: "reverse_compat",
        sourceName: getEntryDisplayName(other, lang),
        targetSo,
        targetLabel: targetName,
        currentVersion: target.version,
        requiredVersion: rule.minVersion,
        reason: resolveCompatReason(rule, lang),
        entry: other,
      });
    }
  }

  const actionQueue = orderModuleQueue(
    depsToInstall,
    canDirectDownloadOfficial(target, selectedModelId) ? target : undefined
  );
  return { issues, actionQueue, enableFiles };
}

export function scanInstalledIssues(
  installedModules: PilotModuleItem[],
  officialModules: OfficialModuleEntry[],
  selectedModelId: string,
  lang: string
): CompatCheckResult {
  const byFile = new Map<string, PilotModuleItem>();
  for (const item of installedModules) {
    byFile.set(item.name, item);
  }

  const issues: CompatIssue[] = [];
  const fixEntries: OfficialModuleEntry[] = [];
  const enableFiles: string[] = [];
  const seenIssueKeys = new Set<string>();

  for (const item of installedModules) {
    if (!item.onDisk || !item.enabled) continue;
    const entry = findOfficialBySo(officialModules, item.name, selectedModelId);
    if (!entry) continue;
    const sourceName = getEntryDisplayName(entry, lang);

    for (const reqSo of entry.requires) {
      const reqLocal = byFile.get(reqSo);
      const depEntry = findOfficialBySo(officialModules, reqSo, selectedModelId);
      const label = depEntry ? getEntryDisplayName(depEntry, lang) : reqSo;
      if (!reqLocal || !reqLocal.onDisk) {
        const key = `missing_dep:${entry.id}:${reqSo}`;
        if (!seenIssueKeys.has(key)) {
          seenIssueKeys.add(key);
          issues.push({
            kind: "missing_dep",
            sourceName,
            targetSo: reqSo,
            targetLabel: label,
            requiredVersion: depEntry?.version,
            entry: depEntry,
          });
        }
        if (canDirectDownloadOfficial(depEntry, selectedModelId)) {
          fixEntries.push(depEntry);
        }
      } else if (!reqLocal.enabled) {
        const key = `disabled_dep:${entry.id}:${reqSo}`;
        if (!seenIssueKeys.has(key)) {
          seenIssueKeys.add(key);
          issues.push({
            kind: "disabled_dep",
            sourceName,
            targetSo: reqSo,
            targetLabel: label,
            entry: depEntry,
          });
        }
        if (!enableFiles.includes(reqSo)) enableFiles.push(reqSo);
      }
    }

    const selfVer = resolveEffectiveVersion(item, entry);
    if (!selfVer || compareVersions(selfVer, entry.version) < 0) continue;

    for (const [peerSo, rule] of Object.entries(entry.compat ?? {})) {
      const peerLocal = byFile.get(peerSo);
      if (!peerLocal || !peerLocal.onDisk || !peerLocal.enabled) continue;
      const peerEntry = findOfficialBySo(officialModules, peerSo, selectedModelId);
      const peerLabel = peerEntry ? getEntryDisplayName(peerEntry, lang) : peerSo;
      const peerVer = resolveEffectiveVersion(peerLocal, peerEntry);
      const reason = resolveCompatReason(rule, lang);

      if (peerVer) {
        if (compareVersions(peerVer, rule.minVersion) < 0) {
          const key = `compat_outdated:${entry.id}:${peerSo}`;
          if (!seenIssueKeys.has(key)) {
            seenIssueKeys.add(key);
            issues.push({
              kind: "compat_outdated",
              sourceName,
              targetSo: peerSo,
              targetLabel: peerLabel,
              currentVersion: peerVer,
              requiredVersion: rule.minVersion,
              reason,
              entry: peerEntry,
            });
          }
          if (
            canDirectDownloadOfficial(peerEntry, selectedModelId) &&
            compareVersions(peerEntry.version, rule.minVersion) >= 0
          ) {
            fixEntries.push(peerEntry);
          }
        }
      } else {
        const key = `compat_unknown:${entry.id}:${peerSo}`;
        if (!seenIssueKeys.has(key)) {
          seenIssueKeys.add(key);
          issues.push({
            kind: "compat_unknown",
            sourceName,
            targetSo: peerSo,
            targetLabel: peerLabel,
            requiredVersion: rule.minVersion,
            reason,
            entry: peerEntry,
          });
        }
        if (
          canDirectDownloadOfficial(peerEntry, selectedModelId) &&
          compareVersions(peerEntry.version, rule.minVersion) >= 0
        ) {
          fixEntries.push(peerEntry);
        }
      }
    }
  }

  return {
    issues,
    actionQueue: orderModuleQueue(fixEntries),
    enableFiles,
  };
}

export function collectUpdatableModules(
  installedModules: PilotModuleItem[],
  officialModules: OfficialModuleEntry[],
  selectedModelId: string
): OfficialModuleEntry[] {
  const byFile = new Map<string, PilotModuleItem>();
  for (const item of installedModules) {
    byFile.set(item.name, item);
  }
  const updates: OfficialModuleEntry[] = [];
  for (const m of officialModules) {
    if (!canDirectDownloadOfficial(m, selectedModelId)) continue;
    const localItem = findLocalForOfficial(m, byFile, selectedModelId);
    const st = resolveModuleVersionState(m, localItem);
    if (st.status === "update_available") {
      updates.push(m);
    }
  }
  return orderModuleQueue(updates);
}

/** Resolve the whole batch before the first SD write. Never replace an unknown build in bulk. */
export function planModuleUpdates(
  updates: OfficialModuleEntry[], installed: PilotModuleItem[],
  catalog: OfficialModuleEntry[], model: string, lang: string
) {
  const planned = new Map(updates.map(m => [m.id, m]));
  const issues = new Map<string, CompatIssue>();
  const enable = new Set<string>();
  const blocked = new Set<string>();
  const queue: OfficialModuleEntry[] = [];
  const bySo = new Map<string, OfficialModuleEntry>();
  // Map iteration also visits newly scheduled prerequisites.
  for (const m of planned.values()) {
    const so = getTargetSoName(m, model);
    if (!so || !canDirectDownloadOfficial(m, model)) {
      blocked.add(m.name);
      continue;
    }
    bySo.set(so, m);
    const check = checkInstallCompat(m, installed, catalog, model, lang);
    for (const issue of check.issues) {
      issues.set(JSON.stringify([m.id, issue.kind, issue.targetSo]), issue);
      const dep = issue.entry;
      if (issue.kind === "disabled_dep") {
        enable.add(issue.targetSo);
      } else if (issue.kind === "reverse_compat" || issue.kind === "compat_unknown" ||
                 !canDirectDownloadOfficial(dep, model) ||
                 getTargetSoName(dep, model) !== issue.targetSo ||
                 (issue.requiredVersion && compareVersions(dep.version, issue.requiredVersion) < 0)) {
        blocked.add(issue.targetSo);
      } else {
        planned.set(dep.id, dep);
      }
    }
  }

  const visiting = new Set<string>();
  const done = new Set<string>();
  function visit(m: OfficialModuleEntry) {
    if (done.has(m.id)) return;
    if (visiting.has(m.id)) {
      blocked.add(m.name);
      return;
    }
    visiting.add(m.id);
    for (const so of m.requires) {
      const dep = bySo.get(so);
      if (dep) visit(dep);
    }
    // Two previously absent modules may introduce a new coexistence constraint.
    for (const [so, rule] of Object.entries(m.compat ?? {})) {
      const peer = bySo.get(so);
      if (peer && compareVersions(peer.version, rule.minVersion) < 0) blocked.add(so);
    }
    visiting.delete(m.id);
    done.add(m.id);
    queue.push(m);
  }
  for (const m of planned.values()) visit(m);
  // Installing a module already enables it.
  for (const so of bySo.keys()) enable.delete(so);
  return {
    issues: [...issues.values()], blocked: [...blocked],
    actionQueue: blocked.size ? [] : queue,
    enableFiles: blocked.size ? [] : [...enable],
  };
}
