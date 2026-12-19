package com.romm.androidtv.library.ui

import com.romm.androidtv.R
import androidx.compose.ui.res.stringResource
import android.annotation.SuppressLint
import android.content.Intent
import android.graphics.Color as AndroidColor
import android.net.Uri
import android.util.Log
import android.view.View
import android.view.ViewGroup
import android.webkit.ConsoleMessage
import android.webkit.WebChromeClient
import android.webkit.WebSettings
import android.webkit.WebView
import android.webkit.WebViewClient
import android.widget.VideoView
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.focusable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.input.key.KeyEventType
import androidx.compose.ui.input.key.key
import androidx.compose.ui.input.key.onPreviewKeyEvent
import androidx.compose.ui.input.key.type
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.viewinterop.AndroidView
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import kotlinx.coroutines.delay

private const val HUD_AUTO_HIDE_MS = 3_500L

/**
 * Full-screen, centered gameplay video preview overlay for RomM videos (issue #12).
 *
 * The video fills and centers cleanly on the viewport with no permanent header bar and
 * no scrolling on D-pad Down. A translucent top HUD auto-hides after a few seconds and
 * can be revealed on demand (D-pad Up / Menu / tap) for Pause/Resume, Open in YouTube,
 * and Close; Back always dismisses immediately.
 */
