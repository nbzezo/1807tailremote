import { api } from './api.js';

// Auto-fit: pick the host display mode whose shape best fills the viewer, so the picture has
// as little letterboxing as possible. Only modes the monitor already lists are used (no custom
// sizes), and the host restores the original mode when the last viewer leaves.

const PREF_KEY = 'tailremote.autoFit';
const MIN_GAIN = 0.03; // switch only when at least 3% more of the viewer gets covered
const TIE = 0.005; // fills this close count as equal; then the size nearest the current one wins
const MIN_AREA_RATIO = 0.55; // never drop below ~55% of the current pixel count (keeps text sharp)
const MODES_TIMEOUT_MS = 2500;

const modesCache = new Map();
let suspended = false;

// Share of the viewer covered by a w×h picture scaled to fit without cropping.
export function fillRatio(width, height, viewWidth, viewHeight) {
  if (!(width > 0 && height > 0 && viewWidth > 0 && viewHeight > 0)) return 0;
  const scale = Math.min(viewWidth / width, viewHeight / height);
  return (width * scale * height * scale) / (viewWidth * viewHeight);
}

// Returns { width, height } of the mode to switch to, or null to keep the current one.
export function pickFitMode(modes, viewWidth, viewHeight, current) {
  const curW = Number(current?.width);
  const curH = Number(current?.height);
  if (!Array.isArray(modes) || !(curW > 0 && curH > 0) || !(viewWidth > 0 && viewHeight > 0)) return null;
  const area = curW * curH;
  const candidates = [];
  for (const mode of modes) {
    const width = Number(mode?.width);
    const height = Number(mode?.height);
    if (!(width >= 640 && height >= 480) || width * height < area * MIN_AREA_RATIO) continue;
    candidates.push({
      width,
      height,
      fill: fillRatio(width, height, viewWidth, viewHeight),
      sizeCost: Math.abs(Math.log((width * height) / area)),
    });
  }
  if (!candidates.length) return null;
  const bestFill = Math.max(...candidates.map((c) => c.fill));
  const best = candidates
    .filter((c) => c.fill >= bestFill - TIE)
    .reduce((a, b) => (b.sizeCost < a.sizeCost ? b : a));
  if (best.width === curW && best.height === curH) return null;
  // A portrait viewer on a landscape-only monitor (or the reverse) stays letterboxed whatever
  // mode is picked; switching would only cost a reconnect on every rotation.
  if (viewWidth < viewHeight !== best.width < best.height) return null;
  if (best.fill < fillRatio(curW, curH, viewWidth, viewHeight) + MIN_GAIN) return null;
  return { width: best.width, height: best.height };
}

export function autoFitEnabled() {
  try {
    return localStorage.getItem(PREF_KEY) !== '0';
  } catch {
    return true;
  }
}

export function setAutoFitEnabled(enabled) {
  try {
    localStorage.setItem(PREF_KEY, enabled ? '1' : '0');
  } catch {}
  if (enabled) suspended = false;
}

// A resolution picked by hand wins until the page is reloaded.
export function suspendAutoFit() {
  suspended = true;
}

export function rememberModes(displayId, modes) {
  if (Array.isArray(modes)) modesCache.set(displayId, modes);
}

async function loadModes(displayId) {
  if (modesCache.has(displayId)) return modesCache.get(displayId);
  let timer;
  const timeout = new Promise((_, reject) => {
    timer = setTimeout(() => reject(new Error('modes timeout')), MODES_TIMEOUT_MS);
  });
  try {
    const modes = await Promise.race([api('/api/displays/' + encodeURIComponent(displayId) + '/modes'), timeout]);
    rememberModes(displayId, modes);
    return Array.isArray(modes) ? modes : null;
  } finally {
    clearTimeout(timer);
  }
}

// Applies the best-fitting mode to a Windows physical display. Resolves to the updated display,
// or null when nothing changed (disabled, already the best fit, or the host refused).
export async function fitDisplayToViewer({ host, display, viewWidth, viewHeight, sessionID }) {
  if (suspended || !autoFitEnabled()) return null;
  if (host?.platform !== 'windows' || host.displayModes === false || !display || display.isVirtual) return null;
  try {
    const modes = await loadModes(display.id);
    const next = pickFitMode(modes, viewWidth, viewHeight, {
      width: display.pixelWidth || display.width,
      height: display.pixelHeight || display.height,
    });
    if (!next || suspended) return null;
    const body = sessionID ? { ...next, sessionID } : next;
    return await api('/api/displays/' + encodeURIComponent(display.id) + '/mode', 'POST', body);
  } catch {
    return null;
  }
}
