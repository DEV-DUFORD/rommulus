package com.romm.androidtv.streaming

import android.os.Build

/**
 * Guards Chromium WebView's Gamepad Haptics API (`GamepadHapticActuator`) during remote
 * container streaming to work around an Android 14 (`API 34`) AOSP `system_server` crash
 * (`InputReader` -> `QueuedInputListener::flush()` throwing `std::bad_variant_access`)
 * triggered when rumble-heavy emulators (e.g. PCSX2, Dolphin) flood Android's
 * `VibratorInputMapper` through WebView.
 *
 * Behavior:
 *  - Defaults to **disabled** on Android 14 (`API 34`) and **enabled** on other Android versions.
 *  - When disabled, `playEffect`, `reset`, and `pulse` resolve immediately as no-ops so
 *    zero vibrator binder calls reach `InputManagerService`.
 *  - When enabled, rapid calls are rate-limited (`DEFAULT_MIN_INTERVAL_MS = 80ms`, ~12.5 Hz)
 *    and duplicate back-to-back intensities are dropped, preventing 60+ Hz haptic floods
 *    while still delivering tactile rumble and promptly stopping motors on zero magnitude.
 *  - Supports live mid-session toggling from the pause menu via same-origin `postMessage`.
 */
internal object StreamRumbleSafeguard {

    const val ANDROID_14_API_LEVEL = Build.VERSION_CODES.UPSIDE_DOWN_CAKE // 34
    const val DEFAULT_MIN_INTERVAL_MS = 80

    fun defaultEnabledForSdk(sdkInt: Int = Build.VERSION.SDK_INT): Boolean =
        sdkInt != ANDROID_14_API_LEVEL

