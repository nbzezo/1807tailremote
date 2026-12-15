import { api } from './api.js';
import { fitDisplayToViewer } from './auto-fit.js';
import { initLanguage, onLanguageChange, t } from './i18n.js';
import { createZoom, createDesktopView } from './zoom.js';
import { installInput } from './input.js';
import { installTransfer } from './transfer.js';
import { installMobileUI } from './mobile-ui.js';
import { installPanels } from './panels.js';
import {
  $,
  clearCompletedUpdateVersion,
  completedUpdateVersion,
  hostUpdating,
  initOverlay,
  receiveHostUpdate,
  refreshHud,
  showAuth,
  showConnection,
} from './overlay.js';
import {
  claimTab,
  clearConnectOverlay,
  codecName,
  connect,
  current,
  initSession,
  lastConnState,
  lastIceState,
  lastRtcStats,
  recordRtcStats,
  resetStartupRecovery,
  retireOnPageHide,
  setSuppressAutoReconnect,
  snapshotRtcStats,
  stopSession,
} from './session.js';

function measureViewerHz() {
  return new Promise((resolve) => {
    let done = false;
    const finish = (hz) => {
      if (done) return;
      done = true;
      resolve(hz);
    };
    const fallback = setTimeout(() => finish(60), 400);
    const deltas = [];
    let last = 0;
    const step = (now) => {
      if (done) return;
      if (last) deltas.push(now - last);
      last = now;
      if (deltas.length < 14) {
        requestAnimationFrame(step);
        return;
      }
      clearTimeout(fallback);
      deltas.sort((a, b) => a - b);
      const median = deltas[Math.floor(deltas.length / 2)];
      const hz = median > 0 ? 1000 / median : 60;
      finish(hz >= 110 ? 120 : hz >= 82 ? 90 : 60);
    };
    requestAnimationFrame(step);
  });
}

const DEFAULTS = {
  codec: 'auto',
  dataSaver: false,
  audio: true,
  touch: 'trackpad',
  view: 'fit',
  hud: false,
};

startViewer();

