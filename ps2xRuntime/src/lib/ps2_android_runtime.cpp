// Android: what the port needs from the system. Plain JNI calls to Android's own classes, no Java of our own.
// Everything here may be called from the program's thread except ps2xActivityCreate (the app's main thread).
#if defined(__ANDROID__)
#include <android/asset_manager.h>
#include <android/log.h>
#include <android/native_activity.h>
#include <android_native_app_glue.h>
#include <jni.h>
#include <unistd.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

extern "C" struct android_app *GetAndroidApp(void); // raylib

namespace fs = std::filesystem;

namespace
{
    struct Env
    {
        JNIEnv *e = nullptr;
        JavaVM *vm = nullptr;
        bool attached = false;
        jobject activity = nullptr;
        Env()
        {
            ANativeActivity *a = GetAndroidApp()->activity;
            vm = a->vm;
            activity = a->clazz;
            if (vm->GetEnv(reinterpret_cast<void **>(&e), JNI_VERSION_1_6) != JNI_OK)
                attached = vm->AttachCurrentThread(&e, nullptr) == JNI_OK;
        }
        ~Env()
        {
            if (e && e->ExceptionCheck())
            {
                e->ExceptionDescribe();
                e->ExceptionClear();
            }
            if (attached)
                vm->DetachCurrentThread();
        }
        bool failed()
        {
            if (!e->ExceptionCheck())
                return false;
            e->ExceptionDescribe();
            e->ExceptionClear();
            return true;
        }
    };

    int sdk() { return AConfiguration_getSdkVersion(GetAndroidApp()->config); }

    jstring packageName(Env &j)
    {
        return static_cast<jstring>(j.e->CallObjectMethod(j.activity, j.e->GetMethodID(j.e->GetObjectClass(j.activity), "getPackageName", "()Ljava/lang/String;")));
    }

    // The bars of the system out of the way, the picture up to the edges.
    void immersive(ANativeActivity *a)
    {
        JNIEnv *e = a->env;
        jobject window = e->CallObjectMethod(a->clazz, e->GetMethodID(e->GetObjectClass(a->clazz), "getWindow", "()Landroid/view/Window;"));
        jobject view = e->CallObjectMethod(window, e->GetMethodID(e->GetObjectClass(window), "getDecorView", "()Landroid/view/View;"));
        // LAYOUT_STABLE | LAYOUT_HIDE_NAVIGATION | LAYOUT_FULLSCREEN | HIDE_NAVIGATION | FULLSCREEN | IMMERSIVE_STICKY
        e->CallVoidMethod(view, e->GetMethodID(e->GetObjectClass(view), "setSystemUiVisibility", "(I)V"), 0x100 | 0x200 | 0x400 | 0x2 | 0x4 | 0x1000);
        if (e->ExceptionCheck())
            e->ExceptionClear();
    }
    void (*g_focusBefore)(ANativeActivity *, int) = nullptr;
}

extern "C" JNIEXPORT void ANativeActivity_onCreate(ANativeActivity *activity, void *saved, size_t savedSize); // the NDK's glue
// AndroidManifest.xml: android.app.func_name
extern "C" JNIEXPORT void ps2xActivityCreate(ANativeActivity *activity, void *saved, size_t savedSize)
{
    ANativeActivity_onCreate(activity, saved, savedSize);
    immersive(activity);
    g_focusBefore = activity->callbacks->onWindowFocusChanged;
    activity->callbacks->onWindowFocusChanged = [](ANativeActivity *a, int focused)
    {
        if (focused)
            immersive(a);
        if (g_focusBefore)
            g_focusBefore(a, focused);
    };
}

// The app's own folder that a computer can see: Android/data/<app>/files.
std::string ps2xAndroidFiles()
{
    const char *p = GetAndroidApp()->activity->externalDataPath;
    if (!p || !p[0])
        p = GetAndroidApp()->activity->internalDataPath;
    return p ? p : "/sdcard";
}

