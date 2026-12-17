package com.romm.desktop.streaming

import com.romm.androidtv.controller.config.StreamPauseShortcut

/**
 * Generates the self-contained JavaScript injected into proxied Webstation/Selkies
 * streaming pages (`/__rommulus/overlay.js`).
 *
 * Responsibilities:
 *  1. Runs in BOTH the outer Webstation frame and the inner `#session-frame` Selkies iframe
 *     (both same-origin on `http://127.0.0.1:<port>`):
 *       - Wraps `navigator.getGamepads()` so that while the RomMulus Pause Menu is open
 *         (or waiting for buttons to release on resume), Selkies receives neutral/released
 *         gamepad snapshots and NEVER acts on pause-menu navigation.
 *       - Injects CSS hiding Webstation & Selkies web chrome (`#video-grid`, `#chat-dock`,
 *         `#dashboard-root`) and hides the remote OS cursor while playing.
 *  2. In the top window only (`window === window.top`):
 *       - Renders a full-featured RomMulus In-Stream Pause Menu directly over the live video
 *         (matching Android's `StreamingActivity`: Resume, Video Bitrate presets,
 *         4:3 & 16:9 Stream Resolution presets, Pause Menu Shortcut remapping, Live Save
 *         States, Save & Exit, Disconnect).
 *       - Polls the raw physical Gamepad API directly for the configured Pause Menu shortcut
 *         (default `L3 + R3`, buttons 10 + 11) to toggle the pause menu, and drives menu
 *         navigation with D-pad/stick/A/B (plus keyboard/mouse).
 *       - Talks back to `DesktopStreamProxy` (`/__rommulus/api/...`) using the per-session
 *         bearer header `X-Rommulus-Token`.
 */
internal object DesktopStreamOverlayScript {

    data class Config(
        val controlToken: String,
        val romTitle: String,
        val containerLabel: String,
        val multiplayer: Boolean,
        val isJoiner: Boolean = false,
        val hostUsername: String? = null,
        val supportsLiveStates: Boolean,
        val maxSlots: Int,
        val initialBitrateKbps: Int?,
        val initialPauseShortcut: StreamPauseShortcut = StreamPauseShortcut.DEFAULT,
        val initialFullscreen: Boolean = true,
        val allowDisplayModeToggle: Boolean = true,
    )

    private fun jsString(value: String): String = buildString(value.length + 2) {
        append('"')
        for (ch in value) {
            when (ch) {
                '\\' -> append("\\\\")
                '"' -> append("\\\"")
                '\n' -> append("\\n")
                '\r' -> append("\\r")
                '\t' -> append("\\t")
                '<' -> append("\\u003c")
                '>' -> append("\\u003e")
                else -> append(ch)
            }
        }
        append('"')
    }

