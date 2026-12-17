package com.ashfall.game

import android.annotation.SuppressLint
import android.content.Context
import android.opengl.GLSurfaceView
import android.os.Build
import android.os.PerformanceHintManager
import android.os.Process
import android.util.Log
import javax.microedition.khronos.egl.EGL10
import javax.microedition.khronos.egl.EGLConfig
import javax.microedition.khronos.egl.EGLDisplay
import javax.microedition.khronos.opengles.GL10
import kotlin.math.max
import kotlin.math.roundToInt

/**
 * GLES 3 surface driven by the native engine.
 *
 * The buffer is rendered at a reduced resolution (SurfaceHolder.setFixedSize) and scaled by
 * the display hardware for free, which is the single biggest win on Adreno 610-class GPUs.
 */
@SuppressLint("ViewConstructor")
class GameSurfaceView(context: Context, msaaSamples: Int = 0) : GLSurfaceView(context) {

    private var viewW = 0
    private var viewH = 0
    private var maxShortSide = 720
    private var hint: Any? = null  // PerformanceHintManager.Session on API 31+ (typed loosely for minSdk 26)

    init {
        setEGLContextClientVersion(3)
        setEGLConfigChooser(MsaaConfigChooser(msaaSamples))
        preserveEGLContextOnPause = true
        setRenderer(object : Renderer {
            override fun onSurfaceCreated(gl: GL10?, config: EGLConfig?) {
                // The render thread is the frame. Phones like the Redmi 12C have two fast cores and six
                // slow ones; a display-priority thread is what the scheduler keeps on a fast one.
                runCatching { Process.setThreadPriority(Process.THREAD_PRIORITY_DISPLAY) }
                // Android 12+: tell the CPU governor how long frames take against a 60 fps budget, so it
                // raises the clocks before we drop frames instead of after (MediaTek ramps slowly).
                // (a new session each time: the GL thread can be a new thread after the view is re-attached)
                if (Build.VERSION.SDK_INT >= 31) {
                    (hint as? PerformanceHintManager.Session)?.let { runCatching { it.close() } }
                    hint = runCatching {
                        context.getSystemService(PerformanceHintManager::class.java)
                            ?.createHintSession(intArrayOf(Process.myTid()), 16_666_667L)
                    }.getOrNull()
                }
                if (!NativeEngine.onSurfaceCreated()) Log.e(TAG, "native renderer failed to initialise")
            }

            override fun onSurfaceChanged(gl: GL10?, width: Int, height: Int) {
                NativeEngine.onSurfaceChanged(width, height)
            }

            override fun onDrawFrame(gl: GL10?) {
                val t0 = System.nanoTime()
                NativeEngine.onDrawFrame()
                if (Build.VERSION.SDK_INT >= 31) (hint as? PerformanceHintManager.Session)?.let { s ->
                    runCatching { s.reportActualWorkDuration(maxOf(1L, System.nanoTime() - t0)) }
                }
            }
        })
        renderMode = RENDERMODE_CONTINUOUSLY
    }

    private var engineUpscales = false

    /** The screen's short side in pixels (0 before layout). */
    val screenShortSide: Int get() = minOf(viewW, viewH)
    val screenLongSide: Int get() = maxOf(viewW, viewH)

    /**
     * Sizes the window buffer for a render resolution. When the engine upscales (SGSR), the buffer is
     * the screen (capped at 1080p) and the engine draws its scene smaller inside; otherwise the buffer
     * is the render resolution itself and the display hardware stretches it for free.
     */
    fun setResolution(renderShortSide: Int, engineUpscale: Boolean) {
        maxShortSide = if (renderShortSide <= 0) Int.MAX_VALUE else renderShortSide
        engineUpscales = engineUpscale
        applyBufferSize()
    }

    private var graphics: GraphicsSettings? = null

    /** The settings' buffer (see setResolution); worked out again once the view knows its size. */
    fun applyGraphics(g: GraphicsSettings) {
        graphics = g
        val short = screenShortSide
        setResolution(if (short > 0) g.renderShort(short, screenLongSide) else g.resolution,
            short > 0 && g.engineUpscales(short))
    }

