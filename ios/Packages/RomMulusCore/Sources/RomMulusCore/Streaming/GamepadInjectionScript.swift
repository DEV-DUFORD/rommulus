import Foundation

/// Document-start JavaScript that intercepts `navigator.getGamepads()` inside `WKWebView`
/// for RomM Remote Container Streaming, matching Android `GamepadInjectionScript.kt` and
/// `StreamingActivity.kt` (`HIDE_SELKIES_UI_JS`).
public enum GamepadInjectionScript {

    public static func buildGamepadOverride(allowedOrigin: String) -> String {
        let escaped = allowedOrigin
            .replacingOccurrences(of: "\\", with: "\\\\")
            .replacingOccurrences(of: "'", with: "\\'")
            .replacingOccurrences(of: "\n", with: "\\n")
            .replacingOccurrences(of: "\r", with: "\\r")

        return """
        (function() {
          if (window.__rommGamepadOverride) return;
          window.__rommGamepadOverride = true;

          var ALLOWED_ORIGIN = '\(escaped)';
          if (ALLOWED_ORIGIN && document.location && document.location.origin !== ALLOWED_ORIGIN) {
            return;
          }

          // Lock devicePixelRatio to 1 so Selkies negotiates 96 DPI (never 192/288 DPI on
          // Retina iPad/iPhone, which causes Linux Qt/SDL emulators to render 2x zoomed into
          // the top-left corner of the stream).
          try {
            Object.defineProperty(window, 'devicePixelRatio', {
              get: function() { return 1; },
              configurable: true
            });
          } catch (e) {}

          var _virtualSlots = [null, null, null, null];
          var NUM_BUTTONS = 16;
          var NUM_AXES = 4;

          function createVirtualGamepad(index, id, connected, buttons, axes, timestamp) {
            var btns = [];
            for (var i = 0; i < NUM_BUTTONS; i++) {
              var b = buttons[i];
              if (typeof b === 'number') {
                btns.push({ pressed: b > 0.5, touched: b > 0.5, value: b });
              } else if (b && typeof b.pressed !== 'undefined') {
                btns.push(b);
              } else {
                btns.push({ pressed: false, touched: false, value: 0 });
              }
            }
            var ax = [];
            for (var j = 0; j < NUM_AXES; j++) {
              ax.push(typeof axes[j] === 'number' ? axes[j] : 0);
            }
            return {
              id: id,
              index: index,
              connected: connected,
              mapping: 'standard',
              timestamp: timestamp || performance.now(),
              buttons: btns,
              axes: ax
            };
          }

          function emitGamepadEvent(type, gp) {
            try {
              var ev = new Event(type);
              Object.defineProperty(ev, 'gamepad', { value: gp, enumerable: true });
              window.dispatchEvent(ev);
            } catch (e) {}
          }

          try {
            Object.defineProperty(navigator, 'getGamepads', {
              value: function() {
                return [_virtualSlots[0], _virtualSlots[1], _virtualSlots[2], _virtualSlots[3]];
              },
              configurable: true,
              enumerable: true,
              writable: true
            });
          } catch (e) {
            navigator.getGamepads = function() {
              return [_virtualSlots[0], _virtualSlots[1], _virtualSlots[2], _virtualSlots[3]];
            };
          }

          function applyGamepadPayload(jsonData) {
            var data;
            try { data = JSON.parse(jsonData); } catch (e) { return false; }
            if (!Array.isArray(data) || data.length !== 4) return false;
            var now = performance.now();
            for (var i = 0; i < 4; i++) {
              var slot = data[i];
              var wasConnected = _virtualSlots[i] !== null;
              if (!slot || slot.connected !== true) {
                var last = _virtualSlots[i];
                if (wasConnected && last) {
                  emitGamepadEvent('gamepaddisconnected', createVirtualGamepad(i, last.id, false, [], [], now));
                }
                _virtualSlots[i] = null;
              } else {
                var last = _virtualSlots[i];
                var gp = createVirtualGamepad(
                  i,
                  slot.id || ('RomM Virtual Gamepad ' + (i + 1)),
                  true,
                  Array.isArray(slot.buttons) ? slot.buttons : [],
                  Array.isArray(slot.axes) ? slot.axes : [],
                  now
                );
                if (wasConnected && last && last.id !== gp.id) {
                  emitGamepadEvent('gamepaddisconnected', createVirtualGamepad(i, last.id, false, [], [], now));
                  wasConnected = false;
                }
                _virtualSlots[i] = gp;
                if (!wasConnected) {
                  emitGamepadEvent('gamepadconnected', gp);
                }
              }
            }
            return true;
          }

          window.addEventListener('message', function(ev) {
            var d = ev && ev.data;
            if (d && d.__rommGamepadRelay === true && typeof d.payload === 'string') {
              applyGamepadPayload(d.payload);
            }
          });

          var _cachedFrames = null;
          var _cachedFramesAt = 0;

          window.__rommUpdateGamepads = function(jsonData) {
            var ok = applyGamepadPayload(jsonData);
            // Selkies runs inside Webstation's child <iframe id="session-frame">, so relay
            // every update into all child iframes (direct call + postMessage fallback).
            // Cache iframe lookup briefly to avoid repeated DOM queries at 60Hz.
            try {
              var now = performance.now();
              if (!_cachedFrames || (now - _cachedFramesAt) > 1000 || (_cachedFrames.length > 0 && !_cachedFrames[0].isConnected)) {
                _cachedFrames = document.querySelectorAll('iframe');
                _cachedFramesAt = now;
              }
              for (var i = 0; i < _cachedFrames.length; i++) {
                var cw = _cachedFrames[i].contentWindow;
                if (!cw) continue;
                try {
                  if (typeof cw.__rommUpdateGamepads === 'function') {
                    cw.__rommUpdateGamepads(jsonData);
                  } else {
                    cw.postMessage({ __rommGamepadRelay: true, payload: jsonData }, '*');
                  }
                } catch (e) {
                  try { cw.postMessage({ __rommGamepadRelay: true, payload: jsonData }, '*'); } catch (e2) {}
                }
              }
            } catch (e) {}
            return ok;
          };
        })();
        """
    }