// May the disc image be looked for in the shared folders (Download and so on)?
bool ps2xAndroidStorageAllowed()
{
    Env j;
    if (sdk() < 30)
    {
        jclass c = j.e->GetObjectClass(j.activity);
        const jint r = j.e->CallIntMethod(j.activity, j.e->GetMethodID(c, "checkSelfPermission", "(Ljava/lang/String;)I"),
                                          j.e->NewStringUTF("android.permission.READ_EXTERNAL_STORAGE"));
        return !j.failed() && r == 0;
    }
    jclass c = j.e->FindClass("android/os/Environment");
    const jboolean r = j.e->CallStaticBooleanMethod(c, j.e->GetStaticMethodID(c, "isExternalStorageManager", "()Z"));
    return !j.failed() && r;
}

// Opens the system's own question for that. The player answers there and comes back.
void ps2xAndroidAskStorage()
{
    Env j;
    JNIEnv *e = j.e;
    jclass act = e->GetObjectClass(j.activity);
    if (sdk() < 30)
    {
        jobjectArray names = e->NewObjectArray(2, e->FindClass("java/lang/String"), nullptr);
        e->SetObjectArrayElement(names, 0, e->NewStringUTF("android.permission.READ_EXTERNAL_STORAGE"));
        e->SetObjectArrayElement(names, 1, e->NewStringUTF("android.permission.WRITE_EXTERNAL_STORAGE"));
        e->CallVoidMethod(j.activity, e->GetMethodID(act, "requestPermissions", "([Ljava/lang/String;I)V"), names, 1);
        return;
    }
    jclass uriClass = e->FindClass("android/net/Uri"), intentClass = e->FindClass("android/content/Intent");
    jobject uri = e->CallStaticObjectMethod(uriClass, e->GetStaticMethodID(uriClass, "fromParts", "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)Landroid/net/Uri;"),
                                            e->NewStringUTF("package"), packageName(j), nullptr);
    jobject intent = e->NewObject(intentClass, e->GetMethodID(intentClass, "<init>", "(Ljava/lang/String;Landroid/net/Uri;)V"),
                                  e->NewStringUTF("android.settings.MANAGE_APP_ALL_FILES_ACCESS_PERMISSION"), uri);
    e->CallVoidMethod(j.activity, e->GetMethodID(act, "startActivity", "(Landroid/content/Intent;)V"), intent);
    j.failed();
}

// The pictures and letters of the menus travel in the app (assets/files.txt lists them): unpacked once per version.
void ps2xAndroidUnpack()
{
    AAssetManager *m = GetAndroidApp()->activity->assetManager;
    const auto read = [m](const char *name, std::vector<char> &out)
    {
        AAsset *a = AAssetManager_open(m, name, AASSET_MODE_STREAMING);
        if (!a)
            return false;
        out.resize(static_cast<size_t>(AAsset_getLength64(a)));
        size_t got = 0;
        for (int n; got < out.size() && (n = AAsset_read(a, out.data() + got, out.size() - got)) > 0;)
            got += static_cast<size_t>(n);
        AAsset_close(a);
        return got == out.size();
    };
    std::vector<char> list, data;
    if (!read("files.txt", list))
        return;
    const std::string dir = ps2xAndroidFiles();
    std::string line;
    for (const char c : list)
    {
        if (c != '\n')
        {
            line += c;
            continue;
        }
        const size_t space = line.find(' '); // size name
        const std::string name = space == std::string::npos ? "" : line.substr(space + 1);
        std::error_code ec;
        const fs::path to = dir + "/" + name;
        if (!name.empty() && fs::file_size(to, ec) != std::strtoull(line.c_str(), nullptr, 10) && read(name.c_str(), data))
        {
            fs::create_directories(to.parent_path(), ec);
            if (FILE *f = std::fopen(to.c_str(), "wb"))
            {
                std::fwrite(data.data(), 1, data.size(), f);
                std::fclose(f);
            }
        }
        line.clear();
    }
}
#endif // __ANDROID__
