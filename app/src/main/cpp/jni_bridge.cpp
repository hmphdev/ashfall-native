// JNI surface for com.ashfall.game.NativeEngine. One engine per process: the world is
// built once and survives activity recreation; GL objects are rebuilt per GL context.
#include <android/asset_manager_jni.h>
#include <jni.h>

#include "engine/engine.h"

namespace {
ash::Engine* engine() {
    static ash::Engine* instance = new ash::Engine();
    return instance;
}
}  // namespace

#define ASH_JNI(ret, name) extern "C" JNIEXPORT ret JNICALL Java_com_ashfall_game_NativeEngine_##name

ASH_JNI(void, setAssetManager)(JNIEnv* env, jclass, jobject mgr) {
    // the Java AssetManager outlives the engine (it belongs to the Application), so a global ref keeps it valid
    static jobject keep = nullptr;
    if (keep) env->DeleteGlobalRef(keep);
    keep = env->NewGlobalRef(mgr);
    ash::AssetSource::setAndroidManager(AAssetManager_fromJava(env, keep));
}
ASH_JNI(void, setBiome)(JNIEnv*, jclass, jint index) { engine()->setBiome(index); }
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
ASH_JNI(jfloat, stamina)(JNIEnv*, jclass) { return engine()->stamina(); }
ASH_JNI(void, setQuality)(JNIEnv*, jclass, jint level) { engine()->setQuality(level); }
ASH_JNI(void, setPaused)(JNIEnv*, jclass, jboolean paused) { engine()->setPaused(paused == JNI_TRUE); }
ASH_JNI(void, setDebugFlags)(JNIEnv*, jclass, jint flags) { engine()->setDebugFlags(flags); }
ASH_JNI(jint, stateFlags)(JNIEnv*, jclass) { return engine()->stateFlags(); }
ASH_JNI(jfloat, fps)(JNIEnv*, jclass) { return engine()->fps(); }
ASH_JNI(jfloat, cpuMs)(JNIEnv*, jclass) { return engine()->cpuMs(); }
ASH_JNI(jint, drawCalls)(JNIEnv*, jclass) { return engine()->drawCalls(); }
ASH_JNI(jstring, talkTarget)(JNIEnv* env, jclass) { return env->NewStringUTF(engine()->talkTarget().c_str()); }
ASH_JNI(jstring, nearbyPerson)(JNIEnv* env, jclass) { return env->NewStringUTF(engine()->nearbyPerson().c_str()); }
ASH_JNI(jstring, info)(JNIEnv* env, jclass) { return env->NewStringUTF(engine()->info().c_str()); }
