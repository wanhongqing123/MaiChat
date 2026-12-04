#pragma once

#include <jni.h>

// Android 私有 JNI 接口；句柄是只增不复用的编号，不能转换为原生指针。
// 每实例持有独立只读归并状态，所有访问和释放同步串行；关闭后或未知编号返回 Invalid。
// 输入输出均为 UTF-8 字节数组，避免 JNI modified UTF-8 改写补充平面字符和 NUL。
// 不执行 Agent、SDK、模型或工具，也不创建工作线程；归并与协议校验只由共享核心负责。
extern "C" {
JNIEXPORT jlong JNICALL Java_com_kongshang_maichat_NativeRemoteToolEvents_nativeCreate(JNIEnv*,
                                                                                       jclass);
JNIEXPORT jbyteArray JNICALL Java_com_kongshang_maichat_NativeRemoteToolEvents_nativeProcessFrame(
    JNIEnv*, jclass, jlong, jbyteArray, jbyteArray, jbyteArray, jlong);
JNIEXPORT jbyteArray JNICALL Java_com_kongshang_maichat_NativeRemoteToolEvents_nativeRestoreCard(
    JNIEnv*, jclass, jlong, jbyteArray, jbyteArray, jbyteArray);
JNIEXPORT void JNICALL Java_com_kongshang_maichat_NativeRemoteToolEvents_nativeClear(JNIEnv*,
                                                                                     jclass, jlong);
JNIEXPORT void JNICALL Java_com_kongshang_maichat_NativeRemoteToolEvents_nativeDestroy(JNIEnv*,
                                                                                       jclass,
                                                                                       jlong);
}
