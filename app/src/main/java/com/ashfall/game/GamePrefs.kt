package com.ashfall.game

import android.content.Context

/** Small persisted settings (the web spike kept "visited" in localStorage). */
class GamePrefs(context: Context) {
    private val prefs = context.getSharedPreferences("ashfall", Context.MODE_PRIVATE)

    var showFps: Boolean
        get() = prefs.getBoolean(KEY_FPS, false)
        set(value) = prefs.edit().putBoolean(KEY_FPS, value).apply()

    var quality: Quality
        get() = Quality.entries.getOrElse(prefs.getInt(KEY_QUALITY, Quality.BALANCED.ordinal)) { Quality.BALANCED }
        set(value) = prefs.edit().putInt(KEY_QUALITY, value.ordinal).apply()

    /**
     * MSAA sample count the GL surface is created with (0 = off). The EGL config is fixed per
     * surface, so changing it means recreating the activity; written synchronously for that reason.
     */
    var surfaceSamples: Int
        get() = prefs.getInt(KEY_SAMPLES, quality.msaaSamples)
        set(value) = prefs.edit().putInt(KEY_SAMPLES, value).commit().let { }

    /** Every graphics option; until one is saved, the chosen preset's. */
    var graphics: GraphicsSettings
        get() {
            val d = quality.settings
            if (!prefs.contains(KEY_G_RES)) return d
            return GraphicsSettings(
                resolution = prefs.getInt(KEY_G_RES, d.resolution),
                upscaler = Upscaler.entries.getOrElse(prefs.getInt(KEY_G_UPSCALER, d.upscaler.ordinal)) { d.upscaler },
                dynamicFps = prefs.getInt(KEY_G_DYN, d.dynamicFps),
                shadows = prefs.getInt(KEY_G_SHADOWS, d.shadows).coerceIn(0, 3),
                normalMaps = prefs.getBoolean(KEY_G_NORMALS, d.normalMaps),
                outlines = prefs.getBoolean(KEY_G_OUTLINES, d.outlines),
                grassDistance = prefs.getInt(KEY_G_GRASS, d.grassDistance),
                detailDistance = prefs.getInt(KEY_G_DETAIL, d.detailDistance),
                anisotropy = prefs.getInt(KEY_G_ANISO, d.anisotropy),
                fxaa = prefs.getBoolean(KEY_G_FXAA, d.fxaa),
                sunShafts = prefs.getBoolean(KEY_G_SHAFTS, d.sunShafts),
                procedural = prefs.getBoolean(KEY_G_PROCEDURAL, d.procedural),
                displacement = prefs.getBoolean(KEY_G_PROCEDURAL, d.procedural) && prefs.getBoolean(KEY_G_DISPLACEMENT, d.displacement),
                fractal = prefs.getBoolean(KEY_G_FRACTAL, d.fractal),
                alphaMasking = prefs.getBoolean(KEY_G_ALPHA_MASKING, d.alphaMasking),
                pcss = prefs.getBoolean(KEY_G_PCSS, d.pcss),
                gtao = prefs.getBoolean(KEY_G_GTAO, d.gtao),
                planarReflection = prefs.getBoolean(KEY_G_PLANAR, d.planarReflection),
                flowMap = prefs.getBoolean(KEY_G_FLOW, d.flowMap),
            )
        }
        set(g) {
            prefs.edit()
                .putInt(KEY_G_RES, g.resolution).putInt(KEY_G_UPSCALER, g.upscaler.ordinal).putInt(KEY_G_DYN, g.dynamicFps)
                .putInt(KEY_G_SHADOWS, g.shadows).putBoolean(KEY_G_NORMALS, g.normalMaps).putBoolean(KEY_G_OUTLINES, g.outlines)
                .putInt(KEY_G_GRASS, g.grassDistance).putInt(KEY_G_DETAIL, g.detailDistance).putInt(KEY_G_ANISO, g.anisotropy)
                .putBoolean(KEY_G_FXAA, g.fxaa).putBoolean(KEY_G_SHAFTS, g.sunShafts)
                .putBoolean(KEY_G_PROCEDURAL, g.procedural).putBoolean(KEY_G_DISPLACEMENT, g.displacement && g.procedural)
                .putBoolean(KEY_G_FRACTAL, g.fractal).putBoolean(KEY_G_ALPHA_MASKING, g.alphaMasking)
                .putBoolean(KEY_G_PCSS, g.pcss).putBoolean(KEY_G_GTAO, g.gtao)
                .putBoolean(KEY_G_PLANAR, g.planarReflection).putBoolean(KEY_G_FLOW, g.flowMap)
                .apply()
            g.preset()?.let { quality = it }
        }

    var weather: Weather
        get() = Weather.entries.getOrElse(prefs.getInt(KEY_WEATHER, 0)) { Weather.AUTO }
        set(value) = prefs.edit().putInt(KEY_WEATHER, value.ordinal).apply()

    var sound: Boolean
        get() = prefs.getBoolean(KEY_SOUND, true)
        set(value) = prefs.edit().putBoolean(KEY_SOUND, value).apply()

