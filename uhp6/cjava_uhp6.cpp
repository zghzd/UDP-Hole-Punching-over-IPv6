#include "cjava_uhp6.hpp"
#include <windows.h>
#include <fstream>
#include <sstream>
#include <iostream>
#include <thread>
#include <chrono>
#include <mutex>

static CJavaUhp6* g_instance = nullptr;
static std::mutex g_callbackMutex;

static bool ReadConfig(const std::string& configPath, int& outPort, int& outListen) {
    std::ifstream file(configPath);
    if (!file.is_open()) {
        return false;
    }
    std::string line;
    outPort = 32000;
    outListen = 32001;
    while (std::getline(file, line)) {
        if (line.empty() || line[0] == '#') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = line.substr(0, eq);
        std::string value = line.substr(eq + 1);
        if (key == "port") {
            outPort = std::stoi(value);
        }
        else if (key == "listen") {
            outListen = std::stoi(value);
        }
    }
    return true;
}

static bool LoadJVM(JavaVM** jvm, JNIEnv** env) {
    HMODULE hJVM = nullptr;
    const char* javaHome = std::getenv("JAVA_HOME");

    hJVM = LoadLibraryA(".\\jvm.dll");
    if (hJVM) {
        std::cout << "Loaded jvm.dll from current directory" << std::endl;
    }
    else {
        std::cout << "Not found in current directory" << std::endl;
    }

    if (!hJVM && javaHome) {
        std::string path = std::string(javaHome) + "jvm.dll";
        hJVM = LoadLibraryA(path.c_str());
        if (hJVM) {
            std::cout << "Loaded jvm.dll from " << path << std::endl;
        }
        else {
            std::cout << "Not found in " << path << std::endl;
        }
    }

    if (!hJVM && javaHome) {
        std::string path = std::string(javaHome) + "bin\\server\\jvm.dll";
        hJVM = LoadLibraryA(path.c_str());
        if (hJVM) {
            std::cout << "Loaded jvm.dll from " << path << std::endl;
        }
        else {
            std::cout << "Not found in " << path << std::endl;
        }
    }

    if (!hJVM) {
        std::cerr << "Failed to load jvm.dll from any search path" << std::endl;
        return false;
    }

    typedef jint(JNICALL* CreateJavaVM_t)(JavaVM**, void**, JavaVMInitArgs*);
    CreateJavaVM_t createJavaVM = (CreateJavaVM_t)GetProcAddress(hJVM, "JNI_CreateJavaVM");
    if (!createJavaVM) {
        std::cerr << "Failed to find JNI_CreateJavaVM" << std::endl;
        return false;
    }

    JavaVMInitArgs vmArgs;
    JavaVMOption options[2];
    options[0].optionString = const_cast<char*>("-Djava.class.path=.");
    options[1].optionString = const_cast<char*>("-Xmx64m");
    vmArgs.version = JNI_VERSION_1_8;
    vmArgs.nOptions = 2;
    vmArgs.options = options;
    vmArgs.ignoreUnrecognized = JNI_TRUE;

    jint ret = createJavaVM(jvm, (void**)env, &vmArgs);
    if (ret != JNI_OK) {
        std::cerr << "JNI_CreateJavaVM failed with code " << ret << std::endl;
        return false;
    }

    std::cout << "JVM created successfully!" << std::endl;
    return true;
}

CJavaUhp6& CJavaUhp6::GetInstance() {
    static CJavaUhp6 instance;
    g_instance = &instance;
    return instance;
}