    override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
        super.onSizeChanged(w, h, oldw, oldh)
        viewW = w
        viewH = h
        graphics?.let { applyGraphics(it) } ?: applyBufferSize()
    }

    private fun applyBufferSize() {
        if (viewW <= 0 || viewH <= 0) return
        val short = minOf(viewW, viewH)
        val cap = if (engineUpscales) MAX_UPSCALED_SHORT else maxShortSide
        val scale = minOf(1f, cap.toFloat() / short)
        val w = max(1, (viewW * scale).roundToInt())
        val h = max(1, (viewH * scale).roundToInt())
        holder.setFixedSize(w, h)
    }

    /**
     * Picks `samples`x MSAA when asked (falling back to no MSAA). On Adreno 610 it is not free:
     * 4x took the fire view from ~45 to ~15 fps at 720p, so the quality presets decide.
     */
    private class MsaaConfigChooser(private val samples: Int) : EGLConfigChooser {
        override fun chooseConfig(egl: EGL10, display: EGLDisplay): EGLConfig {
            val es3 = 0x40 // EGL_OPENGL_ES3_BIT_KHR
            // eglChooseConfig treats EGL_SAMPLES as a minimum, so asking for 2x silently gets 4x on
            // some drivers (Mali returns 4x) and grass costs 3x more. Enumerate instead and take the
            // highest sample count that is not above what was asked.
            val base = intArrayOf(EGL10.EGL_RED_SIZE, 8, EGL10.EGL_GREEN_SIZE, 8, EGL10.EGL_BLUE_SIZE, 8,
                EGL10.EGL_DEPTH_SIZE, 24, EGL10.EGL_RENDERABLE_TYPE, es3)
            val all = arrayOfNulls<EGLConfig>(256)
            val found = IntArray(1)
            val s = IntArray(1)
            var best: EGLConfig? = null
            var bestSamples = -1
            var avail = 0
            for (wantBuffers in intArrayOf(1, 0)) {  // multisampled first, then plain
                val attrs = base + intArrayOf(
                    EGL10.EGL_SAMPLE_BUFFERS, wantBuffers, EGL10.EGL_SAMPLES, if (wantBuffers == 1) samples else 0,
                    EGL10.EGL_NONE)
                if (!egl.eglChooseConfig(display, attrs, all, all.size, found) || found[0] == 0) continue
                for (i in 0 until found[0]) {
                    val c = all[i] ?: continue
                    if (!egl.eglGetConfigAttrib(display, c, EGL10.EGL_SAMPLES, s)) continue
                    avail = avail or (1 shl s[0].coerceIn(0, 7))
                    if (s[0] <= samples && s[0] > bestSamples) { best = c; bestSamples = s[0] }
                }
            }
            Log.i(TAG, "surface AA: want $samples, usable sample counts mask ${Integer.toBinaryString(avail)}, picked $bestSamples")
            if (best != null) return best
            val attempts = listOf(
                intArrayOf(EGL10.EGL_RED_SIZE, 8, EGL10.EGL_GREEN_SIZE, 8, EGL10.EGL_BLUE_SIZE, 8,
                    EGL10.EGL_DEPTH_SIZE, 24, EGL10.EGL_RENDERABLE_TYPE, es3,
                    EGL10.EGL_SAMPLE_BUFFERS, 1, EGL10.EGL_SAMPLES, samples, EGL10.EGL_NONE),
                intArrayOf(EGL10.EGL_RED_SIZE, 8, EGL10.EGL_GREEN_SIZE, 8, EGL10.EGL_BLUE_SIZE, 8,
                    EGL10.EGL_DEPTH_SIZE, 24, EGL10.EGL_RENDERABLE_TYPE, es3, EGL10.EGL_NONE),
                intArrayOf(EGL10.EGL_RED_SIZE, 5, EGL10.EGL_GREEN_SIZE, 6, EGL10.EGL_BLUE_SIZE, 5,
                    EGL10.EGL_DEPTH_SIZE, 16, EGL10.EGL_RENDERABLE_TYPE, es3, EGL10.EGL_NONE),
            )
            for (attr in if (samples > 1) attempts else attempts.drop(1)) {
                val configs = arrayOfNulls<EGLConfig>(1)
                val count = IntArray(1)
                if (egl.eglChooseConfig(display, attr, configs, 1, count) && count[0] > 0) {
                    return configs[0]!!
                }
            }
            throw IllegalStateException("No OpenGL ES 3 config available")
        }
    }

    private companion object {
        const val TAG = "Ashfall"
        // the upscaler's output: past 1080p the extra pixels cost more than they show on a phone
        const val MAX_UPSCALED_SHORT = 1080
    }
}
