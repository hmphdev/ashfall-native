package com.ashfall.game

/** Thin binding to the C++ engine (libashfall.so). Input setters are safe from any thread. */
object NativeEngine {
    const val FLAG_NEAR_NPC = 1
    const val FLAG_READY = 2
    const val FLAG_DIALOGUE_FOCUSED = 4
    const val FLAG_SWIMMING = 16

    const val COMBAT_NONE = 0
    const val COMBAT_DUEL = 1
    const val COMBAT_LOCK = 2
    const val COMBAT_DOWNED = 3
    const val COMBAT_PERILOUS = 4
    const val COMBAT_DEATHBLOW = 5

    init {
        System.loadLibrary("ashfall")
    }

    /** App-private, disposable caches only. Set before preload or seed setup. */
    @JvmStatic external fun setCacheDirectory(path: String)

    /** Must be called before the first surface is created: the engine loads its packs through it. */
    @JvmStatic external fun setAssetManager(assets: android.content.res.AssetManager)

    /** Starts reading the packs on a background thread; call after setAssetManager, before setContent. */
    @JvmStatic external fun preload()

    // GL thread
    @JvmStatic external fun onSurfaceCreated(): Boolean
    @JvmStatic external fun onSurfaceChanged(width: Int, height: Int)
    @JvmStatic external fun onDrawFrame()

    // ---- the world (any thread)
    /** Starts the endless world of this seed; you appear at its spawn village unless a pose is restored. */
    @JvmStatic external fun setSeed(seed: Int)
    /** Initial Activity load: prepare the first seed off the UI thread. Wait for FLAG_READY to play. */
    @JvmStatic external fun startSeed(seed: Int)
    @JvmStatic external fun seed(): Int
    /** Puts the player at (x, z) facing yaw; the loading veil shows until the ground there is built. */
    @JvmStatic external fun restorePose(x: Float, z: Float, yaw: Float)
    /** Fixed view from the woodland walk. Applies pitch on the GL thread along with the pose. */
    @JvmStatic external fun restoreView(x: Float, z: Float, yaw: Float, pitch: Float)
    /** x, z, yaw (radians; 0 = north, increasing turns left). */
    @JvmStatic external fun pose(): FloatArray
    /** "<biome title>|<place name>|<place kind>" where you stand (the last two may be empty). */
    @JvmStatic external fun placeInfo(): String
    /** Structures near (x, z): "<kind>|<x>|<z>|<name>|<id>" joined with ';'. */
    @JvmStatic external fun structuresNear(x: Float, z: Float, radius: Float): String
    /** The world as the storyteller needs it, straight from the engine:
     *  "home|<spawn village>|lands|<BIOME TITLE>;...|places|<structure kind>;...". */
    @JvmStatic external fun worldFacts(): String
    /** World map pixels (ARGB) centred on (x, z). Slow-ish: call off the main thread. */
    @JvmStatic external fun mapImage(x: Float, z: Float, metresPerPixel: Float, size: Int): IntArray

    // ---- input and state (any thread)
    @JvmStatic external fun setMove(x: Float, y: Float)
    @JvmStatic external fun addLook(dxRadians: Float, dyRadians: Float)
    @JvmStatic external fun setDialogueOpen(open: Boolean)
    /** Run while held (only pushing forwards, with stamina left). */
    @JvmStatic external fun setSprint(on: Boolean)
    @JvmStatic external fun combatAttack()
    @JvmStatic external fun combatDodge()
    @JvmStatic external fun toggleSword()
    const val SWORD_SHEATHED = 0
    const val SWORD_DRAWING = 1
    const val SWORD_DRAWN = 2
    const val SWORD_SHEATHING = 3
    @JvmStatic external fun swordEquip(): Int
    @JvmStatic external fun setCombatBlock(on: Boolean)
    /** Player health and posture, each 0..1. */
    @JvmStatic external fun combatHealth(): Float
    @JvmStatic external fun combatPosture(): Float
    @JvmStatic external fun combatStatus(): Int

    /** World time in hours since midnight, 0..24 (one in-game day per 24 real minutes). */
    @JvmStatic external fun worldTime(): Float
    /** Restores the clock, e.g. from a save. Wraps any value into a day. */
    @JvmStatic external fun setWorldTime(hours: Float)
    /** Stamina 0..1; negative while winded (no sprinting until it's back to 35%). */
    @JvmStatic external fun stamina(): Float
    /** Ambient air temperature in Celsius. */
    @JvmStatic external fun temperature(): Float
    /** Wind-chill / wet-adjusted perceived temperature in Celsius. */
    @JvmStatic external fun feelsLike(): Float
    /** Player core warmth 0..1 (1 = warm, below 0.25 = freezing). */
    @JvmStatic external fun warmth(): Float
    /** Who you can talk to now (or are talking to): "<key>|<mesh>|<role>|<place>|<kind>|<biome>"; "" = nobody. */
    @JvmStatic external fun talkTarget(): String
    /** The nearest person within 14 m (or your conversation partner): talkTarget()'s fields + "|<metres>". */
    @JvmStatic external fun nearbyPerson(): String
    @JvmStatic external fun mountTarget(): String
    @JvmStatic external fun mount()
    @JvmStatic external fun setQuality(level: Int)
    /** Every graphics option (GraphicsSettings.toNative): shadow map size, shadow taps (0 off, 1, 4),
     *  anisotropy, normal maps, building outlines, grass metres, detail percent, FXAA, sun shafts,
     *  render short side (0 = window), upscaler (0 bilinear, 1 SGSR), dynamic-res fps (0 off), its floor %, Balanced woodland budget flag,
     *  procedural detail texture, heightfield displacement detail (needs procedural), fractal trees,
     *  AA-smoothed alpha masking, PCSS soft shadows, GTAO, planar reflection, flow map. */
    @JvmStatic external fun setGraphics(values: IntArray)
    /** GPU milliseconds per frame from timer queries; negative when the driver has no timer. */
    @JvmStatic external fun gpuMs(): Float
    /** Dynamic resolution's current scale of the render resolution (1 = full). */
    @JvmStatic external fun renderScale(): Float
    @JvmStatic external fun setPaused(paused: Boolean)
    @JvmStatic external fun setDebugFlags(flags: Int)
    /** 0 automatic (each biome's chance of rain or snow), 1 always clear, 2 always rain / snow. */
    @JvmStatic external fun setWeather(mode: Int)
    /** A person's mood by key (talkTarget()'s first field), shown by the catfolk's tails: 0 neutral, 1 happy,
     *  2 angry, 3 scared; -1 hands them back to the engine (happy when you come to talk). Key "*" = everyone. */
    @JvmStatic external fun setMood(personKey: String, mood: Int)
    /** Mutes / unmutes the synthesized soundscape. */
    @JvmStatic external fun setSoundEnabled(on: Boolean)
    /** Current rain / snow intensity, 0..1. */
    @JvmStatic external fun precipitation(): Float
    @JvmStatic external fun stateFlags(): Int
    @JvmStatic external fun fps(): Float
    /** Smoothed CPU milliseconds per frame (update + GL submit; the GPU runs after). */
    @JvmStatic external fun cpuMs(): Float
    @JvmStatic external fun drawCalls(): Int
    /** GPU, render size, quality and world stats as text (for perf reports). */
    @JvmStatic external fun info(): String
}