function startViewer() {
  initLanguage();
  document.body.classList.add('view-mode');
  $('viewer').hidden = false;
  const video = $('screen');
  const touchViewer =
    matchMedia('(pointer: coarse)').matches ||
    (navigator.maxTouchPoints > 0 && matchMedia('(max-width: 1024px)').matches && !matchMedia('(pointer: fine)').matches);
  const phoneViewer = touchViewer && Math.min(screen.width, screen.height) < 600;
  document.body.classList.toggle('touch-mode', touchViewer);
  const stage = $('stage');
  const toolbar = $('toolbar');
  const panel = $('panel');
  let host, display, prefs, input, panels, transfer;
  let keyboardMode = 'auto';
  // Storage is already scoped to this host's origin; never include access tokens.
  const keyboardPrefKey = 'tailremote.keyboardMode';
  try { keyboardMode = localStorage.getItem(keyboardPrefKey) || 'auto'; } catch {}
  if (!['auto', 'host', 'browser'].includes(keyboardMode)) keyboardMode = 'auto';
  const setKeyboardMode = (value) => {
    input?.releaseAll();
    keyboardMode = value;
    try { localStorage.setItem(keyboardPrefKey, keyboardMode); } catch {}
    transfer?.showToast(t(keyboardMode === 'browser' ? 'keyboard.browserHint' : 'keyboard.hostHint'), 7000);
    stage.focus({ preventScroll: true });
  };
  let hideTimer;
  let viewerHz = 60;
  let selectionGeneration = 0;

  const getHost = () => host;
  const getDisplay = () => display;
  const syncCursorBaked = () => {
    stage.classList.toggle('cursor-baked', !touchViewer && Boolean(display?.cursorBaked));
  };
  const setDisplay = (next) => {
    display = next;
    syncCursorBaked();
  };
  const getPrefs = () => prefs;
  const getCurrent = () => current;
  const beginSelection = () => ++selectionGeneration;
  const getSelectionGeneration = () => selectionGeneration;
  const isSelectionCurrent = (generation) => generation === selectionGeneration;
  // Auto-fit only makes sense when the picture is scaled to the window ("Fit"), not 1:1 pixels.
  const viewIsFit = (displayId) => {
    if (touchViewer) return true;
    if (display?.id === displayId && prefs) return prefs.view !== 'actual';
    try {
      return JSON.parse(localStorage.getItem('tailremote.display.' + displayId) || '{}')?.view !== 'actual';
    } catch {
      return true;
    }
  };

  function availableFps() {
    const rawHost = Number(display?.refreshRate) || 60;
    const hostHz = rawHost >= 110 ? 120 : rawHost >= 82 ? 90 : 60;
    const cap = Math.min(hostHz, viewerHz);
    return [30, 60, 90, 120].filter((f) => f <= cap);
  }
  function streamMode(p = prefs) {
    const dataSaver = Boolean(p?.dataSaver);
    const tiers = availableFps();
    return {
      fps: dataSaver ? 30 : tiers[tiers.length - 1] || 60,
      maxBitrateMbps: dataSaver ? 3 : null,
    };
  }

  const viewerHzReady = measureViewerHz().then((hz) => {
    viewerHz = hz;
    if (display && prefs && !prefs.dataSaver) {
      const nextFps = streamMode(prefs).fps;
      if (nextFps > prefs.fps) {
        prefs.fps = nextFps;
        refreshBadges();
        if (current?.id && current.pc?.connectionState === 'connected') {
          api('/api/sessions/' + encodeURIComponent(current.id) + '/stream', 'POST', {
            fps: nextFps,
            updateBitrate: true,
            maxBitrateMbps: null,
          }).catch(() => {});
        }
      }
    }
    return hz;
  });

  const prefKey = () => 'tailremote.display.' + display.id;
  function save() {
    if (!display || !prefs) return;
    try {
      localStorage.setItem(prefKey(), JSON.stringify(prefs));
    } catch {}
  }
  const setLabel = (id, text) => {
    const el = $(id);
    const label = el.querySelector('.btnLabel');
    if (label) label.textContent = text;
    else el.textContent = text;
  };

  function refreshBadges() {
    if (!display || !prefs) return;
    const mismatch = !phoneViewer && (display.width !== screen.width || display.height !== screen.height);
    $('displayMismatchDot').hidden = !mismatch;
    setLabel('qualityButton', prefs.dataSaver ? t('panel.dataSaver') : prefs.fps + ' fps');
    $('qualityButton').title = t('toolbar.streamTitle');
    $('quickActual').setAttribute('aria-pressed', String(prefs.view === 'actual'));
    $('quickActual').setAttribute('aria-label', t('panel.actual'));
  }

  function refreshSound() {
    if (!prefs) return;
    const active = prefs.audio && !video.muted;
    setLabel('sound', t('toolbar.sound'));
    $('sound').setAttribute('aria-pressed', String(active));
    $('sound').title = active ? t('toolbar.mute') : t('toolbar.unmute');
  }

  $('sound').onclick = async () => {
    const session = current;
    if (!prefs || !session?.id) return;
    const enable = !(prefs.audio && !video.muted);
    prefs.audio = enable;
    save();
    video.muted = !enable;
    refreshSound();
    if (!enable) return;
    const sound = $('sound');
    sound.title = t('toolbar.sound');
    const playing = video.play().then(() => null, (error) => error);
    try {
      if (!session.audio) {
        sound.disabled = true;
        session.pc.addTransceiver('audio', { direction: 'recvonly' });
        await session.pc.setLocalDescription(await session.pc.createOffer());
        const answer = await api('/api/sessions/' + encodeURIComponent(session.id) + '/audio', 'POST', {
          sdp: session.pc.localDescription.sdp,
        });
        if (current !== session) return;
        await session.pc.setRemoteDescription({ type: 'answer', sdp: answer.sdp });
        session.audio = true;
      }
      const playbackError = await playing;
      if (playbackError) throw playbackError;
    } catch (error) {
      if (current !== session) return;
      video.muted = true;
      prefs.audio = false;
      save();
      refreshSound();
      sound.title = error.message;
    } finally {
      if (current === session) sound.disabled = false;
    }
  };

  // Hide the toolbar fullscreen toggle in macOS standalone --app= windows; keep it on Windows.
  const isMacClient = /Mac/i.test(navigator.platform || navigator.userAgent) && !/iPhone|iPad|iPod/i.test(navigator.userAgent);
  const isMacStandalone = () =>
    isMacClient &&
    window.matchMedia('(display-mode: standalone), (display-mode: minimal-ui), (display-mode: window-controls-overlay)').matches;
  const isOsFullscreen = () =>
    !document.fullscreenElement &&
    (window.matchMedia('(display-mode: fullscreen)').matches ||
      (window.innerWidth >= screen.width - 2 && window.innerHeight >= screen.availHeight - 2));
  const syncFullscreenButton = () => {
    const active = Boolean(document.fullscreenElement);
    const hideFull = !document.fullscreenEnabled || isMacStandalone() || (!active && isOsFullscreen());
    setLabel('full', active ? t('toolbar.exitFullscreen') : t('toolbar.fullscreen'));
    $('full').dataset.fullscreen = String(active);
    $('full').hidden = hideFull;
    const prev = $('full').previousElementSibling;
    if (prev?.classList.contains('divider')) prev.hidden = hideFull;
  };
  document.addEventListener('fullscreenchange', () => {
    const active = Boolean(document.fullscreenElement);
    syncFullscreenButton();
    // Lock every key so browser shortcuts (Ctrl+W, Ctrl+T, Ctrl+N…) reach the remote desktop;
    // the browser still exits full screen when Esc is held down.
    if (active) navigator.keyboard?.lock?.().catch(() => {});
    else navigator.keyboard?.unlock?.();
  });
  window.addEventListener('resize', syncFullscreenButton);
  syncFullscreenButton();
  $('full').onclick = async () => {
    if (document.fullscreenElement) await document.exitFullscreen();
    else if (!isMacStandalone() && !isOsFullscreen()) await $('viewer').requestFullscreen();
    stage.focus({ preventScroll: true });
  };

  // Keep phones and tablets from dimming while the stream plays. The browser drops the lock
  // whenever the page is hidden, so it is requested again on return.
  let wakeLock = null;
  let wakeLockPending = false;
  const syncWakeLock = async () => {
    const want = document.visibilityState === 'visible' && Boolean(video.srcObject) && !video.paused && !video.ended;
    if (want && !wakeLock && !wakeLockPending && navigator.wakeLock) {
      wakeLockPending = true;
      try {
        const lock = await navigator.wakeLock.request('screen');
        lock.addEventListener('release', () => { if (wakeLock === lock) wakeLock = null; });
        wakeLock = lock;
      } catch {
        // Denied (battery saver, insecure context): the screen simply follows the OS timeout.
      } finally {
        wakeLockPending = false;
      }
      if (wakeLock && !(document.visibilityState === 'visible' && !video.paused)) syncWakeLock();
    } else if (!want && wakeLock) {
      const lock = wakeLock;
      wakeLock = null;
      lock.release().catch(() => {});
    }
  };
  for (const type of ['playing', 'pause', 'emptied', 'ended']) video.addEventListener(type, syncWakeLock);
  document.addEventListener('visibilitychange', syncWakeLock);

  let hasPlayedFirstFrame = false;
  let initialHideUntil = 0;
  let toolbarPinned = localStorage.getItem('tailremote.pinBar') === '1';
  function refreshPin() {
    const btn = $('pinBarButton');
    btn.setAttribute('aria-pressed', String(toolbarPinned));
    btn.title = toolbarPinned ? t('toolbar.unpinTitle') : t('toolbar.pinTitle');
    if (toolbarPinned) {
      clearTimeout(hideTimer);
      toolbar.classList.remove('collapsed');
      $('revealBar').classList.remove('visible');
    } else {
      scheduleHide();
    }
  }
  $('pinBarButton').onclick = () => {
    toolbarPinned = !toolbarPinned;
    localStorage.setItem('tailremote.pinBar', toolbarPinned ? '1' : '0');
    refreshPin();
  };
  function reveal(delay = 2400) {
    toolbar.classList.remove('collapsed');
    $('revealBar').classList.remove('visible');
    scheduleHide(delay);
  }
  function collapse() {
    clearTimeout(hideTimer);
    if (!hasPlayedFirstFrame || toolbarPinned || panel.open || !$('connection').hidden) return;
    toolbar.classList.add('collapsed');
    $('revealBar').classList.add('visible');
  }
  function scheduleHide(delay = 2400) {
    clearTimeout(hideTimer);
    if (!hasPlayedFirstFrame || toolbarPinned || panel.open || !$('connection').hidden) return;
    const baseMs = typeof delay === 'number' ? delay : 2400;
    const waitMs = Math.max(baseMs, initialHideUntil - performance.now());
    hideTimer = setTimeout(() => {
      if (toolbarPinned || toolbar.matches(':focus-within') || panel.open) return;
      collapse();
    }, waitMs);
  }
  refreshPin();

  async function load() {
    const generation = beginSelection();
    panels?.closePanel();
    stopSession();
    clearTimeout(windowTimer);
    $('windowNotice').hidden = true;
    display = null;
    syncCursorBaked();
    prefs = null;
    setSuppressAutoReconnect(true);
    try {
      const status = await api('/api/status');
      if (!isSelectionCurrent(generation)) return;
      host = status;
      if (completedUpdateVersion && status.update?.current !== completedUpdateVersion) {
        clearCompletedUpdateVersion();
      }
      receiveHostUpdate(host.update);
      if (hostUpdating) return;
      if (host.sameDevice) {
        showConnection(t('conn.sameDevice'), true);
        $('reconnect').hidden = true;
        return;
      }
      const routeID =
        location.pathname.split('/')[1] === 'display'
          ? decodeURIComponent(location.pathname.split('/')[2] || '')
          : null;
      if (routeID?.startsWith('win-') && !host.displays.some((item) => item.id === routeID)) {
        const result = await api('/api/status?windows=only');
        if (!isSelectionCurrent(generation)) return;
        const source = result.windows?.find((item) => item.id === routeID);
        if (!source) throw new Error(t('conn.displayGone'));
        return await selectDisplay(source, false, generation);
      }
      const id = routeID ?? localStorage.getItem('tailremote.lastDisplay');
      let next = host.displays.find((d) => d.id === id);
      const fellBackFromRoute = Boolean(routeID && !next);
      next ??= host.displays.find((d) => d.primary) || host.displays[0];
      if (!host.screenRecording && host.platform === 'macos')
        throw new Error(t('conn.needScreenPerm'));
      if (!next) {
        showConnection(t('conn.noDisplay'), true);
        $('addVirtualButton').hidden = host.virtualDisplays === false;
        return;
      }
      if (fellBackFromRoute) {
        history.replaceState(null, '', '/display/' + encodeURIComponent(next.id));
      }
      await selectDisplay(next, false, generation);
    } catch (error) {
      if (!isSelectionCurrent(generation)) return;
      if (error.status === 401 || error.authRequired) {
        showAuth();
        return;
      }
      const isPrereq = error.message === t('conn.needScreenPerm') || error.message === t('conn.displayGone');
      if (isPrereq) showConnection(error.message, true);
      else showConnection(t('conn.failed'), true, { context: 'Web Viewer status', error: error.message || String(error) });
    }
  }

  let windowTimer;
  function watchWindow(source) {
    clearTimeout(windowTimer);
    const notice = $('windowNotice');
    notice.hidden = true;
    if (!source.isWindow) return;
    const vi = document.documentElement.lang.startsWith('vi');
    async function check() {
      if (display !== source) return;
      try {
        const { windows = [] } = await api('/api/status?windows=only');
        if (display !== source) return;
        const selected = windows.find((item) => item.id === source.id);
        const dialog = windows.find((item) => item.owner === source.id && item.active);
        const parent = windows.find((item) => item.id === source.owner);
        const target = dialog || (!selected?.active && parent?.active ? parent : selected);
        notice.hidden = Boolean(selected?.active && !dialog);
        notice.textContent = target ? (vi ? 'Chuyển tới ' : 'Switch to ') + target.name
          : (vi ? 'Cửa sổ đã đóng hoặc thu nhỏ · Chọn lại' : 'Window closed or minimized · Choose another');
        notice.onclick = () => target ? selectDisplay(target, true) : $('displayButton').click();
      } catch {
        // Retry while the session is still selected.
      }
      if (display === source) windowTimer = setTimeout(check, 1200);
    }
    windowTimer = setTimeout(check, 700);
  }

  async function selectDisplay(next, push, generation = beginSelection(), matchViewer = true) {
    if (!isSelectionCurrent(generation)) return;
    await viewerHzReady;
    if (!isSelectionCurrent(generation)) return;
    if (next.isVirtual && matchViewer && !phoneViewer) {
      const isWin = host.platform === 'windows';
      const dpr = Math.max(1, window.devicePixelRatio || 1);
      const targetW = isWin ? Math.round(screen.width * dpr) : screen.width;
      const targetH = isWin ? Math.round(screen.height * dpr) : screen.height;
      const curW = isWin ? (next.pixelWidth || next.width) : next.width;
      const curH = isWin ? (next.pixelHeight || next.height) : next.height;
      const wantHiDPI = !isWin && dpr >= 1.5;
      const curHiDPI = !isWin && (next.pixelWidth || next.width) > next.width;
      if (curW !== targetW || curH !== targetH || curHiDPI !== wantHiDPI) {
        try {
          next = await api('/api/displays/' + encodeURIComponent(next.id) + '/mode', 'POST', isWin
            ? { width: targetW, height: targetH, hiDPI: false }
            : { width: targetW, height: targetH, hiDPI: wantHiDPI });
        } catch {
          // Keep current virtual mode if the host cannot apply this geometry.
        }
      }
    } else if (!next.isWindow && !next.isVirtual && matchViewer && viewIsFit(next.id)) {
      // Pick the monitor mode that best fills this window before the stream starts, so no
      // reconnect is needed. The host puts the original mode back when the last viewer leaves.
      const fitted = await fitDisplayToViewer({
        host,
        display: next,
        viewWidth: stage.clientWidth,
        viewHeight: stage.clientHeight,
      });
      if (fitted?.id === next.id) next = fitted;
    }
    if (!isSelectionCurrent(generation)) return;
    const windowSwitch = Boolean(current && next.isWindow && display?.isWindow);
    if (current && (next.isWindow || display?.isWindow) && !windowSwitch) stopSession();
    if (windowSwitch) {
      input.releaseAll({ cancelPaste: true });
      current.sendInput?.cancelPending?.();
      current.videoReady = false;
    }
    const prevSession = current;
    const prevCodec = prefs?.codec;
    display = next;
    syncCursorBaked();
    let saved = {};
    try {
      const parsed = JSON.parse(localStorage.getItem(prefKey()) || '{}');
      if (parsed && typeof parsed === 'object') saved = parsed;
    } catch {}
    prefs = Object.fromEntries(Object.entries(DEFAULTS).map(([key, value]) => [key, saved[key] ?? value]));
    if (saved.dataSaver === undefined) {
      const oldBitrate = String(saved.maxBitrate ?? '');
      prefs.dataSaver = oldBitrate === '1' || oldBitrate === '6' || (typeof saved.fps === 'number' && saved.fps <= 30);
    } else {
      prefs.dataSaver = Boolean(prefs.dataSaver);
    }
    prefs.fps = streamMode(prefs).fps;
    const hostCodecs = Array.isArray(host.codecs) ? host.codecs : [];
    if (prefs.codec !== 'auto' && !hostCodecs.includes(prefs.codec)) prefs.codec = 'auto';
    if (display.isWindow) prefs.view = 'fit';
    else localStorage.setItem('tailremote.lastDisplay', display.id);
    watchWindow(display);
    const path = '/display/' + encodeURIComponent(display.id);
    if (push) history.pushState(null, '', path);
    else if (location.pathname !== path) history.replaceState(null, '', path);
    document.title =
      host.displays.length > 1
        ? host.name + ' · ' + display.name + ' · 1807TailRemote'
        : host.name + ' · 1807TailRemote';
    if (!touchViewer) zoom.setViewMode(prefs.view);
    else if (display.isWindow && zoom.viewport) {
      const rect = zoom.viewport;
      zoom.zoomAt(1, { x: rect.left + rect.width / 2, y: rect.top + rect.height / 2 });
    }
    setLabel('displayButton', display.name);
    $('displayButton').title = t('toolbar.displayTitle');
    refreshBadges();
    refreshTouchMode();
    refreshSound();
    refreshHud();
    if (
      prevSession?.id &&
      current === prevSession &&
      prevSession.pc?.connectionState === 'connected' &&
      !hostUpdating &&
      prevCodec === prefs.codec &&
      !(prefs.audio && !prevSession.audio)
    ) {
      try {
        while (prevSession.switching) {
          await prevSession.switching;
          if (!isSelectionCurrent(generation) || current !== prevSession) return;
        }
        const mode = streamMode(prefs);
        const switchStarted = performance.now();
        const switchReq = api('/api/sessions/' + encodeURIComponent(prevSession.id) + '/display', 'POST', {
          displayId: display.id,
          fps: mode.fps,
          maxBitrateMbps: mode.maxBitrateMbps,
          updateBitrate: true,
          showCursor: touchViewer && prefs.touch === 'touch',
        });
        prevSession.switching = switchReq.catch(() => {});
        try {
          await switchReq;
        } finally {
          if (prevSession.switching) prevSession.switching = null;
        }
        if (!isSelectionCurrent(generation) || current !== prevSession) return;
        if (windowSwitch) {
          prevSession.sendRaw('request-keyframe');
          // Keep input paused until the decoder presents the new window geometry.
          const ready = await new Promise((resolve) => {
            const deadline = performance.now() + 2000;
            const check = () => {
              if (current !== prevSession || !isSelectionCurrent(generation)) return resolve(false);
              if (Math.abs(video.videoWidth - next.pixelWidth) <= 1 &&
                  Math.abs(video.videoHeight - next.pixelHeight) <= 1) return resolve(true);
              if (performance.now() >= deadline) return resolve(false);
              setTimeout(check, 30);
            };
            if (video.requestVideoFrameCallback) {
              const timer = setTimeout(() => resolve(false), 2100);
              video.requestVideoFrameCallback(() => { clearTimeout(timer); check(); });
            } else setTimeout(check, 100);
          });
          if (!isSelectionCurrent(generation) || current !== prevSession) return;
          if (!ready) throw new Error('Window switch timed out');
          prevSession.videoReady = true;
          prevSession.timing = 'Switch ' + Math.round(performance.now() - switchStarted) + ' ms';
        }
        claimTab(display.id);
        prevSession.applyAudio?.();
        prevSession.sendRaw?.('request-keyframe');
        return;
      } catch {
        if (!isSelectionCurrent(generation)) return;
      }
    }
    if (current) stopSession();
    await connect();
  }

  function createDisplayConfigHandler(session) {
    return async () => {
      if (current !== session) return;
      if (display?.isWindow) return;
      const gen = selectionGeneration;
      try {
        const status = await api('/api/status');
        if (current !== session || !isSelectionCurrent(gen)) return;
        host = status;
        const next = display ? status.displays.find((d) => d.id === display.id) : null;
        if (next) {
          await selectDisplay(next, false, beginSelection(), false);
        } else {
          const fallback = status.displays.find((d) => d.primary) || status.displays[0];
          if (fallback) {
            history.replaceState(null, '', '/display/' + encodeURIComponent(fallback.id));
            await selectDisplay(fallback, false, beginSelection(), false);
          } else {
            panels?.closePanel();
            stopSession();
            display = null;
            syncCursorBaked();
            prefs = null;
            setSuppressAutoReconnect(true);
            showConnection(t('conn.noDisplay'), true);
            $('addVirtualButton').hidden = status.virtualDisplays === false;
          }
        }
      } catch (err) {
        if (current === session && isSelectionCurrent(gen)) {
          showConnection(t('conn.failed'), true, { context: 'Display refresh', error: err.message || String(err) });
        }
      }
    };
  }

  initOverlay({
    getHost,
    getDisplay,
    getPrefs,
    getPanels: () => panels,
    getTransfer: () => transfer,
    getCurrent,
    getConnStates: () => ({ ice: lastIceState, conn: lastConnState }),
    getRtcStats: () => lastRtcStats,
    refreshRtcStats: () => snapshotRtcStats(),
    recordRtcStats,
    clearConnectOverlay: () => clearConnectOverlay(),
    reveal,
    load,
  });
  initSession({
    touchViewer,
    getHost,
    getDisplay,
    getPrefs,
    refreshSound,
    scheduleHide,
    onFirstFrame: () => {
      if (!hasPlayedFirstFrame) {
        hasPlayedFirstFrame = true;
        initialHideUntil = performance.now() + 2800;
        reveal(2800);
        if (touchViewer) {
          let seen = false;
          try { seen = localStorage.getItem('tailremote.gesturesSeen') === '1'; } catch {}
          if (!seen) panels.showGestureHelp();
        }
      } else {
        scheduleHide();
      }
    },
    onDisplayChange: createDisplayConfigHandler,
    getInput: () => input,
    getTransfer: () => transfer,
  });

  // Re-fit after the window is resized, rotated or goes full screen, once it has settled.
  let refitTimer = null;
  let lastFitSize = '';
  async function refitToViewer(force = false) {
    const size = stage.clientWidth + 'x' + stage.clientHeight;
    const session = current;
    if ((!force && size === lastFitSize) || !display || display.isWindow || display.isVirtual || !viewIsFit(display.id)) return;
    if (!session?.id || session.pc?.connectionState !== 'connected' || hostUpdating) return;
    lastFitSize = size;
    const generation = getSelectionGeneration();
    const fitted = await fitDisplayToViewer({
      host,
      display,
      viewWidth: stage.clientWidth,
      viewHeight: stage.clientHeight,
      sessionID: session.id,
    });
    if (!fitted || fitted.id !== display?.id || !isSelectionCurrent(generation) || current !== session) return;
    setDisplay(fitted);
    refreshBadges();
    if (!touchViewer && prefs) zoom.setViewMode(prefs.view);
    connect();
  }
  window.addEventListener('resize', () => {
    clearTimeout(refitTimer);
    refitTimer = setTimeout(refitToViewer, 1200);
  });

  $('revealBar').onclick = () => reveal();
  $('switchDirection').onclick = () => connect(true);
  $('keepDirection').onclick = () => showConnection(t('conn.kept'), true);
  $('reconnect').onclick = load;
  $('chooseDisplay').onclick = () => $('displayButton').click();
  $('moreControls').onclick = () => {
    const expanded = $('toolbar').classList.toggle('mobile-expanded');
    $('moreControls').setAttribute('aria-expanded', String(expanded));
  };
  $('fallbackH264Button').onclick = () => {
    if (hostUpdating || !display || !prefs) return;
    resetStartupRecovery();
    prefs.codec = 'H264';
    prefs.dataSaver = true;
    prefs.fps = streamMode(prefs).fps;
    save();
    refreshBadges();
    connect();
  };
  $('addVirtualButton').onclick = async () => {
    const button = $('addVirtualButton');
    button.disabled = true;
    const generation = beginSelection();
    try {
      const created = await api('/api/displays', 'POST', {
        width: screen.width,
        height: screen.height,
        hiDPI: window.devicePixelRatio >= 1.5,
      });
      await selectDisplay(created, true, generation);
    } catch (error) {
      if (!isSelectionCurrent(generation)) return;
      if (error.code === 'vdd-not-installed') showConnection(error.message, true);
      else showConnection(t('conn.failed'), true, { context: 'Add virtual display', error: error.message || String(error) });
      button.hidden = false;
    } finally {
      button.disabled = false;
    }
  };
  toolbar.onpointerenter = () => clearTimeout(hideTimer);
  toolbar.onpointerleave = () => scheduleHide();
  toolbar.addEventListener('keydown', (e) => {
    if (e.key === 'Escape' && !panel.open) {
      e.preventDefault();
      stage.focus({ preventScroll: true });
      collapse();
    }
  });
  stage.addEventListener('pointerdown', () => {
    if (!toolbar.classList.contains('collapsed') && !panel.open) collapse();
  });

  const zoom = touchViewer ? createZoom(stage, video) : createDesktopView(stage, video, $('desktopExtent'), () => (
    display && display.width > 0 ? display.pixelWidth / display.width : devicePixelRatio
  ));
  $('quickActual').hidden = touchViewer;
  $('quickActual').setAttribute('aria-label', t('panel.actual'));
  $('quickActual').onclick = () => {
    if (!prefs) return;
    panels.closePanel();
    prefs.view = 'actual';
    save();
    zoom.setViewMode('actual');
    $('quickActual').setAttribute('aria-pressed', 'true');
  };
  $('quickFit').onclick = () => {
    if (!prefs) return;
    panels.closePanel();
    if (touchViewer) {
      const rect = zoom.viewport;
      if (rect) zoom.zoomAt(1, { x: rect.left + rect.width / 2, y: rect.top + rect.height / 2 });
    } else {
      prefs.view = 'fit';
      save();
      zoom.setViewMode('fit');
      $('quickActual').setAttribute('aria-pressed', 'false');
    }
  };
  transfer = installTransfer({
    stage,
    zoom,
    getCurrent,
    getDisplay,
    getHostName: () => host?.name || 'host',
  });
  input = installInput({
    zoom,
    touchViewer,
    stage,
    touchCursor: $('touchCursor'),
    softKeyboard: $('softKeyboard'),
    keyboardMode: () => keyboardMode,
    onImeConflict: () => transfer.showToast(t('keyboard.conflict'), 10000, {
      actionLabel: t('keyboard.change'),
      onAction: () => {
        reveal(10000);
        if ($('keyboardModeButton').getAttribute('aria-expanded') !== 'true') $('keyboardModeButton').click();
      },
    }),
    mode: () => prefs?.touch || 'trackpad',
    send: (data) => {
      if (display?.isWindow && !current?.videoReady) return false;
      return current?.sendInput(data) ?? false;
    },
    cancelPending: () => current?.sendInput.cancelPending?.(),
    onBeforePaste: transfer.syncClipboardBeforePaste,
    onRemoteClipboardAction: transfer.noteRemoteClipboardAction,
  });
  panels = installPanels({
    getKeyboardMode: () => keyboardMode,
    setKeyboardMode,
    panel,
    toolbar,
    stage,
    zoom,
    touchViewer,
    phoneViewer,
    input,
    getHost,
    setHost: (next) => { host = next; },
    getDisplay,
    setDisplay,
    getPrefs,
    getCurrent,
    save,
    streamMode,
    codecName,
    selectDisplay,
    beginSelection,
    getSelectionGeneration,
    isSelectionCurrent,
    connect,
    load,
    refreshBadges,
    refreshHud,
    scheduleHide,
    clearHideTimer: () => clearTimeout(hideTimer),
    onHostUpdate: receiveHostUpdate,
    showToast: (msg, ms) => transfer.showToast(msg, ms),
    refitDisplay: () => refitToViewer(true),
    disconnect: () => {
      if (hostUpdating) return;
      beginSelection();
      clearTimeout(refitTimer);
      panels.closePanel();
      setSuppressAutoReconnect(true);
      stopSession();
      showConnection(t('ux.disconnected', { name: host?.name || 'TailRemote' }), true);
      $('connection').classList.remove('failed');
      $('connection').classList.add('ended');
      $('reconnect').focus({ preventScroll: true });
    },
  });
  const { refreshTouchMode } = installMobileUI({
    touchViewer,
    zoom,
    input,
    getHost,
    getPrefs,
    save,
    closePanel: panels.closePanel,
  });

  window.addEventListener('popstate', load);
  window.addEventListener('pagehide', () => {
    beginSelection();
    retireOnPageHide();
  });
  window.addEventListener('pageshow', (event) => {
    if (event.persisted) load();
  });
  onLanguageChange(() => {
    if (display) {
      setLabel('displayButton', display.name);
      $('displayButton').title = t('toolbar.displayTitle');
    }
    refreshBadges();
    if (prefs) refreshSound();
    refreshPin();
    const activeFS = Boolean(document.fullscreenElement);
    setLabel('full', activeFS ? t('toolbar.exitFullscreen') : t('toolbar.fullscreen'));
    if (panel.open) panels.closePanel();
  });
  load();
}