    private companion object {
        const val KEY_SOUND = "sound"
        const val KEY_WEATHER = "weather"
        const val KEY_SAMPLES = "surface_msaa_samples"
        const val KEY_FPS = "show_fps"
        const val KEY_QUALITY = "quality"
        const val KEY_G_RES = "g_resolution"
        const val KEY_G_UPSCALER = "g_upscaler"
        const val KEY_G_DYN = "g_dynamic_fps"
        const val KEY_G_SHADOWS = "g_shadows"
        const val KEY_G_NORMALS = "g_normal_maps"
        const val KEY_G_OUTLINES = "g_outlines"
        const val KEY_G_GRASS = "g_grass"
        const val KEY_G_DETAIL = "g_detail"
        const val KEY_G_ANISO = "g_aniso"
        const val KEY_G_FXAA = "g_fxaa"
        const val KEY_G_SHAFTS = "g_shafts"
        const val KEY_G_PROCEDURAL = "g_procedural"
        const val KEY_G_DISPLACEMENT = "g_displacement"
        const val KEY_G_FRACTAL = "g_fractal"
        const val KEY_G_ALPHA_MASKING = "g_alpha_masking"
        const val KEY_G_PCSS = "g_pcss"
        const val KEY_G_GTAO = "g_gtao"
        const val KEY_G_PLANAR = "g_planar"
        const val KEY_G_FLOW = "g_flow"
    }
}

/** Weather override, same values as Engine::setWeather: AUTO follows each biome's own chance. */
enum class Weather {
    AUTO, CLEAR, STORM;

    fun label() = when (this) {
        AUTO -> "Changes"
        CLEAR -> "Always clear"
        STORM -> "Always stormy"
    }

    fun next(): Weather = entries[(ordinal + 1) % entries.size]
}

/**
 * Render presets. `maxShortSide` caps the buffer resolution; `engineLevel` picks shadow map
 * size and texture filtering inside the C++ renderer; `msaaSamples` picks the surface MSAA.
 *
 * Anti-aliasing is FXAA in the engine (one fullscreen pass), not surface MSAA: with dense thin
 * grass 4x MSAA cost ~40% of the frame on Mali (18 fps against 30 without it), and the driver
 * offered no 2x config at all.
 *
 * BALANCED renders 720p: on a 720p phone that is native, and 720 is the cap on larger screens.
 * SMOOTH keeps the Balanced scene at a smaller render size; BATTERY also reduces effects.
 */
enum class Quality(val label: String, val maxShortSide: Int, val engineLevel: Int, val msaaSamples: Int,
                   val settings: GraphicsSettings) {
    // each one's settings are exactly what Engine::qualityFor gives its level
    BATTERY("BATTERY", 540, 0, 0, GraphicsSettings(540, Upscaler.BILINEAR, 0, shadows = 1, normalMaps = false,
        outlines = false, grassDistance = 20, detailDistance = 90, anisotropy = 2, fxaa = true, sunShafts = true)),
    // 720p is native on a 720p screen; the cheap effect tier
    BALANCED("BALANCED", 720, 1, 0, GraphicsSettings(720, Upscaler.BILINEAR, 0, shadows = 2, normalMaps = false,
        outlines = false, grassDistance = 32, detailDistance = 100, anisotropy = 4, fxaa = true, sunShafts = true)),
    // same native resolution, full effects (4 tap shadows, normal maps, outlines)
    HIGH("HIGH", 720, 2, 0, GraphicsSettings(720, Upscaler.BILINEAR, 0, shadows = 3, normalMaps = true,
        outlines = true, grassDistance = 48, detailDistance = 100, anisotropy = 4, fxaa = true, sunShafts = true,
        procedural = true, displacement = true, fractal = true, alphaMasking = true,
        pcss = true, gtao = true, planarReflection = true, flowMap = true)),
    // Append: older installs persist BATTERY, BALANCED and HIGH by ordinal.
    SMOOTH("SMOOTH", 576, 1, 0, BALANCED.settings.copy(resolution = 576));

    fun next(): Quality = entries[(ordinal + 1) % entries.size]
}

/**
 * Perf bisection modes, cycled by long-pressing the fps chip. Each removes one cost so its share
 * of the frame can be read straight off the fps counter on the device. Bits match DebugFlags in
 * renderer.h. The MSAA probes override the preset's sample count instead (recreating the surface).
 */
enum class PerfProbe(val label: String, val flags: Int, val samples: Int? = null, val shortSide: Int? = null) {
    OFF("", 0),
    NO_PARTICLES("−particles", 1),
    SMALL_POINTS("points≤32px", 2),
    NO_GLOWS("−halos/pools", 4),
    NO_POINT_LIGHTS("−point lights", 8),
    NO_DECALS("−path decal", 16),
    NO_FLAMES("−flames", 32),
    ALL_FX("−all fx", 1 or 4 or 8 or 16 or 32),
    NO_SPECULAR("−specular", 64),
    ONE_SHADOW_TAP("shadow 1 tap", 128),
    NO_SHADOWS("−shadows", 256),
    CHEAP_SHADING("−spec −shadows", 64 or 256),
    NO_FOLIAGE("−foliage", 512),
    NO_OUTLINES("−outlines", 1024),
    NO_TERRAIN("−terrain", 2048),
    NO_CHARACTERS("−characters", 4096),
    ALL_OFF("−everything", 0x1FFF),
    FLAT_SHADING("flat shading", 8192),
    NO_SKY("−sky", 16384),
    NO_SORT("unsorted", 32768),
    NO_PREPASS("−foliage prepass", 65536),
    NO_WATER("−water", 131072),
    NO_TONEMAP("−tonemap", 262144),
    NO_POST("−fxaa/shafts", 524288),
    RES_630("630p", 0, shortSide = 630),
    RES_540("540p", 0, shortSide = 540),
    MSAA_OFF("MSAA off", 0, 0),
    MSAA_2X("MSAA 2x", 0, 2),
    MSAA_4X("MSAA 4x", 0, 4);

    fun next(): PerfProbe = entries[(ordinal + 1) % entries.size]
}
