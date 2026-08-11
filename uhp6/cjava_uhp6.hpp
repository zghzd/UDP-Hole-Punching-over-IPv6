#pragma once
#include <string>
#include <functional>
#include <atomic>
#include <jni.h>

using SignalHandler = std::function<bool(const std::string&)>;

class CJavaUhp6 {
public:
    static CJavaUhp6& GetInstance();

    //初始化
    bool Initialize(const std::string& jarPath, const std::string& configPath,
        const std::string& remoteIp, uint16_t remotePort);

    //启动双向转发
    bool startForwarding();

    //发送
    bool sendSignal(const std::string& data);

    //注册回调,在 Initialize 之前
    void setSignalHandler(SignalHandler handler);

    //查询最后一次回调
    bool getLastSignalResult() const;

    //关闭JVM
    void Shutdown();

private:
    CJavaUhp6() = default;
    ~CJavaUhp6() { Shutdown(); }

    std::string m_lastError;
    JavaVM* m_jvm = nullptr;
    JNIEnv* m_env = nullptr;
    jclass      m_cls = nullptr;
    jobject     m_obj = nullptr;
    jmethodID   m_sendSignalMethod = nullptr;
    jmethodID   m_startForwardingMethod = nullptr;
    jmethodID   m_shutdownMethod = nullptr;

    SignalHandler           m_handler;
    std::atomic<bool>       m_lastResult{ false };
    std::atomic<bool>       m_initialized{ false };

    static jboolean JNICALL Bridge_OnSignalReceived(JNIEnv* env, jobject thiz, jbyteArray data);
};