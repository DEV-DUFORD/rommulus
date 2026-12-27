import Foundation

/// Document-start JavaScript that attaches an adaptive `RTCRtpScriptTransform` video frame pacer
/// to WebRTC `RTCRtpReceiver`s inside `WKWebView` on iOS/iPadOS.
///
/// Older single-radio iPads (e.g. A12X iPad Pro) experience periodic ~110–125 ms Wi-Fi blackouts
/// every 524.288 ms (512 TU) when Apple AWDL (`awdl0`) hops off-channel on non-Ch149 Wi-Fi networks.
/// WebRTC's Opus audio jitter buffer absorbs these bursts automatically (~105 ms), but WebKit's
/// `WKWebView` pins video's jitter buffer near ~3 ms without exposing `jitterBufferTarget` or
/// `playoutDelayHint`, causing rhythmic video freezes.
///
/// In `.auto` mode this transform is a zero-latency pass-through on smooth devices/networks and only
/// engages RTP-timestamp pacing when periodic arrival bursts (>55 ms) are detected.
public enum StreamPacingScript {

    public static func buildWebRTCPacer(
        allowedOrigin: String,
        initialMode: StreamPacingMode = .auto
    ) -> String {
        let escapedOrigin = allowedOrigin
            .replacingOccurrences(of: "\\", with: "\\\\")
            .replacingOccurrences(of: "'", with: "\\'")
            .replacingOccurrences(of: "\n", with: "\\n")
            .replacingOccurrences(of: "\r", with: "\\r")

        let initialWorkerMode = initialMode.workerMode
        let initialFixedMs = initialMode.fixedTargetMs

        return """
        (function() {
          if (window.__rommStreamPacerInstalled) return;
          window.__rommStreamPacerInstalled = true;

          var ALLOWED_ORIGIN = '\(escapedOrigin)';
          if (ALLOWED_ORIGIN && document.location && document.location.origin !== ALLOWED_ORIGIN) {
            return;
          }

          var _pacerState = {
            mode: '\(initialWorkerMode)',
            targetMs: \(initialFixedMs)
          };
          var _workers = [];

          function broadcastToWorkers() {
            for (var i = 0; i < _workers.length; i++) {
              try {
                _workers[i].postMessage({
                  type: 'config',
                  mode: _pacerState.mode,
                  targetMs: _pacerState.targetMs
                });
              } catch (e) {}
            }
          }

          function applyPacingConfig(mode, targetMs) {
            if (mode === 'auto' || mode === 'off' || mode === 'fixed') {
              _pacerState.mode = mode;
            }
            if (typeof targetMs === 'number' && isFinite(targetMs) && targetMs >= 0) {
              _pacerState.targetMs = targetMs;
            }
            broadcastToWorkers();
          }

          window.addEventListener('message', function(ev) {
            var d = ev && ev.data;
            if (d && d.type === 'romm-set-pacing') {
              applyPacingConfig(d.mode, d.targetMs);
            }
          });

          window.__rommSetStreamPacing = function(mode, targetMs) {
            applyPacingConfig(mode, targetMs);
            try {
              var frames = document.querySelectorAll('iframe');
              for (var i = 0; i < frames.length; i++) {
                try {
                  frames[i].contentWindow.postMessage({
                    type: 'romm-set-pacing',
                    mode: mode,
                    targetMs: targetMs
                  }, '*');
                } catch (e) {}
              }
            } catch (e) {}
          };

          window.addEventListener('pagehide', function() {
            for (var i = 0; i < _workers.length; i++) {
              try { _workers[i].terminate(); } catch (e) {}
            }
            _workers = [];
          });

          if (typeof window.RTCPeerConnection !== 'function' ||
              typeof window.RTCRtpScriptTransform !== 'function' ||
              typeof window.Worker !== 'function' ||
              typeof window.Blob !== 'function') {
            return;
          }

          var workerSource = [
            'var mode = "auto";',
            'var fixedTargetMs = 140;',
            'var targetMs = 0;',
            'var queue = [];',
            'var timer = null;',
            'var writer = null;',
            'var prevRtp = null;',
            'var unwrappedMs = 0;',
            'var baseOffset = null;',
            'var offsetWindow = [];',
            'var prevArr = 0;',
            'var gapHistory = [];',
            'function flushAllImmediate() {',
            '  if (timer) { clearTimeout(timer); timer = null; }',
            '  if (!writer) return;',
            '  while (queue.length > 0) {',
            '    var item = queue.shift();',
            '    try { writer.write(item.frame); } catch (e) {}',
            '  }',
            '}',
            'self.onmessage = function(ev) {',
            '  var d = ev && ev.data;',
            '  if (!d || d.type !== "config") return;',
            '  if (d.mode === "auto" || d.mode === "off" || d.mode === "fixed") mode = d.mode;',
            '  if (typeof d.targetMs === "number" && isFinite(d.targetMs) && d.targetMs >= 0) fixedTargetMs = d.targetMs;',
            '  if (mode === "off") {',
            '    targetMs = 0;',
            '    flushAllImmediate();',
            '  } else if (mode === "fixed") {',
            '    targetMs = fixedTargetMs;',
            '  }',
            '};',
            'function flushDue() {',
            '  timer = null;',
            '  if (!writer) return;',
            '  var now = performance.now();',
            '  while (queue.length > 0) {',
            '    if (queue.length > 24 || queue[0].releaseAt <= now + 2.5) {',
            '      var item = queue.shift();',
            '      try { writer.write(item.frame); } catch (e) {}',
            '    } else {',
            '      var wait = Math.max(1, Math.min(16, Math.floor(queue[0].releaseAt - now - 1.5)));',
            '      timer = setTimeout(flushDue, wait);',
            '      return;',
            '    }',
            '  }',
            '}',
            'self.onrtctransform = function(event) {',
            '  var transformer = event.transformer;',
            '  if (transformer.options) {',
            '    if (transformer.options.mode) mode = transformer.options.mode;',
            '    if (typeof transformer.options.targetMs === "number") fixedTargetMs = transformer.options.targetMs;',
            '  }',
            '  targetMs = (mode === "fixed") ? fixedTargetMs : 0;',
            '  var reader = transformer.readable.getReader();',
            '  writer = transformer.writable.getWriter();',
            '  function pump() {',
            '    reader.read().then(function(res) {',
            '      if (res.done) return;',
            '      var frame = res.value;',
            '      var now = performance.now();',
            '      var rtp = frame.timestamp >>> 0;',
            '      if (prevRtp === null) {',
            '        prevRtp = rtp;',
            '        unwrappedMs = 0;',
            '      } else {',
            '        var deltaTicks = (rtp - prevRtp) | 0;',
            '        prevRtp = rtp;',
            '        if (deltaTicks >= 0 && deltaTicks < 90000 * 5) {',
            '          unwrappedMs += deltaTicks / 90.0;',
            '        } else {',
            '          baseOffset = null;',
            '          offsetWindow = [];',
            '          unwrappedMs = 0;',
            '        }',
            '      }',
            '      var curOffset = now - unwrappedMs;',
            '      if (baseOffset === null || Math.abs(curOffset - baseOffset) > 1000) {',
            '        baseOffset = curOffset;',
            '        offsetWindow = [{ t: now, o: curOffset }];',
            '      } else {',
            '        offsetWindow.push({ t: now, o: curOffset });',
            '        while (offsetWindow.length > 0 && (now - offsetWindow[0].t) > 6000) offsetWindow.shift();',
            '        var minO = curOffset;',
            '        for (var i = 0; i < offsetWindow.length; i++) {',
            '          if (offsetWindow[i].o < minO) minO = offsetWindow[i].o;',
            '        }',
            '        if (minO < baseOffset) {',
            '          baseOffset = baseOffset * 0.5 + minO * 0.5;',
            '        } else if (minO > baseOffset) {',
            '          baseOffset = Math.min(minO, baseOffset + 0.25);',
            '        }',
            '      }',
            '      if (prevArr > 0) {',
            '        var arrGap = now - prevArr;',
            '        if (arrGap > 55 && arrGap < 800) {',
            '          gapHistory.push({ t: now, gap: arrGap });',
            '        }',
            '        while (gapHistory.length > 0 && (now - gapHistory[0].t) > 10000) gapHistory.shift();',
            '        if (mode === "auto") {',
            '          if (gapHistory.length >= 3) {',
            '            var maxG = 0;',
            '            for (var g = 0; g < gapHistory.length; g++) {',
            '              if (gapHistory[g].gap > maxG) maxG = gapHistory[g].gap;',
            '            }',
            '            var desired = Math.min(180, Math.max(100, maxG + 20));',
            '            if (desired > targetMs) targetMs = desired;',
            '            else targetMs = targetMs * 0.995 + desired * 0.005;',
            '          } else if (gapHistory.length === 0 && targetMs > 0) {',
            '            targetMs = Math.max(0, targetMs - 0.15);',
            '          }',
            '        }',
            '      }',
            '      prevArr = now;',
            '      var effectiveTarget = (mode === "off") ? 0 : targetMs;',
            '      if (effectiveTarget <= 1 && queue.length === 0) {',
            '        try { writer.write(frame); } catch (e) {}',
            '      } else {',
            '        var releaseAt = baseOffset + unwrappedMs + effectiveTarget;',
            '        if (releaseAt > now + 260) releaseAt = now + 260;',
            '        queue.push({ frame: frame, releaseAt: releaseAt });',
            '        if (!timer) flushDue();',
            '      }',
            '      pump();',
            '    }).catch(function() {});',
            '  }',
            '  pump();',
            '};'
          ].join('\\n');

          var OrigPC = window.RTCPeerConnection;
          function PacedRTCPeerConnection(cfg, constraints) {
            var pc = arguments.length > 1 ? new OrigPC(cfg, constraints) : new OrigPC(cfg);
            var pcWorkers = [];
            pc.addEventListener('track', function(ev) {
              try {
                if (!ev || !ev.track || ev.track.kind !== 'video' || !ev.receiver) return;
                if (ev.receiver.transform) return;
                var blob = new Blob([workerSource], { type: 'application/javascript' });
                var blobUrl = URL.createObjectURL(blob);
                var worker = new Worker(blobUrl);
                try { URL.revokeObjectURL(blobUrl); } catch (e) {}
                ev.receiver.transform = new RTCRtpScriptTransform(worker, {
                  mode: _pacerState.mode,
                  targetMs: _pacerState.targetMs
                });
                _workers.push(worker);
                pcWorkers.push(worker);
              } catch (e) {}
            });
            pc.addEventListener('connectionstatechange', function() {
              if (pc.connectionState === 'closed' || pc.connectionState === 'failed') {
                for (var i = 0; i < pcWorkers.length; i++) {
                  var w = pcWorkers[i];
                  try { w.terminate(); } catch (e) {}
                  var idx = _workers.indexOf(w);
                  if (idx !== -1) _workers.splice(idx, 1);
                }
                pcWorkers = [];
              }
            });
            return pc;
          }
          PacedRTCPeerConnection.prototype = OrigPC.prototype;
          if (typeof OrigPC.generateCertificate === 'function') {
            PacedRTCPeerConnection.generateCertificate = OrigPC.generateCertificate.bind(OrigPC);
          }
          window.RTCPeerConnection = PacedRTCPeerConnection;
        })();
        """
    }

    public static func setPacingModeJS(_ mode: StreamPacingMode) -> String {
        "window.__rommSetStreamPacing && window.__rommSetStreamPacing('\(mode.workerMode)', \(mode.fixedTargetMs));"
    }
}
