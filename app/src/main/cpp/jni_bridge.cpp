// JNI surface for com.ashfall.game.NativeEngine. One engine per process: the world streams around the
// player and survives activity recreation; GL objects are rebuilt per GL context.
#include <android/asset_manager_jni.h>
#include <jni.h>

#include <algorithm>

#include "engine/cache_dir.h"
#include "engine/engine.h"

namespace {
ash::Engine* engine() {
    static ash::Engine* instance = new ash::Engine();
    return instance;
}
jstring str(JNIEnv* env, const std::string& s) { return env->NewStringUTF(s.c_str()); }
}  // namespace

#define ASH_JNI(ret, name) extern "C" JNIEXPORT ret JNICALL Java_com_ashfall_game_NativeEngine_##name

ASH_JNI(void, setCacheDirectory)(JNIEnv* env, jclass, jstring path) {
    const char* dir = env->GetStringUTFChars(path, nullptr);
    if (!dir) return;
    ash::setCacheDirectory(dir);
    env->ReleaseStringUTFChars(path, dir);
}
ASH_JNI(void, setAssetManager)(JNIEnv* env, jclass, jobject mgr) {
    // the Java AssetManager outlives the engine (it belongs to the Application), so a global ref keeps it valid
    static jobject keep = nullptr;
    if (keep) env->DeleteGlobalRef(keep);
    keep = env->NewGlobalRef(mgr);
    ash::AssetSource::setAndroidManager(AAssetManager_fromJava(env, keep));
}
ASH_JNI(void, startSeed)(JNIEnv*, jclass, jint seed) { engine()->startSeed((uint32_t)seed); }
ASH_JNI(void, setSeed)(JNIEnv*, jclass, jint seed) { engine()->setSeed((uint32_t)seed); }
ASH_JNI(void, preload)(JNIEnv*, jclass) { engine()->preload(); }
ASH_JNI(jint, seed)(JNIEnv*, jclass) { return (jint)engine()->seed(); }
ASH_JNI(void, restorePose)(JNIEnv*, jclass, jfloat x, jfloat z, jfloat yaw) { engine()->restorePose(x, z, yaw); }
ASH_JNI(void, restoreView)(JNIEnv*, jclass, jfloat x, jfloat z, jfloat yaw, jfloat pitch) { engine()->restorePose(x,z,yaw,pitch); }
ASH_JNI(jfloatArray, pose)(JNIEnv* env, jclass) {
    float p[3];
    engine()->pose(p);
    jfloatArray a = env->NewFloatArray(3);
    env->SetFloatArrayRegion(a, 0, 3, p);
    return a;
}
ASH_JNI(jstring, placeInfo)(JNIEnv* env, jclass) { return str(env, engine()->placeInfo()); }
ASH_JNI(jstring, structuresNear)(JNIEnv* env, jclass, jfloat x, jfloat z, jfloat r) { return str(env, engine()->structuresNear(x, z, r)); }
ASH_JNI(jstring, worldFacts)(JNIEnv* env, jclass) { return str(env, engine()->worldFacts()); }
ASH_JNI(jintArray, mapImage)(JNIEnv* env, jclass, jfloat x, jfloat z, jfloat mpp, jint size) {
    auto px = engine()->mapImage(x, z, mpp, size);
    jintArray a = env->NewIntArray((jsize)px.size());
    if (!px.empty()) env->SetIntArrayRegion(a, 0, (jsize)px.size(), (const jint*)px.data());
    return a;
}
ASH_JNI(void, setMood)(JNIEnv* env, jclass, jstring key, jint mood) {
    const char* k = env->GetStringUTFChars(key, nullptr);
    engine()->setMood(k ? k : "", mood);
    if (k) env->ReleaseStringUTFChars(key, k);
}
ASH_JNI(void, setWeather)(JNIEnv*, jclass, jint mode) { engine()->setWeather(mode); }
ASH_JNI(jfloat, precipitation)(JNIEnv*, jclass) { return engine()->precipitation(); }
ASH_JNI(void, setSoundEnabled)(JNIEnv*, jclass, jboolean on) { engine()->setSoundEnabled(on == JNI_TRUE); }
ASH_JNI(jboolean, onSurfaceCreated)(JNIEnv*, jclass) { return engine()->onSurfaceCreated() ? JNI_TRUE : JNI_FALSE; }
ASH_JNI(void, onSurfaceChanged)(JNIEnv*, jclass, jint w, jint h) { engine()->onSurfaceChanged(w, h); }
ASH_JNI(void, onDrawFrame)(JNIEnv*, jclass) { engine()->onDrawFrame(); }
ASH_JNI(void, setMove)(JNIEnv*, jclass, jfloat x, jfloat y) { engine()->setMove(x, y); }
ASH_JNI(void, addLook)(JNIEnv*, jclass, jfloat dx, jfloat dy) { engine()->addLook(dx, dy); }
ASH_JNI(void, setDialogueOpen)(JNIEnv*, jclass, jboolean open) { engine()->setDialogueOpen(open == JNI_TRUE); }
ASH_JNI(void, setSprint)(JNIEnv*, jclass, jboolean on) { engine()->setSprint(on == JNI_TRUE); }
ASH_JNI(void, combatAttack)(JNIEnv*, jclass) { engine()->combatAttack(); }
ASH_JNI(void, combatDodge)(JNIEnv*, jclass) { engine()->combatDodge(); }
ASH_JNI(void, toggleSword)(JNIEnv*, jclass) { engine()->toggleSword(); }
ASH_JNI(jint, swordEquip)(JNIEnv*, jclass) { return engine()->swordEquip(); }
ASH_JNI(void, setCombatBlock)(JNIEnv*, jclass, jboolean on) { engine()->setCombatBlock(on == JNI_TRUE); }
ASH_JNI(jfloat, combatHealth)(JNIEnv*, jclass) { return engine()->combatHealth(); }
ASH_JNI(jfloat, combatPosture)(JNIEnv*, jclass) { return engine()->combatPosture(); }
ASH_JNI(jint, combatStatus)(JNIEnv*, jclass) { return engine()->combatStatus(); }
ASH_JNI(jfloat, stamina)(JNIEnv*, jclass) { return engine()->stamina(); }
ASH_JNI(jfloat, temperature)(JNIEnv*, jclass) { return engine()->temperature(); }
ASH_JNI(jfloat, feelsLike)(JNIEnv*, jclass) { return engine()->feelsLike(); }
ASH_JNI(jfloat, warmth)(JNIEnv*, jclass) { return engine()->warmth(); }
ASH_JNI(jfloat, worldTime)(JNIEnv*, jclass) { return engine()->worldTime(); }
ASH_JNI(void, setWorldTime)(JNIEnv*, jclass, jfloat hours) { engine()->setWorldTime(hours); }
ASH_JNI(void, setQuality)(JNIEnv*, jclass, jint level) { engine()->setQuality(level); }
// Every graphics option: see NativeEngine.setGraphics for the order.
ASH_JNI(void, setGraphics)(JNIEnv* env, jclass, jintArray values) {
    const jsize n = values ? env->GetArrayLength(values) : 0;
    if (n < 22) return;
    jint v[22] = {};
    env->GetIntArrayRegion(values, 0, std::min<jsize>(n, 22), v);
    ash::Quality q;
    q.shadowSize = v[0] >= 2048 ? 2048 : 1024;
    q.shadowTaps = v[1] <= 0 ? 0 : v[1] >= 2 ? 4 : 1;
    q.anisotropy = (float)std::max(1, v[2]);
    q.normalMaps = v[3] != 0;
    q.outlines = v[4] != 0;
    q.grassFar = (float)std::max(8, v[5]);
    q.clutterScale = std::max(25, v[6]) / 100.f;
    q.fxaa = v[7] != 0;
    q.shafts = v[8] != 0;
    q.renderShort = std::max(0, v[9]);
    q.upscaler = v[10] != 0 ? 1 : 0;
    q.dynFps = std::max(0, v[11]);
    q.dynMin = std::max(30, std::min(100, v[12])) / 100.f;
    engine()->setForestBudgetPreset(v[13] == 1);
    q.procedural = v[14] != 0;
    q.displacement = q.procedural && v[15] != 0;
    q.fractal = v[16] != 0;
    q.alphaMasking = v[17] != 0;
    q.pcss = v[18] != 0;
    q.gtao = v[19] != 0;
    q.planarReflection = v[20] != 0;
    q.flowMap = v[21] != 0;
    engine()->setGraphics(q);
}
ASH_JNI(jfloat, gpuMs)(JNIEnv*, jclass) { return engine()->gpuMs(); }
ASH_JNI(jfloat, renderScale)(JNIEnv*, jclass) { return engine()->renderScale(); }
ASH_JNI(void, setPaused)(JNIEnv*, jclass, jboolean paused) { engine()->setPaused(paused == JNI_TRUE); }
ASH_JNI(void, setDebugFlags)(JNIEnv*, jclass, jint flags) { engine()->setDebugFlags(flags); }
ASH_JNI(jint, stateFlags)(JNIEnv*, jclass) { return engine()->stateFlags(); }
ASH_JNI(jfloat, fps)(JNIEnv*, jclass) { return engine()->fps(); }
ASH_JNI(jfloat, cpuMs)(JNIEnv*, jclass) { return engine()->cpuMs(); }
ASH_JNI(jint, drawCalls)(JNIEnv*, jclass) { return engine()->drawCalls(); }
ASH_JNI(jstring, talkTarget)(JNIEnv* env, jclass) { return str(env, engine()->talkTarget()); }
ASH_JNI(jstring, nearbyPerson)(JNIEnv* env, jclass) { return str(env, engine()->nearbyPerson()); }
ASH_JNI(jstring, mountTarget)(JNIEnv* env, jclass) { return str(env, engine()->mountTarget()); }
ASH_JNI(void, mount)(JNIEnv*, jclass) { engine()->mount(); }
ASH_JNI(jstring, info)(JNIEnv* env, jclass) { return str(env, engine()->info()); }
