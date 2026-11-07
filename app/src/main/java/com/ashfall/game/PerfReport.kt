package com.ashfall.game

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.os.Build
import android.os.PowerManager
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext
import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/**
 * One-tap perf report: holds the current view still, steps through every flag-only probe
 * (each removes one cost), measures fps for a few seconds each and writes everything plus
 * device, GPU, world stats and the app's recent log into one text block the player can share.
 * Probes that need a new surface (MSAA) are left out; resolution probes resize the buffer.
 */
object PerfReport {
    private val probes = listOf(
        PerfProbe.OFF, PerfProbe.NO_FOLIAGE, PerfProbe.NO_OUTLINES, PerfProbe.NO_TERRAIN, PerfProbe.NO_CHARACTERS,
        PerfProbe.NO_SHADOWS, PerfProbe.NO_SPECULAR, PerfProbe.NO_POINT_LIGHTS, PerfProbe.ALL_FX,
        PerfProbe.FLAT_SHADING, PerfProbe.NO_TONEMAP, PerfProbe.NO_POST, PerfProbe.NO_SKY, PerfProbe.NO_SORT, PerfProbe.NO_PREPASS,
        PerfProbe.NO_WATER,
        PerfProbe.RES_540, PerfProbe.ALL_OFF, PerfProbe.OFF,  // baseline again: shows thermal drift
    )

    /** Runs the sweep; [onStep] gets a short progress label. Returns the report text. */
    suspend fun run(context: Context, graphics: GraphicsSettings, apply: (GraphicsSettings) -> Unit,
                    onStep: (String) -> Unit): String {
        val rows = StringBuilder()
        for ((i, p) in probes.withIndex()) {
            onStep("PERF ${i + 1}/${probes.size}: ${p.label.ifEmpty { "baseline" }}")
            NativeEngine.setDebugFlags(p.flags)
            apply(p.shortSide?.let { graphics.copy(resolution = it) } ?: graphics)
            delay(1500)  // settle (buffer resize, caches)
            val samples = mutableListOf<Float>()
            val cpu = mutableListOf<Float>()
            val gpu = mutableListOf<Float>()
            val busy = mutableListOf<Int>()
            val clk = mutableListOf<Long>()
            repeat(8) {
                delay(400)
                samples += NativeEngine.fps()
                cpu += NativeEngine.cpuMs()
                NativeEngine.gpuMs().takeIf { it >= 0f }?.let { gpu += it }
                readInt(GPU_BUSY)?.let { busy += it }
                readLong(GPU_CLK)?.let { clk += it }
            }
            val avg = samples.average()
            rows.append(String.format(Locale.US, "%-15s %5.1f fps %5.1f ms | gpu %5s ms | cpu %4.1f ms  draws %4d | gpu %s busy %s\n",
                p.label.ifEmpty { "baseline" }, avg, if (avg > 0) 1000 / avg else 0.0,
                if (gpu.isEmpty()) "?" else String.format(Locale.US, "%.1f", gpu.average()), cpu.average(),
                NativeEngine.drawCalls(),
                if (clk.isEmpty()) "?MHz" else "${clk.average().toLong() / 1_000_000}MHz",
                if (busy.isEmpty()) "?" else "${busy.average().toInt()}%"))
        }
        NativeEngine.setDebugFlags(0)
        apply(graphics)

        val pm = context.getSystemService(Context.POWER_SERVICE) as PowerManager
        val thermal = if (Build.VERSION.SDK_INT >= 29) pm.currentThermalStatus.toString() else "n/a"
        val soc = if (Build.VERSION.SDK_INT >= 31) "${Build.SOC_MANUFACTURER} ${Build.SOC_MODEL}" else Build.HARDWARE
        val log = withContext(Dispatchers.IO) {
            runCatching {
                val proc = Runtime.getRuntime().exec(arrayOf("logcat", "-d", "-t", "200", "-v", "brief", "Ashfall:V", "*:S"))
                proc.inputStream.bufferedReader().readText()
            }.getOrDefault("(log unavailable)")
        }
        val text = buildString {
            append("ASHFALL PERF REPORT  ${SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.US).format(Date())}\n")
            append("device: ${Build.MANUFACTURER} ${Build.MODEL}  soc: $soc  android ${Build.VERSION.RELEASE}\n")
            append("thermal status: $thermal  preset: ${graphics.label()}\n")
            append("settings: $graphics\n")
            append(NativeEngine.info()).append("\n\n")
            append("gpu max clock: ${readLong(GPU_MAX)?.let { "${it / 1_000_000}MHz" } ?: "?"}  " +
                "(? = not readable on this device)\n")
            append("probe             fps   frame | gpu time (timer query) | cpu (submit)  draws | gpu clock  busy\n")
            append(rows).append("\n")
            append("---- log ----\n").append(log)
        }
        withContext(Dispatchers.IO) {
            runCatching { File(context.getExternalFilesDir(null), "perf_report.txt").writeText(text) }
        }
        return text
    }

    // Adreno exposes its clock and load here; readable without root on many phones, not all
    private const val GPU_BUSY = "/sys/class/kgsl/kgsl-3d0/gpu_busy_percentage"
    private const val GPU_CLK = "/sys/class/kgsl/kgsl-3d0/gpuclk"
    private const val GPU_MAX = "/sys/class/kgsl/kgsl-3d0/max_gpuclk"
    private fun readText(path: String) = runCatching { File(path).readText().trim() }.getOrNull()
    private fun readInt(path: String) = readText(path)?.filter { it.isDigit() }?.toIntOrNull()
    private fun readLong(path: String) = readText(path)?.filter { it.isDigit() }?.toLongOrNull()

    /** Copies to the clipboard and opens the share sheet. */
    fun share(context: Context, text: String) {
        val cm = context.getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
        cm.setPrimaryClip(ClipData.newPlainText("Ashfall perf report", text))
        val send = Intent(Intent.ACTION_SEND).apply {
            type = "text/plain"
            putExtra(Intent.EXTRA_SUBJECT, "Ashfall perf report")
            putExtra(Intent.EXTRA_TEXT, text)
        }
        context.startActivity(Intent.createChooser(send, "Share perf report").addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
    }
}