@SuppressLint("SetJavaScriptEnabled")
@Composable
fun GameplayVideoPreviewDialog(
    title: String,
    videoUrl: String?,
    youtubeVideoId: String?,
    bearerToken: String? = null,
    serverOrigin: String? = null,
    onDismiss: () -> Unit,
) {
    val context = LocalContext.current
    val closeFocusRequester = remember { FocusRequester() }
    val rootFocusRequester = remember { FocusRequester() }
    var videoViewRef by remember { mutableStateOf<VideoView?>(null) }
    var webViewRef by remember { mutableStateOf<WebView?>(null) }
    var isPaused by remember { mutableStateOf(false) }
    var hudVisible by remember { mutableStateOf(true) }
    var hudInteractionTick by remember { mutableIntStateOf(0) }

    fun togglePlayPause() {
        val vv = videoViewRef
        if (vv != null) {
            if (vv.isPlaying) {
                vv.pause()
                isPaused = true
            } else {
                vv.start()
                isPaused = false
            }
            return
        }
        val wv = webViewRef ?: return
        val nextPaused = !isPaused
        isPaused = nextPaused
        val cmd = if (nextPaused) "pauseVideo" else "playVideo"
        wv.evaluateJavascript(
            """
            (function() {
              var f = document.getElementById('yt-frame');
              if (f && f.contentWindow) {
                f.contentWindow.postMessage(JSON.stringify({event:'command', func:'$cmd', args:[]}), '*');
              }
            })();
            """.trimIndent(),
            null,
        )
    }

    fun showHudTemporarily() {
        hudVisible = true
        hudInteractionTick++
    }

    LaunchedEffect(hudVisible, hudInteractionTick) {
        if (hudVisible) {
            runCatching { closeFocusRequester.requestFocus() }
            delay(HUD_AUTO_HIDE_MS)
            hudVisible = false
            runCatching { rootFocusRequester.requestFocus() }
        }
    }

    Dialog(
        onDismissRequest = onDismiss,
        properties = DialogProperties(
            usePlatformDefaultWidth = false,
            decorFitsSystemWindows = false,
        ),
    ) {
        Box(
            modifier = Modifier
                .fillMaxSize()
                .background(Color.Black)
                .focusRequester(rootFocusRequester)
                .focusable()
                .clickable(
                    interactionSource = remember { MutableInteractionSource() },
                    indication = null,
                ) {
                    if (hudVisible) {
                        hudVisible = false
                    } else {
                        showHudTemporarily()
                    }
                }
                .onPreviewKeyEvent { event ->
                    if (event.type != KeyEventType.KeyDown) return@onPreviewKeyEvent false
                    when (event.key) {
                        Key.Back, Key.Escape -> {
                            onDismiss()
                            true
                        }
                        Key.MediaPlayPause, Key.Spacebar -> {
                            togglePlayPause()
                            showHudTemporarily()
                            true
                        }
                        Key.DirectionCenter, Key.Enter -> {
                            if (!hudVisible) {
                                togglePlayPause()
                                showHudTemporarily()
                                true
                            } else {
                                hudInteractionTick++
                                false
                            }
                        }
                        Key.DirectionUp, Key.Menu -> {
                            showHudTemporarily()
                            true
                        }
                        Key.DirectionDown -> {
                            // Never let Down scroll the embedded video WebView; dismiss HUD instead.
                            if (hudVisible) {
                                hudVisible = false
                                runCatching { rootFocusRequester.requestFocus() }
                            }
                            true
                        }
                        Key.DirectionLeft, Key.MediaRewind -> {
                            val vv = videoViewRef
                            if (vv != null && !hudVisible) {
                                vv.seekTo((vv.currentPosition - 10_000).coerceAtLeast(0))
                                showHudTemporarily()
                                true
                            } else if (hudVisible) {
                                hudInteractionTick++
                                false
                            } else {
                                true
                            }
                        }
                        Key.DirectionRight, Key.MediaFastForward -> {
                            val vv = videoViewRef
                            if (vv != null && !hudVisible) {
                                val target = (vv.currentPosition + 10_000).coerceAtMost(vv.duration.coerceAtLeast(0))
                                vv.seekTo(target)
                                showHudTemporarily()
                                true
                            } else if (hudVisible) {
                                hudInteractionTick++
                                false
                            } else {
                                true
                            }
                        }
                        else -> false
                    }
                },
            contentAlignment = Alignment.Center,
        ) {
            // Full-screen, dead-center video surface with scrolling disabled.
            if (!videoUrl.isNullOrBlank()) {
                AndroidView(
                    modifier = Modifier.fillMaxSize(),
                    factory = { ctx ->
                        VideoView(ctx).apply {
                            layoutParams = ViewGroup.LayoutParams(
                                ViewGroup.LayoutParams.MATCH_PARENT,
                                ViewGroup.LayoutParams.MATCH_PARENT,
                            )
                            isFocusable = false
                            isFocusableInTouchMode = false
                            val headers = bearerToken?.let { mapOf("Authorization" to "Bearer $it") }.orEmpty()
                            setVideoURI(Uri.parse(videoUrl), headers)
                            setOnPreparedListener { mp ->
                                mp.isLooping = true
                                start()
                            }
                            videoViewRef = this
                        }
                    },
                    onRelease = { vv ->
                        vv.stopPlayback()
                        videoViewRef = null
                    },
                )
            } else if (!youtubeVideoId.isNullOrBlank()) {
                // YouTube's embed endpoint enforces client Referer identity (Error 152-4 / 153):
                // using youtube.com as the baseUrl is explicitly rejected, whereas using the
                // RomM server origin (or Android's https://<packageName> app origin per YouTube's
                // WebView embedding guidance) sends a valid non-YouTube Referer and origin.
                val sanitizedId = youtubeVideoId.replace(Regex("[^A-Za-z0-9_-]"), "")
                val appOrigin = serverOrigin
                    ?.trim()
                    ?.takeIf { it.startsWith("https://", ignoreCase = true) }
                    ?.removeSuffix("/")
                    ?: "https://${context.packageName}"
                val encodedOrigin = Uri.encode(appOrigin)
                val embedHtml = """
                    <!DOCTYPE html>
                    <html>
                    <head>
                      <meta name="viewport" content="width=device-width, initial-scale=1.0, maximum-scale=1.0, user-scalable=no">
                      <style>
                        * { box-sizing: border-box; }
                        html, body {
                          margin: 0;
                          padding: 0;
                          width: 100vw;
                          height: 100vh;
                          background: #000;
                          overflow: hidden;
                          position: fixed;
                          inset: 0;
                        }
                        iframe {
                          position: fixed;
                          inset: 0;
                          width: 100vw;
                          height: 100vh;
                          border: 0;
                          display: block;
                        }
                      </style>
                    </head>
                    <body>
                      <iframe
                        id="yt-frame"
                        src="https://www.youtube.com/embed/$sanitizedId?autoplay=1&playsinline=1&rel=0&modestbranding=1&iv_load_policy=3&cc_load_policy=0&fs=0&disablekb=1&enablejsapi=1&origin=$encodedOrigin"
                        referrerpolicy="strict-origin-when-cross-origin"
                        allow="accelerometer; autoplay; clipboard-write; encrypted-media; gyroscope; picture-in-picture">
                      </iframe>
                      <script>
                        (function() {
                          var f = document.getElementById('yt-frame');
                          function disableCaptions() {
                            if (!f || !f.contentWindow) return;
                            f.contentWindow.postMessage(JSON.stringify({event:'listening', id:1}), '*');
                            f.contentWindow.postMessage(JSON.stringify({event:'command', func:'unloadModule', args:['captions']}), '*');
                            f.contentWindow.postMessage(JSON.stringify({event:'command', func:'unloadModule', args:['cc']}), '*');
                            f.contentWindow.postMessage(JSON.stringify({event:'command', func:'setOption', args:['captions', 'track', {}]}), '*');
                          }
                          f.addEventListener('load', function() {
                            disableCaptions();
                            setTimeout(disableCaptions, 1000);
                            setTimeout(disableCaptions, 2500);
                          });
                          window.addEventListener('message', function(ev) {
                            if (typeof ev.data === 'string' && ev.data.indexOf('"onStateChange"') !== -1) {
                              disableCaptions();
                            }
                          });
                        })();
                      </script>
                    </body>
                    </html>
                """.trimIndent()
                AndroidView(
                    modifier = Modifier.fillMaxSize(),
                    factory = { ctx ->
                        WebView(ctx).apply {
                            layoutParams = ViewGroup.LayoutParams(
                                ViewGroup.LayoutParams.MATCH_PARENT,
                                ViewGroup.LayoutParams.MATCH_PARENT,
                            )
                            setBackgroundColor(AndroidColor.BLACK)
                            // Prevent WebView from stealing TV D-pad focus or scrolling vertically.
                            isFocusable = false
                            isFocusableInTouchMode = false
                            isVerticalScrollBarEnabled = false
                            isHorizontalScrollBarEnabled = false
                            overScrollMode = View.OVER_SCROLL_NEVER
                            settings.apply {
                                javaScriptEnabled = true
                                domStorageEnabled = true
                                mediaPlaybackRequiresUserGesture = false
                                useWideViewPort = true
                                loadWithOverviewMode = true
                                setSupportZoom(false)
                                builtInZoomControls = false
                                displayZoomControls = false
                                mixedContentMode = WebSettings.MIXED_CONTENT_COMPATIBILITY_MODE
                                userAgentString = userAgentString.replace("; wv)", ")")
                            }
                            webChromeClient = object : WebChromeClient() {
                                override fun onConsoleMessage(msg: ConsoleMessage?): Boolean {
                                    msg?.let {
                                        Log.d("VideoPreviewDialog", "WebView[${it.messageLevel()}]: ${it.message()}")
                                    }
                                    return true
                                }
                            }
                            webViewClient = WebViewClient()
                            webViewRef = this
                            loadDataWithBaseURL(
                                "$appOrigin/",
                                embedHtml,
                                "text/html",
                                "utf-8",
                                null,
                            )
                        }
                    },
                    onRelease = { wv ->
                        webViewRef = null
                        wv.stopLoading()
                        wv.destroy()
                    },
                )
            }

            // Floating auto-hiding translucent HUD overlay (never shifts or shrinks the video).
            AnimatedVisibility(
                visible = hudVisible,
                enter = fadeIn(),
                exit = fadeOut(),
                modifier = Modifier
                    .align(Alignment.TopCenter)
                    .fillMaxWidth(),
            ) {
                Row(
                    modifier = Modifier
                        .fillMaxWidth()
                        .background(
                            Brush.verticalGradient(
                                colors = listOf(
                                    Color.Black.copy(alpha = 0.82f),
                                    Color.Black.copy(alpha = 0.45f),
                                    Color.Transparent,
                                ),
                            ),
                        )
                        .padding(horizontal = 28.dp, vertical = 20.dp),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Column(modifier = Modifier.weight(1f).padding(end = 16.dp)) {
                        Text(
                            text = title,
                            style = MaterialTheme.typography.titleLarge,
                            color = RommTvColors.TextPrimary,
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis,
                        )
                        Text(
                            text = stringResource(R.string.ui_gameplay_preview_press_back_to_close_up),
                            style = MaterialTheme.typography.bodySmall,
                            color = RommTvColors.TextSecondary,
                        )
                    }
                    Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                        TvOutlinedButton(
                            onClick = {
                                togglePlayPause()
                                showHudTemporarily()
                            },
                        ) {
                            Text(if (isPaused) stringResource(R.string.ui_resume_2) else stringResource(R.string.ui_pause))
                        }
                        if (!youtubeVideoId.isNullOrBlank()) {
                            TvOutlinedButton(
                                onClick = {
                                    runCatching {
                                        context.startActivity(
                                            Intent(
                                                Intent.ACTION_VIEW,
                                                Uri.parse("https://www.youtube.com/watch?v=$youtubeVideoId"),
                                            ),
                                        )
                                    }
                                },
                            ) {
                                Text(stringResource(R.string.ui_open_in_youtube))
                            }
                        }
                        TvButton(
                            onClick = onDismiss,
                            modifier = Modifier.focusRequester(closeFocusRequester),
                        ) {
                            Text(stringResource(R.string.ui_close))
                        }
                    }
                }
            }
        }
    }
}
