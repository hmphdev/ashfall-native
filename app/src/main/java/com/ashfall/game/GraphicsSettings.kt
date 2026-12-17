package com.ashfall.game

/** How a scene drawn smaller than the screen is brought up to it. */
enum class Upscaler(val label: String) {
    /** The display hardware stretches the smaller buffer: free, but soft. */
    BILINEAR("Bilinear"),
    /** The engine renders the window at screen size and upscales the scene with SGSR (edge-adaptive). */
    SGSR("SGSR"),
}

/**
 * Every graphics option on its own. The presets ([Quality]) are just named values of this; editing
 * any option makes the setting "Custom" (the label comes from matching, nothing extra is stored).
 */
data class GraphicsSettings(
    /** Render resolution: the scene's short side in pixels, 0 = the screen's own. */
    val resolution: Int,
    val upscaler: Upscaler,
    /** Dynamic resolution's frame-rate target (0 = off): the scene shrinks only when the GPU can't hold it. */
    val dynamicFps: Int,
    /** 0 off, 1 low (1024 px map, hard edge), 2 medium (2048, hard edge), 3 high (2048, soft 4-tap edge). */
    val shadows: Int,
    val normalMaps: Boolean,
    /** Ink outlines on buildings and props; characters always keep theirs. */
    val outlines: Boolean,
    /** Metres out to which grass blades are drawn. */
    val grassDistance: Int,
    /** Percent of the full clutter / grass-clump draw distance. */
    val detailDistance: Int,
    /** Anisotropic texture filtering: 1, 2 or 4. */
    val anisotropy: Int,
    val fxaa: Boolean,
    val sunShafts: Boolean,
) {
    /** Smooth also budgets the long edge: a 19.5:9 phone otherwise draws 22% more pixels than 16:9. */
    fun renderShort(screenShort: Int, screenLong: Int = 0): Int {
        val short = if (resolution <= 0) screenShort else minOf(resolution, screenShort)
        if (this != Quality.SMOOTH.settings || screenLong <= 0 || screenShort <= 0) return short
        // Keep the full field of view. On wider displays, scale both axes rather than cropping.
        val byWidth = SMOOTH_MAX_LONG_SIDE.toLong() * screenShort / screenLong
        return if (byWidth >= short) short else maxOf(1, (byWidth.toInt() / 8) * 8)
    }

    /** The engine upscales (rather than the display) when SGSR is picked and there is something to upscale. */
    fun engineUpscales(screenShort: Int): Boolean =
        upscaler == Upscaler.SGSR && (renderShort(screenShort) < screenShort || dynamicFps > 0)

    /** The array NativeEngine.setGraphics takes (order fixed with jni_bridge.cpp). */
    fun toNative(): IntArray = intArrayOf(
        if (shadows <= 1) 1024 else 2048,
        when (shadows) { 0 -> 0; 3 -> 4; else -> 1 },
        anisotropy,
        if (normalMaps) 1 else 0,
        if (outlines) 1 else 0,
        grassDistance,
        detailDistance,
        if (fxaa) 1 else 0,
        if (sunShafts) 1 else 0,
        maxOf(0, resolution),
        if (upscaler == Upscaler.SGSR) 1 else 0,
        dynamicFps,
        65,  // dynamic resolution never goes below 65% of the render resolution
        if (this == Quality.BALANCED.settings || this == Quality.SMOOTH.settings) 1 else 0, // same woodland scene
    )

    /** The preset these settings are, or null when they're custom. */
    fun preset(): Quality? = Quality.entries.firstOrNull { it.settings == this }

    fun label(): String = preset()?.label ?: "CUSTOM"

    companion object {
        private const val SMOOTH_MAX_LONG_SIDE = 1120
        val RESOLUTIONS = listOf(360, 480, 540, 576, 600, 720, 900, 1080)
        val DYNAMIC_FPS = listOf(0, 30, 45, 60)
    }
}
