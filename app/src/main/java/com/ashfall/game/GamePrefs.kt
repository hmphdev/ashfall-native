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
 * All presets use 2x MSAA: without it thin roof and ink edges break into black dots at 540p.
 * 4x is the expensive step: measured on a Snapdragon 665 at the fire view on BALANCED, 4x MSAA
 * ran ~15 fps against ~45 fps without it, while removing every effect only recovered ~3 fps.
 *
 * BALANCED renders 720p: on a 720p phone that is native, and 720 is the cap on larger screens.
 * BATTERY is the only preset that upscales, and it is opt-in.
 */
enum class Quality(val label: String, val maxShortSide: Int, val engineLevel: Int, val msaaSamples: Int) {
    // No-AA makes thin roof/ink edges break into black dots at 540p; 2x is the cheapest cure.
    BATTERY("BATTERY", 540, 0, 2),
    BALANCED("BALANCED", 720, 1, 2),  // 720p is native on a 720p screen; the cheap effect tier
    HIGH("HIGH", 720, 2, 2);  // same native resolution, full effects (4 tap shadows, normal maps, outlines)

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
    RES_630("630p", 0, shortSide = 630),
    RES_540("540p", 0, shortSide = 540),
    MSAA_OFF("MSAA off", 0, 0),
    MSAA_2X("MSAA 2x", 0, 2),
    MSAA_4X("MSAA 4x", 0, 4);

    fun next(): PerfProbe = entries[(ordinal + 1) % entries.size]
}