    /**
     * Document-start script injected into the top Webstation frame and all child iframes
     * (including `#session-frame` where Selkies runs) before any page JavaScript executes.
     */
    fun buildDocumentStartScript(
        initialEnabled: Boolean,
        minIntervalMs: Int = DEFAULT_MIN_INTERVAL_MS,
    ): String {
        val safeInterval = minIntervalMs.coerceAtLeast(0)
        return """
            (function() {
                if (window.__rommRumbleSafeguardInstalled) return;
                window.__rommRumbleSafeguardInstalled = true;

                var cfg = window.__rommRumbleCfg = {
                    enabled: $initialEnabled,
                    minIntervalMs: $safeInterval
                };
                var lastSentAt = 0;
                var lastStrong = -1;
                var lastWeak = -1;
                var lastActive = false;

                var proto = (typeof GamepadHapticActuator !== 'undefined' && GamepadHapticActuator.prototype)
                    ? GamepadHapticActuator.prototype
                    : null;
                var origPlayEffect = proto && typeof proto.playEffect === 'function' ? proto.playEffect : null;
                var origReset = proto && typeof proto.reset === 'function' ? proto.reset : null;
                var origPulse = proto && typeof proto.pulse === 'function' ? proto.pulse : null;

                function stopActiveGamepadsOnce() {
                    if (!lastActive || !origReset || !navigator.getGamepads) return;
                    lastActive = false;
                    lastStrong = 0;
                    lastWeak = 0;
                    try {
                        var pads = navigator.getGamepads();
                        for (var i = 0; i < pads.length; i++) {
                            var act = pads[i] && pads[i].vibrationActuator;
                            if (act) {
                                try {
                                    var p = origReset.call(act);
                                    if (p && typeof p.catch === 'function') p.catch(function() {});
                                } catch (e) {}
                            }
                        }
                    } catch (e) {}
                }

                if (origPlayEffect) {
                    proto.playEffect = function(type, params) {
                        if (!cfg.enabled) {
                            return Promise.resolve('complete');
                        }
                        var strong = (params && typeof params.strongMagnitude === 'number') ? params.strongMagnitude : 0;
                        var weak = (params && typeof params.weakMagnitude === 'number') ? params.weakMagnitude : 0;
                        var duration = (params && typeof params.duration === 'number') ? params.duration : 0;
                        var isStop = !(strong > 0 || weak > 0) || duration <= 0;
                        var now = (typeof performance !== 'undefined' && performance.now) ? performance.now() : Date.now();

                        if (isStop) {
                            if (!lastActive) return Promise.resolve('complete');
                            lastActive = false;
                            lastStrong = 0;
                            lastWeak = 0;
                            lastSentAt = now;
                            return origPlayEffect.call(this, type, params);
                        }

                        var unchanged = Math.abs(strong - lastStrong) < 0.05 && Math.abs(weak - lastWeak) < 0.05;
                        if (now - lastSentAt < cfg.minIntervalMs && (unchanged || lastActive)) {
                            return Promise.resolve('complete');
                        }
                        lastActive = true;
                        lastStrong = strong;
                        lastWeak = weak;
                        lastSentAt = now;
                        return origPlayEffect.call(this, type, params);
                    };
                }

                if (origReset) {
                    proto.reset = function() {
                        if (!cfg.enabled) {
                            return Promise.resolve('complete');
                        }
                        if (!lastActive) {
                            return Promise.resolve('complete');
                        }
                        lastActive = false;
                        lastStrong = 0;
                        lastWeak = 0;
                        lastSentAt = (typeof performance !== 'undefined' && performance.now) ? performance.now() : Date.now();
                        return origReset.call(this);
                    };
                }

                if (origPulse) {
                    proto.pulse = function(value, duration) {
                        if (!cfg.enabled) {
                            return Promise.resolve(true);
                        }
                        var mag = (typeof value === 'number') ? value : 0;
                        var dur = (typeof duration === 'number') ? duration : 0;
                        var isStop = !(mag > 0) || dur <= 0;
                        var now = (typeof performance !== 'undefined' && performance.now) ? performance.now() : Date.now();
                        if (isStop) {
                            if (!lastActive) return Promise.resolve(true);
                            lastActive = false;
                            lastStrong = 0;
                            lastWeak = 0;
                            lastSentAt = now;
                            return origPulse.call(this, value, duration);
                        }
                        if (now - lastSentAt < cfg.minIntervalMs && lastActive) {
                            return Promise.resolve(true);
                        }
                        lastActive = true;
                        lastStrong = mag;
                        lastWeak = mag;
                        lastSentAt = now;
                        return origPulse.call(this, value, duration);
                    };
                }

                window.addEventListener('message', function(ev) {
                    try {
                        if (ev.origin && ev.origin !== window.location.origin) return;
                        var data = ev.data;
                        if (!data || data.type !== '__rommSetRumbleConfig') return;
                        var nextEnabled = !!data.enabled;
                        if (typeof data.minIntervalMs === 'number' && data.minIntervalMs >= 0) {
                            cfg.minIntervalMs = data.minIntervalMs;
                        }
                        if (cfg.enabled && !nextEnabled) {
                            stopActiveGamepadsOnce();
                        }
                        cfg.enabled = nextEnabled;
                    } catch (e) {}
                });
            })();
        """.trimIndent()
    }

    /**
     * Evaluates a live rumble config update in the outer WebView window and every same-origin
     * child iframe (including Selkies's `#session-frame`).
     */
    fun buildUpdateConfigScript(
        enabled: Boolean,
        minIntervalMs: Int = DEFAULT_MIN_INTERVAL_MS,
    ): String {
        val safeInterval = minIntervalMs.coerceAtLeast(0)
        return """
            (function() {
                var msg = { type: '__rommSetRumbleConfig', enabled: $enabled, minIntervalMs: $safeInterval };
                try { window.postMessage(msg, window.location.origin); } catch (e) {}
                var frames = document.querySelectorAll('iframe');
                for (var i = 0; i < frames.length; i++) {
                    try {
                        if (frames[i].contentWindow) {
                            frames[i].contentWindow.postMessage(msg, window.location.origin);
                        }
                    } catch (e) {}
                }
            })();
        """.trimIndent()
    }
}
