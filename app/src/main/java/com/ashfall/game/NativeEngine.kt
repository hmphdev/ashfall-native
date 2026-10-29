package com.ashfall.game

/** Thin binding to the C++ engine (libashfall.so). Input setters are safe from any thread. */
object NativeEngine {
    const val FLAG_NEAR_NPC = 1
    const val FLAG_READY = 2
    const val FLAG_DIALOGUE_FOCUSED = 4

    init {
        System.loadLibrary("ashfall")
    }

    /** Must be called before the first surface is created: the engine loads its packs through it. */
    @JvmStatic external fun setAssetManager(assets: android.content.res.AssetManager)

    // GL thread
    @JvmStatic external fun onSurfaceCreated(): Boolean
    @JvmStatic external fun onSurfaceChanged(width: Int, height: Int)
    @JvmStatic external fun onDrawFrame()

    // any thread
    @JvmStatic external fun setMove(x: Float, y: Float)
    @JvmStatic external fun addLook(dxRadians: Float, dyRadians: Float)
    @JvmStatic external fun setDialogueOpen(open: Boolean)
    /** Run while held (only pushing forwards, with stamina left). */
    @JvmStatic external fun setSprint(on: Boolean)
    /** Stamina 0..1; negative while winded (no sprinting until it's back to 35%). */
    @JvmStatic external fun stamina(): Float
    /** Mesh name of who you can talk to now (or are talking to); "" = nobody in reach. */
    @JvmStatic external fun talkTarget(): String
    /** Nearest person within 14 m (or your conversation partner) as "mesh|metres"; "" = nobody. */
    @JvmStatic external fun nearbyPerson(): String
    @JvmStatic external fun setQuality(level: Int)
    @JvmStatic external fun setPaused(paused: Boolean)
    @JvmStatic external fun setDebugFlags(flags: Int)
    /** Switches biome; the world is rebuilt on the GL thread and FLAG_READY drops until it draws. */
    @JvmStatic external fun setBiome(index: Int)
    /** 0 automatic (each biome's chance of rain or snow), 1 always clear, 2 always rain / snow. */
    @JvmStatic external fun setWeather(mode: Int)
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