    fun render(config: Config): String {
        val hasManualSlots = config.supportsLiveStates && config.maxSlots > 0
        val slotCount = if (hasManualSlots) config.maxSlots.coerceAtMost(5) else 0
        val bitrateVal = config.initialBitrateKbps?.toString() ?: "null"
        val primaryJs = DesktopStreamPauseShortcutCodec.toJsLiteral(
            DesktopStreamPauseShortcutCodec.toW3cInput(config.initialPauseShortcut.primary),
        )
        val secondaryJs = DesktopStreamPauseShortcutCodec.toJsLiteral(
            DesktopStreamPauseShortcutCodec.toW3cInput(config.initialPauseShortcut.secondary),
        )

        return """
(function() {
  'use strict';
  if (window.__rommulusOverlayInstalled) return;
  window.__rommulusOverlayInstalled = true;

  var CFG = {
    token: ${jsString(config.controlToken)},
    romTitle: ${jsString(config.romTitle)},
    containerLabel: ${jsString(config.containerLabel)},
    multiplayer: ${config.multiplayer},
    isJoiner: ${config.isJoiner},
    hostUsername: ${config.hostUsername?.let(::jsString) ?: "null"},
    slotCount: $slotCount,
    initialBitrateKbps: $bitrateVal,
    initialPauseShortcut: { primary: $primaryJs, secondary: $secondaryJs },
    initialFullscreen: ${config.initialFullscreen},
    allowDisplayModeToggle: ${config.allowDisplayModeToggle}
  };

  // ── 1. Hide Webstation / Selkies chrome & remote cursor (Android v0.4.0 parity) ──
  function injectHideCss() {
    if (document.getElementById('romm-hide-stream-chrome')) return;
    var st = document.createElement('style');
    st.id = 'romm-hide-stream-chrome';
    st.textContent =
      '#video-grid,#chat-dock,#chat-peek,#video-toggle-handle,#touch-opacity-popover,#dashboard-root{' +
        'display:none!important;visibility:hidden!important;pointer-events:none!important;}' +
      '#content,#session-frame{width:100vw!important;height:100vh!important;inset:0!important;border:0!important;}' +
      'body:not(.rommulus-menu-open),body:not(.rommulus-menu-open) canvas,body:not(.rommulus-menu-open) video{' +
        'cursor:none!important;}' +
      'body>canvas[style*="999999"]{display:none!important;visibility:hidden!important;}';
    (document.head || document.documentElement).appendChild(st);
  }
  injectHideCss();
  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', injectHideCss, { once: true });
  }
  // Nudge Selkies layout & browser video compositor after initial load so macOS
  // Chrome `--app=` windows never stall on a black video frame before a resize.
  [600, 1800, 3500].forEach(function(ms) {
    setTimeout(function() {
      try { window.dispatchEvent(new Event('resize')); } catch (e) {}
    }, ms);
  });

  // ── 2. Neutralizing navigator.getGamepads() gate (runs in top + child iframes) ──
  var origGetGamepads = navigator.getGamepads ? navigator.getGamepads.bind(navigator) : function() { return []; };

  function makeNeutralGamepad(gp) {
    if (!gp) return null;
    var btns = [];
    for (var i = 0; i < (gp.buttons ? gp.buttons.length : 0); i++) {
      btns.push({ pressed: false, touched: false, value: 0 });
    }
    var axes = [];
    for (var j = 0; j < (gp.axes ? gp.axes.length : 0); j++) {
      axes.push(0);
    }
    return {
      id: gp.id,
      index: gp.index,
      connected: gp.connected,
      timestamp: performance.now(),
      mapping: gp.mapping,
      axes: axes,
      buttons: btns,
      vibrationActuator: gp.vibrationActuator || null
    };
  }

  function isGameInputBlocked() {
    try {
      return !!(window.top && (window.top.__rommulusPaused || window.top.__rommulusWaitRelease));
    } catch (e) {
      return !!(window.__rommulusPaused || window.__rommulusWaitRelease);
    }
  }

  if (navigator.getGamepads) {
    var wrappedGetGamepads = function() {
      var raw = origGetGamepads();
      try {
        if (window.top && typeof window.top.__rommulusFeedGamepads === 'function') {
          window.top.__rommulusFeedGamepads(raw);
        }
      } catch (e) {}
      if (!isGameInputBlocked()) return raw;
      var out = [];
      for (var i = 0; i < raw.length; i++) {
        out.push(makeNeutralGamepad(raw[i]));
      }
      return out;
    };
    try {
      Object.defineProperty(navigator, 'getGamepads', {
        configurable: true,
        writable: true,
        value: wrappedGetGamepads
      });
    } catch (e) {
      navigator.getGamepads = wrappedGetGamepads;
    }
  }

  // Child iframes (#session-frame / Selkies) forward toggle/menu keyboard events to top window
  // and block keyboard leakage into the game while the pause menu is open.
  if (window !== window.top) {
    window.addEventListener('keydown', function(ev) {
      try {
        if (window.top && typeof window.top.__rommulusHandleKey === 'function') {
          if (window.top.__rommulusHandleKey(ev)) {
            ev.preventDefault();
            ev.stopPropagation();
          }
        }
      } catch (e) {}
    }, true);
    return;
  }

  // ── 3. Top-window RomMulus In-Stream Pause Menu ──
  window.__rommulusPaused = false;
  window.__rommulusWaitRelease = false;

  // Capture Webstation's room WebSocket (Worker or direct WS) so hosts can assign
  // multiplayer controller ports 1-4 right from the Pause Menu with a controller.
  var roomSocket = null;
  function parseSlots(raw) {
    var list = Array.isArray(raw) ? raw : [raw];
    var out = [];
    for (var i = 0; i < list.length; i++) {
      var v = list[i];
      if (typeof v === 'number' && isFinite(v) && Math.floor(v) === v && v >= 1 && v <= 4) {
        if (out.indexOf(v) === -1) out.push(v);
      }
    }
    out.sort(function(a, b) { return a - b; });
    return out;
  }
  function formatSlotBadge(slots, currentPort) {
    if (!slots || slots.length === 0) return '';
    if (slots.length === 1 && slots[0] === currentPort) return '';
    if (slots.length === 1) return ' • Port ' + slots[0];
    return ' • Ports ' + slots.join(', ');
  }
  function countConnectedLocalGamepads() {
    var raw = origGetGamepads();
    var count = 0;
    for (var i = 0; i < raw.length; i++) {
      if (raw[i] && raw[i].connected !== false) count++;
    }
    return Math.min(count, 4);
  }
  function filterParticipants(viewers) {
    if (!Array.isArray(viewers)) return [];
    return viewers.filter(function(v) {
      return v && v.publicId && v.online && v.permission !== 'readonly';
    }).map(function(v) {
      return {
        publicId: String(v.publicId),
        username: v.username ? String(v.username) : 'Player',
        permission: v.permission ? String(v.permission) : 'participant',
        slots: parseSlots(v.slot)
      };
    });
  }
  function handleRoomJson(raw) {
    if (typeof raw !== 'string') return;
    try {
      var d = JSON.parse(raw);
      if (d && d.type === 'state_update' && Array.isArray(d.viewers)) {
        state.participants = filterParticipants(d.viewers);
        if (state.open) renderMenu();
      }
    } catch (e) {}
  }
  if (typeof Worker !== 'undefined' && Worker.prototype && Worker.prototype.postMessage) {
    var origWorkerPost = Worker.prototype.postMessage;
    Worker.prototype.postMessage = function(msg) {
      try {
        if (msg && msg.type === 'open' && typeof msg.url === 'string' && msg.url.indexOf('/ws/room') !== -1) {
          if (!this.__rommHooked) {
            this.__rommHooked = true;
            roomSocket = { kind: 'worker', target: this };
            this.addEventListener('message', function(ev) {
              var payload = ev && ev.data;
              if (payload && payload.type === 'message' && typeof payload.data === 'string') {
                handleRoomJson(payload.data);
              }
            });
          }
        }
      } catch (e) {}
      return origWorkerPost.apply(this, arguments);
    };
  }
  if (typeof WebSocket !== 'undefined') {
    var OrigWS = window.WebSocket;
    function WrappedWS(url, protocols) {
      var ws = arguments.length > 1 ? new OrigWS(url, protocols) : new OrigWS(url);
      try {
        if (String(url).indexOf('/ws/room') !== -1) {
          roomSocket = { kind: 'ws', target: ws };
          ws.addEventListener('message', function(ev) {
            if (ev && typeof ev.data === 'string') handleRoomJson(ev.data);
          });
        }
      } catch (e) {}
      return ws;
    }
    WrappedWS.prototype = OrigWS.prototype;
    WrappedWS.CONNECTING = OrigWS.CONNECTING;
    WrappedWS.OPEN = OrigWS.OPEN;
    WrappedWS.CLOSING = OrigWS.CLOSING;
    WrappedWS.CLOSED = OrigWS.CLOSED;
    window.WebSocket = WrappedWS;
  }
  function sendRoomPayload(payload) {
    if (!roomSocket || !roomSocket.target) return false;
    try {
      if (roomSocket.kind === 'worker') {
        roomSocket.target.postMessage({ type: 'send', data: payload });
        return true;
      }
      if (roomSocket.kind === 'ws' && roomSocket.target.readyState === 1) {
        roomSocket.target.send(payload);
        return true;
      }
    } catch (e) {}
    return false;
  }
  function assignRoomSlot(publicId, slot) {
    if (!publicId) return false;
    var payload = JSON.stringify({
      action: 'assign_slot',
      viewer_public_id: String(publicId),
      slot: (slot === null || slot === undefined) ? null : Number(slot)
    });
    return sendRoomPayload(payload);
  }
  function releaseRoomSlot(slot) {
    var n = Number(slot);
    if (!isFinite(n) || Math.floor(n) !== n || n < 1 || n > 4) return false;
    var payload = JSON.stringify({
      action: 'release_slot',
      slot: n
    });
    return sendRoomPayload(payload);
  }
  function unassignRoomPort(holder, port) {
    if (!holder) return false;
    if (holder.slots && holder.slots.length > 1) {
      return releaseRoomSlot(port);
    }
    return assignRoomSlot(holder.publicId, null);
  }

  var BITRATE_OPTIONS = [
    { label: 'Auto (Default)', kbps: null },
    { label: '2 Mbps', kbps: 2000 },
    { label: '4 Mbps', kbps: 4000 },
    { label: '8 Mbps', kbps: 8000 },
    { label: '12 Mbps', kbps: 12000 },
    { label: '16 Mbps', kbps: 16000 },
    { label: '20 Mbps', kbps: 20000 }
  ];

  var RESOLUTION_OPTIONS = [
    { label: '1280 × 720 (16:9 — Default)', shortLabel: '1280×720', width: 1280, height: 720 },
    { label: '1280 × 800 (16:10)', shortLabel: '1280×800', width: 1280, height: 800 },
    { label: '1920 × 1080 (16:9)', shortLabel: '1920×1080', width: 1920, height: 1080 },
    { label: '1440 × 1080 (4:3)', shortLabel: '1440×1080 (4:3)', width: 1440, height: 1080 },
    { label: '1280 × 960 (4:3)', shortLabel: '1280×960 (4:3)', width: 1280, height: 960 },
    { label: '1024 × 768 (4:3)', shortLabel: '1024×768 (4:3)', width: 1024, height: 768 },
    { label: '800 × 600 (4:3)', shortLabel: '800×600 (4:3)', width: 800, height: 600 },
    { label: '640 × 480 (4:3)', shortLabel: '640×480 (4:3)', width: 640, height: 480 },
    { label: '1366 × 768 (16:9)', shortLabel: '1366×768', width: 1366, height: 768 },
    { label: '1920 × 1200 (16:10)', shortLabel: '1920×1200', width: 1920, height: 1200 },
    { label: '2560 × 1440 (16:9)', shortLabel: '2560×1440', width: 2560, height: 1440 },
    { label: '3840 × 2160 (16:9)', shortLabel: '3840×2160', width: 3840, height: 2160 }
  ];

  var W3C_BUTTON_LABELS = [
    'Button A', 'Button B', 'Button X', 'Button Y',
    'L1', 'R1', 'L2', 'R2',
    'Select', 'Start', 'L3', 'R3',
    'D-Pad Up', 'D-Pad Down', 'D-Pad Left', 'D-Pad Right'
  ];
  var W3C_AXIS_LABELS = [
    ['Left Stick Left', 'Left Stick Right'],
    ['Left Stick Up', 'Left Stick Down'],
    ['Right Stick Left', 'Right Stick Right'],
    ['Right Stick Up', 'Right Stick Down']
  ];
  var DEFAULT_SHORTCUT = {
    primary: { kind: 'button', index: 10, label: 'L3' },
    secondary: { kind: 'button', index: 11, label: 'R3' }
  };

  function sameShortcutInput(a, b) {
    if (!a || !b) return false;
    return a.kind === b.kind && a.index === b.index && (a.polarity || 0) === (b.polarity || 0);
  }

  function distinctShortcutInputs(sc) {
    var list = [];
    if (sc && sc.primary) list.push(sc.primary);
    if (sc && sc.secondary && !sameShortcutInput(sc.primary, sc.secondary)) list.push(sc.secondary);
    return list;
  }

  function shortcutSummary(sc) {
    var list = distinctShortcutInputs(sc);
    if (list.length === 0) return 'Disabled';
    if (list.length === 1) return list[0].label;
    return list[0].label + ' + ' + list[1].label;
  }

  function shortcutActionDesc(sc) {
    var list = distinctShortcutInputs(sc);
    if (list.length === 0) return 'Disabled (use F9)';
    if (list.length === 1) return 'Press ' + list[0].label;
    return 'Hold ' + list[0].label + ' + ' + list[1].label;
  }

  function persistPauseShortcut() {
    var p = state.pauseShortcut.primary
      ? { kind: state.pauseShortcut.primary.kind, index: state.pauseShortcut.primary.index, polarity: state.pauseShortcut.primary.polarity }
      : null;
    var s = state.pauseShortcut.secondary
      ? { kind: state.pauseShortcut.secondary.kind, index: state.pauseShortcut.secondary.index, polarity: state.pauseShortcut.secondary.polarity }
      : null;
    apiPost('/__rommulus/api/pause-shortcut', { primary: p, secondary: s }).catch(function() {});
  }

  var state = {
    open: false,
    view: 'main', // 'main' | 'ports' | 'assignPort' | 'bitrate' | 'resolution' | 'shortcut' | 'states' | 'disconnect'
    selectedIndex: 0,
    selectedBitrateKbps: CFG.initialBitrateKbps,
    selectedResolution: null,
    fullscreen: !!CFG.initialFullscreen,
    displayModeBusy: false,
    pauseShortcut: {
      primary: CFG.initialPauseShortcut ? CFG.initialPauseShortcut.primary : DEFAULT_SHORTCUT.primary,
      secondary: CFG.initialPauseShortcut ? CFG.initialPauseShortcut.secondary : DEFAULT_SHORTCUT.secondary
    },
    captureSlot: null, // 'primary' | 'secondary' | null
    captureAwaitingNeutral: false,
    participants: [],
    assignPortNumber: 1,
    notice: null,
    exiting: false
  };

  function postToSelkies(msg) {
    try { window.postMessage(msg, window.location.origin); } catch (e) {}
    var frames = document.querySelectorAll('iframe');
    for (var i = 0; i < frames.length; i++) {
      try {
        if (frames[i].contentWindow) {
          frames[i].contentWindow.postMessage(msg, window.location.origin);
        }
      } catch (e) {}
    }
  }

  function applyBitrate(kbps) {
    var settings = (kbps != null)
      ? { rate_control_mode: 'cbr', video_bitrate: kbps }
      : { video_bitrate: 8000 };
    postToSelkies({ type: 'settings', settings: settings });
  }

  function applyResolution(opt) {
    postToSelkies({ type: 'setManualResolution', width: opt.width, height: opt.height });
  }

  function apiGet(path) {
    return fetch(path, {
      method: 'GET',
      headers: {
        'X-Rommulus-Token': CFG.token
      }
    }).then(function(r) { return r.json(); });
  }

  function apiPost(path, payload) {
    return fetch(path, {
      method: 'POST',
      headers: {
        'Content-Type': 'application/json',
        'X-Rommulus-Token': CFG.token
      },
      body: JSON.stringify(payload || {})
    }).then(function(r) { return r.json(); });
  }

  function syncDisplayModeState() {
    if (!CFG.allowDisplayModeToggle) return;
    apiGet('/__rommulus/api/display-mode').then(function(res) {
      if (res && res.ok && typeof res.fullscreen === 'boolean' && state.fullscreen !== res.fullscreen) {
        state.fullscreen = res.fullscreen;
        if (state.open) renderMenu();
      }
    }).catch(function() {});
  }

  function toggleDisplayMode() {
    if (!CFG.allowDisplayModeToggle || state.displayModeBusy) return;
    state.displayModeBusy = true;
    var targetFullscreen = !state.fullscreen;
    apiPost('/__rommulus/api/display-mode', { toggle: true })
      .then(function(res) {
        state.displayModeBusy = false;
        if (res && res.ok) {
          state.fullscreen = (typeof res.fullscreen === 'boolean') ? res.fullscreen : targetFullscreen;
          state.notice = state.fullscreen ? 'Switched to Fullscreen' : 'Switched to Windowed';
          renderMenu();
          return;
        }
        // Fallback for non-CDP browsers: try standard DOM Fullscreen API.
        try {
          if (document.fullscreenElement && document.exitFullscreen) {
            document.exitFullscreen().catch(function() {});
            state.fullscreen = false;
            state.notice = 'Switched to Windowed';
          } else if (document.documentElement && document.documentElement.requestFullscreen) {
            document.documentElement.requestFullscreen().catch(function() {});
            state.fullscreen = true;
            state.notice = 'Switched to Fullscreen';
          } else {
            state.notice = 'Press F11 to toggle Fullscreen / Windowed';
          }
        } catch (e) {
          state.notice = 'Press F11 to toggle Fullscreen / Windowed';
        }
        renderMenu();
      })
      .catch(function() {
        state.displayModeBusy = false;
        state.notice = 'Press F11 to toggle Fullscreen / Windowed';
        renderMenu();
      });
  }

  function currentItems() {
    if (state.exiting) return [];
    if (state.view === 'main') {
      var brLabel = 'Auto';
      for (var i = 0; i < BITRATE_OPTIONS.length; i++) {
        if (BITRATE_OPTIONS[i].kbps === state.selectedBitrateKbps) {
          brLabel = BITRATE_OPTIONS[i].label;
          break;
        }
      }
      var resLabel = state.selectedResolution ? state.selectedResolution.shortLabel : 'Auto';
      var list = [
        { label: 'Resume', primary: true, action: function() { closeMenu(); } }
      ];
      if (!CFG.isJoiner && (CFG.multiplayer || state.participants.length > 1)) {
        var waiting = state.participants.filter(function(p) { return p.slots.length === 0; }).length;
        var portsLabel = waiting > 0
          ? ('Controller Ports (' + waiting + ' waiting)')
          : (state.participants.length > 0 ? ('Controller Ports (' + state.participants.length + ' online)') : 'Controller Ports');
        list.push({ label: portsLabel, action: function() { switchView('ports'); } });
      }
      if (CFG.allowDisplayModeToggle) {
        list.push({
          label: 'Display Mode: ' + (state.fullscreen ? 'Fullscreen' : 'Windowed'),
          action: function() { toggleDisplayMode(); }
        });
      }
      list.push(
        { label: 'Video Bitrate: ' + brLabel, action: function() { switchView('bitrate'); } },
        { label: 'Stream Resolution: ' + resLabel, action: function() { switchView('resolution'); } },
        { label: 'Pause Menu Shortcut: ' + shortcutSummary(state.pauseShortcut), action: function() { switchView('shortcut'); } }
      );
      if (CFG.isJoiner) {
        list.push({ label: 'Leave Stream', danger: true, action: function() { triggerExit(false); } });
      } else {
        if (CFG.slotCount > 0) {
          list.push({ label: 'Live Save States', action: function() { switchView('states'); } });
        }
        list.push({ label: 'Save & Exit', action: function() { triggerExit(true); } });
        list.push({ label: 'Exit Without Save State', danger: true, action: function() { switchView('disconnect'); } });
      }
      return list;
    }
    if (state.view === 'ports') {
      var pItems = [];
      for (var p = 1; p <= 4; p++) {
        (function(port) {
          var holder = null;
          for (var j = 0; j < state.participants.length; j++) {
            if (state.participants[j].slots.indexOf(port) !== -1) { holder = state.participants[j]; break; }
          }
          var pLabel = holder
            ? ('Port ' + port + ': ' + holder.username + (holder.permission === 'controller' ? ' (Host)' : ''))
            : ('Port ' + port + ': Unassigned');
          pItems.push({
            label: pLabel,
            primary: !!holder,
            action: function() {
              state.assignPortNumber = port;
              switchView('assignPort');
            }
          });
        })(p);
      }
      var hostPart = null;
      for (var h = 0; h < state.participants.length; h++) {
        if (state.participants[h].permission === 'controller') { hostPart = state.participants[h]; break; }
      }
      var localPadCount = countConnectedLocalGamepads();
      if (hostPart && localPadCount >= 2) {
        (function(host, count) {
          var allAssigned = true;
          for (var cp = 1; cp <= count; cp++) {
            if (host.slots.indexOf(cp) === -1) { allAssigned = false; break; }
          }
          pItems.push({
            label: allAssigned
              ? ('✓ Ports 1–' + count + ' Assigned to Host')
              : ('Assign Ports 1–' + count + ' to Host (' + count + ' controllers)'),
            action: function() {
              for (var ap = 1; ap <= count; ap++) {
                if (host.slots.indexOf(ap) === -1) assignRoomSlot(host.publicId, ap);
              }
              state.notice = 'Assigned Ports 1–' + count + ' to ' + host.username;
              renderMenu();
            }
          });
        })(hostPart, localPadCount);
      }
      pItems.push({ label: 'Back', action: function() { switchView('main'); } });
      return pItems;
    }
    if (state.view === 'assignPort') {
      var portNum = state.assignPortNumber || 1;
      var aItems = [];
      var currentHolder = null;
      state.participants.forEach(function(pt) {
        var isCur = pt.slots.indexOf(portNum) !== -1;
        if (isCur) currentHolder = pt;
        var hostTag = pt.permission === 'controller' ? ' (Host)' : '';
        var slotTag = formatSlotBadge(pt.slots, portNum);
        aItems.push({
          label: (isCur ? '✓ ' : '') + pt.username + hostTag + slotTag,
          primary: isCur,
          action: function() {
            assignRoomSlot(pt.publicId, portNum);
            state.notice = 'Assigned Port ' + portNum + ' to ' + pt.username;
            switchView('ports');
          }
        });
      });
      if (currentHolder) {
        (function(holder) {
          aItems.push({
            label: 'Unassign Port ' + portNum,
            danger: true,
            action: function() {
              unassignRoomPort(holder, portNum);
              state.notice = 'Unassigned Port ' + portNum + ' from ' + holder.username;
              switchView('ports');
            }
          });
        })(currentHolder);
      }
      aItems.push({ label: 'Back', action: function() { switchView('ports'); } });
      return aItems;
    }
    if (state.view === 'bitrate') {
      var bItems = BITRATE_OPTIONS.map(function(opt) {
        var active = opt.kbps === state.selectedBitrateKbps;
        return {
          label: (active ? '✓ ' : '') + opt.label,
          primary: active,
          action: function() {
            state.selectedBitrateKbps = opt.kbps;
            applyBitrate(opt.kbps);
            state.notice = 'Video bitrate: ' + opt.label;
            apiPost('/__rommulus/api/bitrate', { kbps: opt.kbps }).catch(function() {});
            switchView('main');
          }
        };
      });
      bItems.push({ label: 'Back', action: function() { switchView('main'); } });
      return bItems;
    }
    if (state.view === 'resolution') {
      var rItems = RESOLUTION_OPTIONS.map(function(opt) {
        var active = state.selectedResolution && state.selectedResolution.width === opt.width && state.selectedResolution.height === opt.height;
        return {
          label: (active ? '✓ ' : '') + opt.label,
          primary: !!active,
          action: function() {
            state.selectedResolution = opt;
            applyResolution(opt);
            state.notice = 'Resolution: ' + opt.shortLabel;
            switchView('main');
          }
        };
      });
      rItems.push({ label: 'Back', action: function() { switchView('main'); } });
      return rItems;
    }
    if (state.view === 'shortcut') {
      if (state.captureSlot) {
        return [
          {
            label: 'Clear Slot',
            danger: true,
            action: function() {
              var slot = state.captureSlot;
              state.captureSlot = null;
              state.captureAwaitingNeutral = false;
              state.pauseShortcut[slot] = null;
              state.notice = (slot === 'primary' ? 'Primary' : 'Secondary') + ' button cleared';
              persistPauseShortcut();
              renderMenu();
            }
          },
          {
            label: 'Cancel Capture',
            action: function() {
              state.captureSlot = null;
              state.captureAwaitingNeutral = false;
              renderMenu();
            }
          }
        ];
      }
      var pLabel = state.pauseShortcut.primary ? state.pauseShortcut.primary.label : 'Unmapped';
      var sLabel = state.pauseShortcut.secondary ? state.pauseShortcut.secondary.label : 'Unmapped';
      return [
        {
          label: 'Primary Button: ' + pLabel,
          action: function() { beginShortcutCapture('primary'); }
        },
        {
          label: 'Secondary Button: ' + sLabel,
          action: function() { beginShortcutCapture('secondary'); }
        },
        {
          label: 'Reset to Default (L3 + R3)',
          action: function() {
            state.pauseShortcut = { primary: DEFAULT_SHORTCUT.primary, secondary: DEFAULT_SHORTCUT.secondary };
            state.notice = 'Pause shortcut reset to L3 + R3';
            persistPauseShortcut();
            renderMenu();
          }
        },
        {
          label: 'Disable Controller Shortcut',
          danger: true,
          action: function() {
            state.pauseShortcut = { primary: null, secondary: null };
            state.notice = 'Controller pause shortcut disabled (use F9)';
            persistPauseShortcut();
            renderMenu();
          }
        },
        { label: 'Back', action: function() { switchView('main'); } }
      ];
    }
    if (state.view === 'states') {
      var sItems = [];
      for (var s = 1; s <= CFG.slotCount; s++) {
        (function(slot) {
          sItems.push({
            label: 'Save State #' + slot,
            action: function() { triggerSlot(true, slot); }
          });
          sItems.push({
            label: 'Load State #' + slot,
            action: function() { triggerSlot(false, slot); }
          });
        })(s);
      }
      sItems.push({ label: 'Back', action: function() { switchView('main'); } });
      return sItems;
    }
    if (state.view === 'disconnect') {
      return [
        { label: 'Cancel', primary: true, action: function() { switchView('main'); } },
        { label: 'Exit Without Save State', danger: true, action: function() { triggerExit(false); } }
      ];
    }
    return [];
  }

  function beginShortcutCapture(slot) {
    state.captureSlot = slot;
    state.captureAwaitingNeutral = true;
    state.selectedIndex = 0;
    renderMenu();
  }

  function switchView(v) {
    state.captureSlot = null;
    state.captureAwaitingNeutral = false;
    state.view = v;
    state.selectedIndex = 0;
    renderMenu();
  }

  function triggerSlot(isSave, slot) {
    state.notice = (isSave ? 'Saving state to slot #' : 'Loading state from slot #') + slot + '…';
    renderMenu();
    apiPost('/__rommulus/api/state', { action: isSave ? 'save' : 'load', slot: slot })
      .then(function(res) {
        state.notice = (res && res.message) || (isSave ? ('Saved state #' + slot) : ('Loaded state #' + slot));
        renderMenu();
      })
      .catch(function() {
        state.notice = 'Save state request failed';
        renderMenu();
      });
  }

  function triggerExit(save) {
    if (state.exiting) return;
    state.exiting = true;
    state.view = 'main';
    state.notice = save ? 'Saving progress and releasing container…' : 'Disconnecting…';
    renderMenu();
    apiPost('/__rommulus/api/exit', { save: !!save }).catch(function() {});
  }

  var rootEl = null;
  var toastEl = null;

  function ensureDom() {
    if (rootEl) return;
    var st = document.createElement('style');
    st.id = 'romm-overlay-styles';
    st.textContent =
      '#rommulus-pause-backdrop{position:fixed;inset:0;z-index:2147483647;display:none;align-items:center;justify-content:center;' +
        'background:rgba(4,12,14,0.82);backdrop-filter:blur(6px);font-family:system-ui,-apple-system,Segoe UI,Roboto,sans-serif;color:#e8f3f4;cursor:default;}' +
      '#rommulus-pause-backdrop.open{display:flex;}' +
      '#rommulus-pause-card{width:460px;max-width:92vw;max-height:86vh;overflow-y:auto;background:#102327;border:1px solid rgba(114,193,204,0.3);' +
        'border-radius:16px;padding:24px;box-shadow:0 24px 64px rgba(0,0,0,0.65);box-sizing:border-box;}' +
      '#rommulus-pause-title{margin:0;font-size:22px;font-weight:700;color:#f1f8f9;}' +
      '#rommulus-pause-sub{margin:4px 0 0 0;font-size:13px;color:#7ccad4;font-weight:500;}' +
      '#rommulus-pause-notice{margin:10px 0 0 0;padding:8px 12px;border-radius:8px;background:rgba(79,158,168,0.16);' +
        'color:#9ee0e8;font-size:13px;display:none;}' +
      '#rommulus-pause-notice.show{display:block;}' +
      '#rommulus-pause-items{display:flex;flex-direction:column;gap:8px;margin-top:18px;}' +
      '.rommulus-btn{width:100%;padding:12px 16px;border-radius:10px;border:2px solid rgba(140,185,192,0.28);background:#0b191c;' +
        'color:#e8f3f4;font-size:15px;font-weight:600;text-align:center;cursor:pointer;outline:none;transition:background .1s,border-color .1s,transform .1s;}' +
      '.rommulus-btn.primary{background:#2d7782;border-color:#4ea5b1;color:#ffffff;}' +
      '.rommulus-btn.danger{border-color:rgba(248,113,113,0.45);color:#fca5a5;}' +
      '.rommulus-btn.focused{border-color:#8be4ef;background:#3a929e;color:#ffffff;transform:scale(1.015);box-shadow:0 0 0 3px rgba(139,228,239,0.28);}' +
      '.rommulus-btn.danger.focused{background:#b91c1c;border-color:#fecaca;color:#ffffff;}' +
      '#rommulus-pause-hint{margin:14px 0 0 0;font-size:12px;color:#8baeb3;text-align:center;}' +
      '#rommulus-toast{position:fixed;bottom:24px;left:50%;transform:translateX(-50%);z-index:2147483646;' +
        'background:rgba(16,35,39,0.92);border:1px solid rgba(114,193,204,0.4);color:#e8f3f4;padding:10px 18px;' +
        'border-radius:999px;font-family:system-ui,-apple-system,Segoe UI,Roboto,sans-serif;font-size:13px;font-weight:600;' +
        'pointer-events:none;opacity:1;transition:opacity 0.6s ease;}' +
      '#rommulus-toast.hide{opacity:0;}';
    (document.head || document.documentElement).appendChild(st);

    rootEl = document.createElement('div');
    rootEl.id = 'rommulus-pause-backdrop';
    rootEl.innerHTML =
      '<div id="rommulus-pause-card">' +
        '<h2 id="rommulus-pause-title"></h2>' +
        '<div id="rommulus-pause-sub"></div>' +
        '<div id="rommulus-pause-notice"></div>' +
        '<div id="rommulus-pause-items"></div>' +
        '<div id="rommulus-pause-hint">D-Pad / Stick: Navigate • A: Select • B / L3+R3: Resume</div>' +
      '</div>';
    rootEl.addEventListener('click', function(ev) {
      if (ev.target === rootEl && !state.exiting) closeMenu();
    });
    document.body.appendChild(rootEl);

    toastEl = document.createElement('div');
    toastEl.id = 'rommulus-toast';
    var initialSummary = shortcutSummary(state.pauseShortcut);
    toastEl.textContent = (initialSummary === 'Disabled')
      ? 'Press F9 for RomMulus Pause Menu'
      : ('Press ' + initialSummary + ' (or F9) for RomMulus Pause Menu');
    document.body.appendChild(toastEl);
    setTimeout(function() { if (toastEl) toastEl.classList.add('hide'); }, 4500);
    setTimeout(function() { if (toastEl && toastEl.parentNode) toastEl.parentNode.removeChild(toastEl); }, 5300);
  }

  function renderMenu() {
    ensureDom();
    if (!state.open) {
      rootEl.classList.remove('open');
      document.body.classList.remove('rommulus-menu-open');
      return;
    }
    rootEl.classList.add('open');
    document.body.classList.add('rommulus-menu-open');

    var titleEl = document.getElementById('rommulus-pause-title');
    var subEl = document.getElementById('rommulus-pause-sub');
    var noticeEl = document.getElementById('rommulus-pause-notice');
    var itemsEl = document.getElementById('rommulus-pause-items');

    var viewTitle = CFG.romTitle;
    if (state.view === 'ports') viewTitle = 'Controller Ports';
    else if (state.view === 'assignPort') viewTitle = 'Assign Port ' + (state.assignPortNumber || 1);
    else if (state.view === 'bitrate') viewTitle = 'Video Bitrate';
    else if (state.view === 'resolution') viewTitle = 'Stream Resolution';
    else if (state.view === 'shortcut') viewTitle = 'Pause Menu Shortcut';
    else if (state.view === 'states') viewTitle = 'Live Save States';
    else if (state.view === 'disconnect') viewTitle = 'Exit Without Saving State?';

    titleEl.textContent = viewTitle;
    var streamSub = CFG.isJoiner
      ? (CFG.hostUsername ? ('Joined ' + CFG.hostUsername + "'s stream (" + CFG.containerLabel + ')') : ('Joined multiplayer stream (' + CFG.containerLabel + ')'))
      : ('Streaming via ' + CFG.containerLabel + (CFG.multiplayer ? ' • Multiplayer' : ''));
    if (state.view === 'ports') {
      var waitingNames = state.participants.filter(function(p) { return p.slots.length === 0; }).map(function(p) { return p.username; });
      subEl.textContent = waitingNames.length > 0
        ? ('Unassigned players: ' + waitingNames.join(', '))
        : 'Select a port (1–4) to assign it to a connected player.';
    } else if (state.view === 'assignPort') {
      subEl.textContent = state.participants.length > 0
        ? ('Choose who controls Player ' + (state.assignPortNumber || 1) + '.')
        : 'Waiting for players to connect to the room…';
    } else if (state.view === 'shortcut') {
      if (state.captureSlot) {
        var slotName = state.captureSlot === 'primary' ? 'Primary' : 'Secondary';
        subEl.textContent = state.captureAwaitingNeutral
          ? ('Release all controller buttons to map ' + slotName + '… (Esc to cancel)')
          : ('Press any controller button or stick direction for ' + slotName + '… (Esc to cancel)');
      } else {
        subEl.textContent = 'Active: ' + shortcutActionDesc(state.pauseShortcut);
      }
    } else {
      subEl.textContent = state.view === 'disconnect'
        ? 'No exit save state will be created. In-game saves written during this session will still sync to RomM.'
        : streamSub;
    }

    var hintEl = document.getElementById('rommulus-pause-hint');
    if (hintEl) {
      var curSummary = shortcutSummary(state.pauseShortcut);
      hintEl.textContent = (curSummary === 'Disabled')
        ? 'D-Pad / Stick: Navigate • A: Select • B / F9: Resume'
        : ('D-Pad / Stick: Navigate • A: Select • B / ' + curSummary + ': Resume');
    }

    if (state.notice) {
      noticeEl.textContent = state.notice;
      noticeEl.classList.add('show');
    } else {
      noticeEl.textContent = '';
      noticeEl.classList.remove('show');
    }

    var items = currentItems();
    if (state.selectedIndex >= items.length) state.selectedIndex = Math.max(0, items.length - 1);
    itemsEl.innerHTML = '';
    items.forEach(function(item, idx) {
      var btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'rommulus-btn' +
        (item.primary ? ' primary' : '') +
        (item.danger ? ' danger' : '') +
        (idx === state.selectedIndex ? ' focused' : '');
      btn.textContent = item.label;
      btn.addEventListener('mouseenter', function() {
        state.selectedIndex = idx;
        renderMenu();
      });
      btn.addEventListener('click', function() {
        item.action();
      });
      itemsEl.appendChild(btn);
      if (idx === state.selectedIndex) {
        try { btn.scrollIntoView({ block: 'nearest' }); } catch (e) {}
      }
    });
  }

  function openMenu() {
    if (state.open) return;
    window.__rommulusPaused = true;
    state.open = true;
    state.view = 'main';
    state.selectedIndex = 0;
    renderMenu();
    syncDisplayModeState();
    try { window.focus(); } catch (e) {}
  }

  function closeMenu() {
    if (!state.open || state.exiting) return;
    state.captureSlot = null;
    state.captureAwaitingNeutral = false;
    state.open = false;
    window.__rommulusPaused = false;
    // Keep Selkies receiving neutral gamepad frames until menu/shortcut buttons are released.
    window.__rommulusWaitRelease = true;
    renderMenu();
  }

  function handleBack() {
    if (!state.open || state.exiting) return;
    if (state.captureSlot) {
      state.captureSlot = null;
      state.captureAwaitingNeutral = false;
      renderMenu();
      return;
    }
    if (state.view === 'assignPort') {
      switchView('ports');
    } else if (state.view !== 'main') {
      switchView('main');
    } else {
      closeMenu();
    }
  }

  // Shared keyboard handler invoked from both top window and child #session-frame iframe.
  function handleKeyEvent(ev) {
    if (ev.key === 'F9' || (ev.key === 'Escape' && ev.shiftKey)) {
      if (state.open) closeMenu(); else openMenu();
      return true;
    }
    if (!state.open) return false;
    var items = currentItems();
    if (ev.key === 'Escape') {
      handleBack();
      return true;
    } else if (ev.key === 'ArrowDown') {
      if (items.length > 0) { state.selectedIndex = (state.selectedIndex + 1) % items.length; renderMenu(); }
      return true;
    } else if (ev.key === 'ArrowUp') {
      if (items.length > 0) { state.selectedIndex = (state.selectedIndex - 1 + items.length) % items.length; renderMenu(); }
      return true;
    } else if (ev.key === 'Enter' || ev.key === ' ') {
      if (items[state.selectedIndex]) items[state.selectedIndex].action();
      return true;
    }
    return true; // swallow all other keys while pause menu is open so game doesn't receive them
  }
  window.__rommulusHandleKey = handleKeyEvent;

  window.addEventListener('keydown', function(ev) {
    if (handleKeyEvent(ev)) {
      ev.preventDefault();
      ev.stopPropagation();
    }
  }, true);

  // ── 4. Physical Gamepad poll loop (reads origGetGamepads directly!) ──
  var prevCombo = false;
  var lastComboAt = 0;
  var prevA = false;
  var prevB = false;
  var prevDir = 0; // -1 up, +1 down
  var nextDirRepeatAt = 0;
  var lastProcessedAt = 0;

  function btnPressed(gp, idx) {
    return !!(gp && gp.buttons && gp.buttons[idx] && (gp.buttons[idx].pressed || gp.buttons[idx].value > 0.5));
  }

  function isShortcutInputPressed(gp, input) {
    if (!gp || !input) return false;
    if (input.kind === 'button') return btnPressed(gp, input.index);
    if (input.kind === 'axis') {
      var val = (gp.axes && gp.axes.length > input.index) ? gp.axes[input.index] : 0;
      return input.polarity > 0 ? val >= 0.55 : val <= -0.55;
    }
    return false;
  }

  function isShortcutPressed(gp, sc) {
    var list = distinctShortcutInputs(sc);
    if (list.length === 0) return false;
    for (var i = 0; i < list.length; i++) {
      if (!isShortcutInputPressed(gp, list[i])) return false;
    }
    return true;
  }

  function areAllGamepadsNeutral(pads) {
    for (var i = 0; i < pads.length; i++) {
      var gp = pads[i];
      if (!gp || !gp.connected) continue;
      for (var b = 0; b < Math.min(16, gp.buttons ? gp.buttons.length : 0); b++) {
        if (btnPressed(gp, b)) return false;
      }
      for (var a = 0; a < Math.min(4, gp.axes ? gp.axes.length : 0); a++) {
        if (Math.abs(gp.axes[a]) > 0.35) return false;
      }
    }
    return true;
  }

  function findFirstCapturedInput(pads) {
    for (var i = 0; i < pads.length; i++) {
      var gp = pads[i];
      if (!gp || !gp.connected) continue;
      for (var b = 0; b < Math.min(16, gp.buttons ? gp.buttons.length : 0); b++) {
        if (btnPressed(gp, b)) {
          return { kind: 'button', index: b, label: W3C_BUTTON_LABELS[b] || ('Button ' + b) };
        }
      }
      for (var a = 0; a < Math.min(4, gp.axes ? gp.axes.length : 0); a++) {
        var val = gp.axes[a];
        if (Math.abs(val) >= 0.65) {
          var pol = val > 0 ? 1 : -1;
          var pair = W3C_AXIS_LABELS[a];
          var lbl = pair ? pair[pol > 0 ? 1 : 0] : ('Axis ' + a + (pol > 0 ? '+' : '-'));
          return { kind: 'axis', index: a, polarity: pol, label: lbl };
        }
      }
    }
    return null;
  }

  function processGamepads(pads) {
    var now = performance.now();
    if (now - lastProcessedAt < 8) return; // deduplicate rapid rAF + iframe calls within same frame
    lastProcessedAt = now;

    // Live shortcut button capture takes precedence over pause toggle & menu navigation.
    if (state.open && state.captureSlot && !state.exiting) {
      if (state.captureAwaitingNeutral) {
        if (areAllGamepadsNeutral(pads)) {
          state.captureAwaitingNeutral = false;
          renderMenu();
        }
      } else {
        var captured = findFirstCapturedInput(pads);
        if (captured) {
          var slot = state.captureSlot;
          state.captureSlot = null;
          state.captureAwaitingNeutral = false;
          state.pauseShortcut[slot] = captured;
          state.notice = (slot === 'primary' ? 'Primary' : 'Secondary') + ' button set to ' + captured.label;
          // Prevent the captured input from immediately acting as A/B/shortcut on the next frame.
          prevA = true;
          prevB = true;
          prevCombo = true;
          lastComboAt = now;
          persistPauseShortcut();
          renderMenu();
        }
      }
      return;
    }

    var anyCombo = false;
    var anyA = false;
    var anyB = false;
    var dir = 0;

    for (var i = 0; i < pads.length; i++) {
      var gp = pads[i];
      if (!gp || !gp.connected) continue;
      if (isShortcutPressed(gp, state.pauseShortcut)) anyCombo = true;
      if (btnPressed(gp, 0)) anyA = true;
      if (btnPressed(gp, 1)) anyB = true;
      var up = btnPressed(gp, 12) || (gp.axes && gp.axes.length > 1 && gp.axes[1] < -0.55);
      var down = btnPressed(gp, 13) || (gp.axes && gp.axes.length > 1 && gp.axes[1] > 0.55);
      if (up) dir = -1;
      else if (down) dir = 1;
    }

    if (window.__rommulusWaitRelease && !anyCombo && !anyA && !anyB) {
      window.__rommulusWaitRelease = false;
    }

    // Configured pause shortcut rising edge toggles pause menu (400ms cooldown)
    if (anyCombo && !prevCombo && (now - lastComboAt >= 400)) {
      lastComboAt = now;
      if (state.open) closeMenu(); else openMenu();
    }
    prevCombo = anyCombo;

    if (state.open && !state.exiting) {
      var items = currentItems();
      if (dir !== 0 && items.length > 0) {
        if (dir !== prevDir) {
          state.selectedIndex = (state.selectedIndex + dir + items.length) % items.length;
          nextDirRepeatAt = now + 320;
          renderMenu();
        } else if (now >= nextDirRepeatAt) {
          state.selectedIndex = (state.selectedIndex + dir + items.length) % items.length;
          nextDirRepeatAt = now + 110;
          renderMenu();
        }
      }
      prevDir = dir;

      if (anyA && !prevA && items[state.selectedIndex]) {
        items[state.selectedIndex].action();
      }
      if (anyB && !prevB) {
        handleBack();
      }
    } else {
      prevDir = 0;
    }

    prevA = anyA;
    prevB = anyB;
  }
  window.__rommulusFeedGamepads = processGamepads;

  function pollGamepads() {
    processGamepads(origGetGamepads());
    requestAnimationFrame(pollGamepads);
  }

  function initTop() {
    ensureDom();
    requestAnimationFrame(pollGamepads);
    if (CFG.initialBitrateKbps != null) {
      setTimeout(function() { applyBitrate(CFG.initialBitrateKbps); }, 1800);
    }
  }

  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', initTop, { once: true });
  } else {
    initTop();
  }
})();
        """.trimIndent()
    }
}