    /// Hides Webstation / Selkies web chrome and locks the stream `<video>`/`<canvas>`
    /// to aspect-fit (`object-fit: contain`) within `100vw × 100vh` so Retina iPad/iPhone
    /// `WKWebView`s never overflow or zoom into the top-left corner.
    public static let hideSelkiesUIJS: String = """
    (function() {
      var outerCss = '#video-grid,#chat-dock,#chat-peek,#video-toggle-handle,#touch-opacity-popover{display:none!important;visibility:hidden!important;pointer-events:none!important;}' +
        'html,body{margin:0!important;padding:0!important;width:100vw!important;height:100vh!important;overflow:hidden!important;background:#000!important;}' +
        '#content,#session-frame{position:fixed!important;width:100vw!important;height:100vh!important;inset:0!important;border:0!important;}';
      var innerCss = '#dashboard-root{display:none!important;visibility:hidden!important;pointer-events:none!important;}' +
        'html,body{margin:0!important;padding:0!important;width:100vw!important;height:100vh!important;overflow:hidden!important;background:#000!important;cursor:none!important;}' +
        'video,#stream,#videoCanvas,#app canvas,#root canvas{position:fixed!important;inset:0!important;width:100vw!important;height:100vh!important;max-width:100vw!important;max-height:100vh!important;object-fit:contain!important;transform:none!important;margin:auto!important;cursor:none!important;}' +
        'body>canvas[style*="999999"]{display:none!important;visibility:hidden!important;}';
      function inject(doc, id, css) {
        try {
          if (!doc) return;
          var existing = doc.getElementById(id);
          if (existing) {
            if (existing.textContent !== css) existing.textContent = css;
            return;
          }
          var st = doc.createElement('style');
          st.id = id;
          st.textContent = css;
          (doc.head || doc.documentElement).appendChild(st);
        } catch (e) {}
      }
      inject(document, 'romm-hide-webstation-ui', outerCss);
      inject(document, 'romm-hide-selkies-ui', innerCss);
      function hideInFrames() {
        var frames = document.querySelectorAll('iframe');
        for (var i = 0; i < frames.length; i++) {
          (function(f) {
            try { inject(f.contentDocument, 'romm-hide-selkies-ui', innerCss); } catch (e) {}
            try {
              f.addEventListener('load', function() {
                try { inject(f.contentDocument, 'romm-hide-selkies-ui', innerCss); } catch (e) {}
              });
            } catch (e) {}
          })(frames[i]);
        }
      }
      hideInFrames();
    })();
    """

    /// Serializes up to 4 virtual gamepad snapshots into the JSON payload expected by `window.__rommUpdateGamepads(...)`.
    /// Quantizes analog axes/triggers to 3 decimal places with a tiny center deadzone so resting
    /// stick micro-jitter produces identical payloads and avoids unnecessary WKWebView XPC calls.
    public static func serializeSnapshots(_ snapshots: [GamepadPortSnapshot?]) -> String {
        var array: [Any] = []
        for i in 0..<4 {
            if i < snapshots.count, let snap = snapshots[i], snap.connected {
                let qButtons = snap.buttons.map { v -> Double in
                    v < 0.005 ? 0.0 : (v * 1000.0).rounded() / 1000.0
                }
                let qAxes = snap.axes.map { v -> Double in
                    abs(v) < 0.015 ? 0.0 : (v * 1000.0).rounded() / 1000.0
                }
                array.append([
                    "connected": true,
                    "id": snap.id,
                    "buttons": qButtons,
                    "axes": qAxes,
                ])
            } else {
                array.append(NSNull())
            }
        }
        guard let data = try? JSONSerialization.data(withJSONObject: array),
              let str = String(data: data, encoding: .utf8) else {
            return "[null,null,null,null]"
        }
        return str
    }

    /// Generates JS to adjust Selkies bitrate (`kbps`, or `nil` for auto) or resolution inside the room page.
    public static func setStreamBitrateJS(kbps: Int?) -> String {
        let val = kbps.map(String.init) ?? "null"
        return """
        (function() {
          try {
            var payload = { type: 'romm-set-bitrate', bitrateKbps: \(val) };
            window.postMessage(payload, '*');
            var frames = document.querySelectorAll('iframe');
            for (var i = 0; i < frames.length; i++) {
              try { frames[i].contentWindow.postMessage(payload, '*'); } catch (e) {}
            }
          } catch (e) {}
        })();
        """
    }

    public static func setStreamResolutionJS(width: Int?, height: Int?) -> String {
        if let w = width, let h = height {
            return """
            (function() {
              try {
                var payload = { type: 'setManualResolution', width: \(w), height: \(h) };
                window.postMessage(payload, window.location.origin);
                var frames = document.querySelectorAll('iframe');
                for (var i = 0; i < frames.length; i++) {
                  try { frames[i].contentWindow.postMessage(payload, window.location.origin); } catch (e) {}
                }
              } catch (e) {}
            })();
            """
        } else {
            return """
            (function() {
              try {
                var payload = { type: 'resetResolutionToWindow' };
                window.postMessage(payload, window.location.origin);
                var frames = document.querySelectorAll('iframe');
                for (var i = 0; i < frames.length; i++) {
                  try { frames[i].contentWindow.postMessage(payload, window.location.origin); } catch (e) {}
                }
              } catch (e) {}
            })();
            """
        }
    }
}