bool CJavaUhp6::Initialize(const std::string& jarPath, const std::string& configPath,
    const std::string& remoteIp, uint16_t remotePort) {
    if (m_initialized) {
        m_lastError = "Already initialized";
        return false;
    }

    int localPort, listenPort;
    if (!ReadConfig(configPath, localPort, listenPort)) {
        m_lastError = "Failed to read config file: " + configPath;
        return false;
    }
    if (localPort == listenPort) {
        m_lastError = "port and listen cannot be the same value";
        return false;
    }

    if (!LoadJVM(&m_jvm, &m_env)) {
        m_lastError = "Failed to load JVM";
        return false;
    }

    jclass cls = m_env->FindClass("Uhp6Engine");
    if (cls == nullptr) {
        m_env->ExceptionDescribe();
        m_lastError = "Class Uhp6Engine not found";
        return false;
    }
    m_cls = (jclass)m_env->NewGlobalRef(cls);
    m_env->DeleteLocalRef(cls);

    JNINativeMethod method = {
        const_cast<char*>("onSignalReceived"),
        const_cast<char*>("([B)Z"),
        (void*)&CJavaUhp6::Bridge_OnSignalReceived
    };
    if (m_env->RegisterNatives(m_cls, &method, 1) != JNI_OK) {
        m_lastError = "Failed to register native method";
        return false;
    }

    jmethodID ctor = m_env->GetMethodID(m_cls, "<init>", "(IILjava/lang/String;I)V");
    if (ctor == nullptr) {
        m_lastError = "Constructor not found";
        return false;
    }

    jstring jRemoteIp = m_env->NewStringUTF(remoteIp.c_str());
    jobject obj = m_env->NewObject(m_cls, ctor, localPort, listenPort, jRemoteIp, remotePort);
    m_env->DeleteLocalRef(jRemoteIp);
    if (obj == nullptr) {
        m_lastError = "Failed to create Uhp6Engine object";
        return false;
    }
    m_obj = m_env->NewGlobalRef(obj);
    m_env->DeleteLocalRef(obj);

    m_sendSignalMethod = m_env->GetMethodID(m_cls, "sendSignal", "([B)Z");
    m_startForwardingMethod = m_env->GetMethodID(m_cls, "startForwarding", "()V");
    m_shutdownMethod = m_env->GetMethodID(m_cls, "shutdown", "()V");
    if (m_sendSignalMethod == nullptr || m_startForwardingMethod == nullptr || m_shutdownMethod == nullptr) {
        m_lastError = "Failed to cache method IDs";
        return false;
    }

    m_initialized = true;
    return true;
}

bool CJavaUhp6::sendSignal(const std::string& data) {
    if (!m_initialized || !m_env || !m_obj) return false;
    jbyteArray jData = m_env->NewByteArray((jsize)data.size());
    m_env->SetByteArrayRegion(jData, 0, (jsize)data.size(), (const jbyte*)data.c_str());
    jboolean result = m_env->CallBooleanMethod(m_obj, m_sendSignalMethod, jData);
    m_env->DeleteLocalRef(jData);
    if (m_env->ExceptionCheck()) {
        m_env->ExceptionDescribe();
        m_env->ExceptionClear();
        return false;
    }
    return result == JNI_TRUE;
}

bool CJavaUhp6::startForwarding() {
    if (!m_initialized || !m_env || !m_obj) return false;
    m_env->CallVoidMethod(m_obj, m_startForwardingMethod);
    if (m_env->ExceptionCheck()) {
        m_env->ExceptionDescribe();
        m_env->ExceptionClear();
        return false;
    }
    return true;
}

void CJavaUhp6::setSignalHandler(SignalHandler handler) {
    std::lock_guard<std::mutex> lock(g_callbackMutex);
    m_handler = handler;
}

bool CJavaUhp6::getLastSignalResult() const {
    return m_lastResult.load();
}

void CJavaUhp6::Shutdown() {
    if (m_initialized) {
        if (m_env && m_obj && m_shutdownMethod) {
            m_env->CallVoidMethod(m_obj, m_shutdownMethod);
            if (m_env->ExceptionCheck()) {
                m_env->ExceptionDescribe();
                m_env->ExceptionClear();
            }
        }

        if (m_env) {
            if (m_obj) {
                m_env->DeleteGlobalRef(m_obj);
                m_obj = nullptr;
            }
            if (m_cls) {
                m_env->DeleteGlobalRef(m_cls);
                m_cls = nullptr;
            }
        }

        if (m_jvm) {
            m_jvm->DestroyJavaVM();
            m_jvm = nullptr;
            m_env = nullptr;
        }

        m_initialized = false;
    }
}

jboolean JNICALL CJavaUhp6::Bridge_OnSignalReceived(JNIEnv* env, jobject thiz, jbyteArray data) {
    if (!g_instance) return JNI_FALSE;
    std::lock_guard<std::mutex> lock(g_callbackMutex);
    if (!g_instance->m_handler) return JNI_FALSE;

    jsize len = env->GetArrayLength(data);
    jbyte* bytes = env->GetByteArrayElements(data, nullptr);
    std::string payload(reinterpret_cast<char*>(bytes), len);
    env->ReleaseByteArrayElements(data, bytes, JNI_ABORT);

    bool result = g_instance->m_handler(payload);
    g_instance->m_lastResult = result;
    return result ? JNI_TRUE : JNI_FALSE;
}